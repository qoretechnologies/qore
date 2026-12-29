# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file EdifactDirectoryLoader.qc EDIFACT directory loader

/*  EdifactDirectoryLoader.qc Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#! The EdifactUtil namespace contains all the definitions in the EdifactUtil module
public namespace EdifactUtil {
    #! Loader for EDIFACT directory flat files
    /** This loader expects UN/EDIFACT directory flat files to be present in a directory.
        The loader reads flat directory records and the message segment table, including boxed groups.
    */
    public class EdifactDirectoryLoader {
        #! Decode once per file. A drawing rule distinguishes a DOS directory from broken UTF-8.
        private string readDirectoryFile(string path, *string encoding) {
            binary data = FileLocationHandler::getBinaryFileFromLocation(path);
            string text = binary_to_string(data, encoding ?? "UTF-8");
            if (text.isEncodingValid()) {
                return encoding ? convert_encoding(text, "UTF-8") : text;
            }
            # The legacy format uses CP850 rules and corners. Only infer the encoding for
            # this repertoire. Other single-byte files require an explicit encoding.
            string bytes = binary_to_string(data, "ISO-8859-1");
            bool dos = !encoding && bytes =~ /\x{c4}(?:\x{c4}|\x{bf}|\x{d9}|\x{c1})/;
            int n = 0;
            foreach string line in (bytes.split("\n")) {
                ++n;
                if (dos ? line =~ /[^\x00-\x7f\x{91}\x{92}\x{b3}\x{bf}\x{c1}\x{c4}\x{d9}\x{e4}\x{e8}\x{e9}\x{f1}\x{f3}\x{fc}]/
                        : !binary_to_string(binary(line), encoding ?? "UTF-8").isEncodingValid()) {
                    throw "EDIFACT-DIR-ERROR", sprintf("%s line %d: invalid directory encoding",
                        get_masked_url(path), n);
                }
            }
            # Splitting on a single LF byte can hide an invalid multibyte sequence.
            if (!dos) {
                throw "EDIFACT-DIR-ERROR", sprintf("%s: invalid directory encoding", get_masked_url(path));
            }
            return convert_encoding(binary_to_string(data, "CP850"), "UTF-8");
        }

        private int parseMaxToken(string token) {
            if (token.lwr() == "n") {
                return -1;
            }
            return int(token);
        }

        private string joinPath(string base, string leaf) {
            if (!base.size()) {
                return leaf;
            }
            if (base.substr(-1) == "/") {
                return base + leaf;
            }
            return base + "/" + leaf;
        }

        private string basename(string path) {
            int idx = path.rfind("/");
            return idx == -1 ? path : path.substr(idx + 1);
        }

        private string resolvePath(string root, string path) {
            if (path.size() && path[0] == "/") {
                return path;
            }
            return joinPath(root, path);
        }

        #! Returns the path of the file or directory with the given name, or NOTHING if there is none
        private *string resolveExistingPath(string dir, string name) {
            string path = resolvePath(dir, name);
            # hstat() returns NOTHING for a path that does not exist
            return hstat(path) ? path : NOTHING;
        }

        private *string findFileByPrefix(string dir, string prefix) {
            Dir d();
            d.chdir(dir);
            foreach string entry in (d.listFileNames()) {
                string name = basename(entry);
                if (name.length() > prefix.length() + 1
                        && name.substr(0, prefix.length()) == prefix
                        && name[prefix.length()] == ".") {
                    return resolvePath(dir, entry);
                }
            }
            return NOTHING;
        }

        private hash<string, string> loadRawFiles(string dir, list<string> files, *string encoding) {
            hash<string, string> out = {};
            foreach string name in (files) {
                # only a file can be read: a directory with the name (EDMD) is not
                *string path = resolveExistingPath(dir, name);
                if (!path || !is_file(path)) {
                    path = findFileByPrefix(dir, name);
                }
                if (path) {
                    string contents = readDirectoryFile(path, encoding);
                    out{name} = contents;
                }
            }
            return out;
        }

        private string sanitizeLine(string line) {
            if (line.size() && line.substr(-1) == "\r") {
                return line.substr(0, -1);
            }
            return line;
        }

        private hash<string, hash<EdifactMessageDef>> parseMessagesFromEdmdDir(string dir, string release,
                bool strict = False, *string encoding) {
            hash<string, hash<EdifactMessageDef>> msgs = new hash<string, hash<EdifactMessageDef>>();
            Dir d();
            d.chdir(dir);
            foreach string entry in (d.listFileNames()) {
                string name = basename(entry);
                if (name.rfind("_D.") == -1 && name.rfind("_M.") == -1) {
                    continue;
                }
                string path = resolvePath(dir, entry);
                string contents = readDirectoryFile(path, encoding);
                *hash<EdifactMessageDef> msg;
                try {
                    msg = parseMessageFromEdmd(contents, strict);
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err != "EDIFACT-EDMD-ERROR") {
                        rethrow;
                    }
                    throw ex.err, sprintf("%s: %s", get_masked_url(path), ex.desc);
                }
                if (msg) {
                    msgs{msg.type} = msg;
                } else {
                    # the path is given with any password masked (qore#9022)
                    throw "EDIFACT-EDMD-ERROR", sprintf("invalid EDMD message file: %y", get_masked_url(path));
                }
            }
            return msgs;
        }

        private int getNodeChildrenCount(list<hash<EdifactMessageNode>> nodes, list<int> path) {
            hash<EdifactMessageNode> node = nodes[path[0]];
            for (int i = 1; i < path.size(); i++) {
                node = node.children[path[i]];
            }
            return node.children.size();
        }

        private list<hash<EdifactMessageNode>> appendChild(
                list<hash<EdifactMessageNode>> nodes, list<int> path,
                hash<EdifactMessageNode> child, int offset = 0) {
            if (offset >= path.size()) {
                nodes += child;
                return nodes;
            }
            int idx = path[offset];
            hash<EdifactMessageNode> node = nodes[idx];
            node.children = appendChild(node.children, path, child, offset + 1);
            nodes[idx] = node;
            return nodes;
        }

        private list<hash<auto>> parseSegmentIndex(list<string> lines) {
            list<hash<auto>> index = ();
            bool in_index = False;
            foreach string raw in (lines) {
                string line = sanitizeLine(raw);
                if (line =~ /^\s*4\.2/) {
                    in_index = True;
                    continue;
                }
                if (line =~ /^\s*4\.[3-9]/ || line =~ /^\s*5\./) {
                    in_index = False;
                }
                if (!in_index) {
                    continue;
                }
                *list m = (line =~ x/^\s*(?:[+*#|X-]\s+)?([A-Z0-9]{3})\s+(.+?)\s*$/);
                if (m) {
                    index += {"tag": m[0], "name": trim(m[1])};
                }
            }
            return index;
        }

        #! The table supplies every position and cardinality. Plain tables can give the nesting
        #! in the clarification instead, while a boxed table closes groups after its last child.
        private list<hash<EdifactMessageNode>> parseStructureFromSegmentTable(list<string> lines,
                hash<string, int> indents, bool strict) {
            list<hash<EdifactMessageNode>> root = ();
            list<hash<auto>> stack = ();
            # The table of contents can mention the section before the actual table.
            int start = lines.size();
            while (start && lines[start - 1].find("Segment table") == -1) {
                --start;
            }
            if (!start) {
                return root;
            }
            bool header_found = False;
            bool boxed = False;
            hash<string, bool> seen();
            for (int i = start; i < lines.size(); ++i) {
                int n = i + 1;
                string line = sanitizeLine(lines[i]);
                if (line =~ /^\s*(?:4\.[4-9]|5\.)/) {
                    break;
                }
                if (strict && line.find("\t") != -1) {
                    throw "EDIFACT-EDMD-ERROR", sprintf("line %d: tab indentation not allowed in segment table", n);
                }
                if (line.find("Pos") != -1 && line.find("Tag") != -1 && line.find("Name") != -1) {
                    header_found = True;
                    continue;
                }
                if (line !~ /^\s*[0-9]/) {
                    if (header_found && line =~ /\s[MC]\s+(\d+|n)[─┐│┘┤┴ ]*$/) {
                        throw "EDIFACT-EDMD-ERROR", sprintf("line %d: invalid position", n);
                    }
                    continue;
                }
                # Wrapped names can have vertical group lines on both physical rows.
                if (line !~ /[MC]\s+(\d+|n)[─┐│┘┤┴ ]*$/ && i + 1 < lines.size()
                        && lines[i + 1] =~ /^\s{5,}\S/) {
                    line =~ s/[ │]+$//;
                    line += " " + trim(lines[++i]);
                }
                *list m = (line =~ x/^\s*(\d{4,5})(\s+(?:[+*#|X-]\s+)?)(.+?)[\s─]+([MC])\s+(\d+|n)([─┐│┘┤┴ ]*)$/);
                if (!m) {
                    throw "EDIFACT-EDMD-ERROR", sprintf("line %d: invalid row, no segment structure found", n);
                }
                if (strict && !header_found) {
                    throw "EDIFACT-EDMD-ERROR", sprintf("line %d: missing segment table header", n);
                }
                string pos = m[0];
                if (seen{pos}) {
                    throw "EDIFACT-EDMD-ERROR", sprintf("line %d: duplicate position %s", n, pos);
                }
                seen{pos} = True;
                int indent = indents{pos} ?? m[1].size();
                string tail = trim(m[5] ?? "") ?? "";
                boxed = boxed || tail.size() > 0;
                string id;
                string name;
                bool group = False;
                if (*list gm = (m[2] =~ x/^[─-]*\s*Segment group\s+(\d+)(?:\s*:?\s+(.+))?$/)) {
                    group = True;
                    id = "SG" + gm[0];
                    name = gm[1] ?? ("Segment group " + gm[0]);
                } else if (*list sm = (m[2] =~ x/^([A-Z0-9]{3})\s+(.+)$/)) {
                    id = sm[0];
                    name = sm[1];
                } else {
                    throw "EDIFACT-EDMD-ERROR", sprintf("line %d: invalid tag or segment group", n);
                }
                hash<EdifactMessageNode> node = <EdifactMessageNode>{
                    "kind": group ? "group" : "segment",
                    "id": id, "name": name, "pos": pos,
                    "status": m[3], "min": m[3] == "M" ? 1 : 0,
                    "max": parseMaxToken(m[4]), "children": (),
                };
                while (!boxed && stack && stack.last().indent >= indent) {
                    pop stack;
                }
                list<int> current_path;
                if (stack) {
                    list<int> parent_path = stack.last().path;
                    int child_idx = getNodeChildrenCount(root, parent_path);
                    root = appendChild(root, parent_path, node);
                    current_path = parent_path + (child_idx,);
                } else {
                    root += node;
                    current_path = (root.size() - 1,);
                }
                if (group) {
                    stack += {"indent": indent, "path": current_path};
                }
                for (int j = 0; j < tail.length(); ++j) {
                    string ch = tail[j];
                    if (ch == "┘" || ch == "┴") {
                        if (!stack) {
                            throw "EDIFACT-EDMD-ERROR", sprintf("line %d: unmatched group end", n);
                        }
                        pop stack;
                    }
                }
            }
            if (!root && header_found) {
                throw "EDIFACT-EDMD-ERROR", sprintf("line %d: no segment structure found", start);
            }
            if (boxed && stack) {
                throw "EDIFACT-EDMD-ERROR", sprintf("line %d: unclosed segment group", lines.size());
            }
            return root;
        }

        private *hash<EdifactMessageDef> parseMessageFromEdmd(string contents, bool strict = False) {
            list<string> lines = contents.split("\n");
            string msg_type;
            string version;
            string release;
            string name;
            *string function;
            *list<string> notes;

            foreach string raw in (lines) {
                string line = sanitizeLine(raw);
                *list<auto> m;
                if (m = (line =~ x/^\s*Message\s+Type\s*:\s*([A-Z0-9]+)\s*$/)) {
                    msg_type = m[0];
                } else if (m = (line =~ x/^\s*Version\s*:\s*([A-Z])\s*$/)) {
                    version = m[0];
                } else if (m = (line =~ x/^\s*Release\s*:\s*([0-9A-Z]+)\s*$/)) {
                    release = m[0];
                } else if (m = (line =~ x/^\s*Function:\s*(.+)\s*$/)) {
                    function = m[0];
                } else if (m = (line =~ x/^\s*Note:\s*(.+)\s*$/)) {
                    if (!notes) {
                        notes = ();
                    }
                    notes += m[0];
                } else if (!name && line.size() && line.find("message") != -1 && line.find("Message Type") == -1) {
                    name = trim(line);
                }
            }

            if (!msg_type) {
                throw "EDIFACT-EDMD-ERROR", "line 1: missing Message Type header";
            }

            list<hash<EdifactMessageNode>> root = ();
            list<hash<auto>> stack = ();

            hash<string, int> indents();
            bool in_clarif = False;
            foreach string raw in (lines) {
                string line = sanitizeLine(raw);
                if (line =~ /^\s*4\.1/) {
                    in_clarif = True;
                    continue;
                }
                if (line =~ /^\s*4\.[2-9]/ || line =~ /^\s*5\./) {
                    in_clarif = False;
                }
                if (!in_clarif) {
                    continue;
                }
                *list m = (line =~ x/^\s*(\d{4,5})(\s+(?:[+*#|X-]\s+)?)(.+)$/);
                if (!m) {
                    continue;
                }
                string pos = m[0];
                indents{pos} = m[1].size();
                int indent = m[1].size();
                string rest = m[2];

                *hash<EdifactMessageNode> node;
                if (*list gm = (rest =~ x/^Segment group\s+(\d+)(?:\s*:\s*(.+)|\s+([A-Z0-9].+))?\s*$/)) {
                    string gid = "SG" + gm[0];
                    *string gname = gm[1] ?? gm[2];
                    node = <EdifactMessageNode>{
                        "kind": "group",
                        "id": gid,
                        "pos": pos,
                        "name": gname ? trim(gname) : NOTHING,
                        "status": "C",
                        "min": 0,
                        "max": 0,
                        "children": (),
                    };
                } else if (*list sm = (rest =~ x/^([A-Z0-9]{3})\s*,\s*(.+)$/)) {
                    node = <EdifactMessageNode>{
                        "kind": "segment",
                        "id": sm[0],
                        "pos": pos,
                        "name": trim(sm[1]),
                        "status": "C",
                        "min": 0,
                        "max": 0,
                        "children": (),
                    };
                } else {
                    continue;
                }

                while (stack && stack.last().indent >= indent) {
                    pop stack;
                }
                list<int> current_path;
                if (stack) {
                    list<int> parent_path = stack.last().path;
                    int child_idx = getNodeChildrenCount(root, parent_path);
                    root = appendChild(root, parent_path, node);
                    current_path = parent_path + (child_idx,);
                } else {
                    root += node;
                    current_path = (root.size() - 1,);
                }
                if (node.kind == "group") {
                    stack += {"indent": indent, "path": current_path};
                }
            }

            list<hash<EdifactMessageNode>> table = parseStructureFromSegmentTable(lines, indents, strict);
            if (table) {
                root = table;
            }
            if (!root) {
                throw "EDIFACT-EDMD-ERROR", sprintf("line %d: no segment structure found for message %y",
                    lines.size(), msg_type);
            }
            if (strict && root.size()) {
                validateStructure(root);
            }

            return <EdifactMessageDef>{
                "type": msg_type,
                "name": name ?? msg_type,
                "version": version ?? "D",
                "release": release ?? "",
                "structure": root,
                "segment_index": parseSegmentIndex(lines),
                "function": function ?? "",
                "notes": notes ?? (),
            };
        }

        private validateStructure(list<hash<EdifactMessageNode>> nodes) {
            foreach hash<EdifactMessageNode> node in (nodes) {
                if (node.kind == "group") {
                    if (!node.children.size()) {
                        throw "EDIFACT-EDMD-ERROR", sprintf("group %y has no children", node.id);
                    }
                    validateStructure(node.children);
                } else if (node.kind == "segment") {
                    if (!node.name || !node.name.size()) {
                        throw "EDIFACT-EDMD-ERROR", sprintf("segment %y missing name", node.id);
                    }
                }
            }
        }

        private hash<auto> parseCodelistsFromUncl(string contents) {
            hash<auto> out = {};
            list<string> lines = contents.split("\n");
            *string current_element;
            *string current_code;
            foreach string raw in (lines) {
                string line = sanitizeLine(raw);
                if (!line.size()) {
                    continue;
                }
                if (*list m = (line =~ x/^[ +*#|X-]{0,5}(\d{4})\s+(.+?)(?:\s+\[[A-Z]\])?\s*$/)) {
                    current_element = m[0];
                    out{current_element} = {
                        "codes": {},
                        "name": trim(m[1]),
                    };
                    current_code = NOTHING;
                    continue;
                }
                if (!current_element) {
                    continue;
                }
                if (*list m = (line =~ x/^\s*Desc:\s*(.+)$/)) {
                    out{current_element}.desc = m[0];
                    continue;
                }
                if (line =~ /^\s*Repr:\s*/) {
                    continue;
                }
                if (*list m = (line =~ x/^[ +*#|X-]{0,4}\s([A-Za-z0-9]{1,17})\s+(.+?)\s*$/)) {
                    current_code = m[0];
                    out{current_element}.codes{current_code} = m[1];
                    continue;
                }
                if (current_code && line =~ /^\s{10,}\S/) {
                    out{current_element}.codes{current_code} += " " + trim(line);
                }
            }
            return out;
        }

        private hash<auto> parseCodelistsFromEdcl(string contents) {
            return parseCodelistsFromUncl(contents);
        }

        private *string findEdmdDir(string dir) {
            *string p = resolveExistingPath(dir, "EDMD");
            if (p && is_dir(p)) {
                return p;
            }
            Dir d();
            d.chdir(dir);
            foreach string entry in (d.listFileNames()) {
                string name = basename(entry);
                if (name.rfind("_D.") != -1 || name.rfind("_M.") != -1) {
                    return dir;
                }
            }
            return NOTHING;
        }

        #! A single length is exact. Two dots introduce an upper bound.
        private hash<auto> representation(string text, string path, int n) {
            *list m = (text =~ x/^(an|a|n)(\.\.)?([0-9]+)$/i);
            if (!m || !int(m[2])) {
                throw "EDIFACT-DIR-ERROR", sprintf("%s line %d: invalid representation", get_masked_url(path), n);
            }
            return {"type": m[0], "min_length": m[1] ? 0 : int(m[2]), "max_length": int(m[2])};
        }

        #! Join continuations only while the numbered part lacks its status and cardinality.
        private list<string> partLines(string contents) {
            list<string> lines = contents.split("\n");
            for (int i = 0; i < lines.size(); ++i) {
                string line = sanitizeLine(lines[i]);
                if (line !~ /^ {0,3}\d{3}\s/) {
                    continue;
                }
                int start = i;
                while (line !~ /\s[MC]\s+\S+(?:\s+\S+)?\s*$/ && i + 1 < lines.size()
                        && lines[i + 1] =~ /^\s{5,}\S/) {
                    line += " " + trim(lines[++i]);
                    lines[i] = "";
                }
                lines[start] = line;
            }
            return lines;
        }

        private parseElementsFromEDED(EdifactSchema schema, string contents, string path) {
            list<string> lines = contents.split("\n");
            *hash<EdifactElementDef> current;
            string desc;
            int desc_line = -1;
            int n = 0;
            int header = 0;
            foreach string raw in (lines) {
                ++n;
                string line = sanitizeLine(raw);
                if (!line.size()) {
                    continue;
                }
                if (*list m = (line =~ x/^\s*[+*#|X-]?\s*(\d{4})\s+(.+?)(?:\s+\[[A-Z]\])?\s*$/)) {
                    if (current) {
                        if (!current.type) {
                            throw "EDIFACT-DIR-ERROR", sprintf("%s line %d: missing representation",
                                get_masked_url(path), header);
                        }
                        if (desc) {
                            current.desc = desc;
                        }
                        schema.element_defs{current.id} = current;
                    }
                    header = n;
                    current = <EdifactElementDef>{
                        "id": m[0],
                        "name": trim(m[1]),
                        "type": "",
                        "min_length": 0,
                        "max_length": 0,
                    };
                    desc = "";
                    continue;
                }
                if (!current) {
                    continue;
                }
                if (*list m = (line =~ x/^\s*Desc:\s*(.+)$/)) {
                    desc = m[0];
                    desc_line = n;
                    continue;
                }
                if (*list m = (line =~ x/^\s*Repr:\s*(.*)$/i)) {
                    hash<auto> rep = representation(trim(m[0]), path, n);
                    current.type = rep.type;
                    current.min_length = rep.min_length;
                    current.max_length = rep.max_length;
                    continue;
                }
                if (desc && desc_line == n - 1 && line =~ /^\s{5,}\S/ && line !~ /^\s*\w+:/) {
                    desc_line = n;
                    desc += " " + trim(line);
                }
            }
            if (current) {
                if (!current.type) {
                    throw "EDIFACT-DIR-ERROR", sprintf("%s line %d: missing representation",
                        get_masked_url(path), header);
                }
                if (desc) {
                    current.desc = desc;
                }
                schema.element_defs{current.id} = current;
            }
        }

        private parseCompositesFromEDCD(EdifactSchema schema, string contents, string path) {
            list<string> lines = partLines(contents);
            *hash<EdifactCompositeDef> current;
            string desc;
            int desc_line = -1;
            int n = 0;
            foreach string raw in (lines) {
                ++n;
                string line = sanitizeLine(raw);
                if (!line.size()) {
                    continue;
                }
                if (*list m = (line =~ x/^\s*[+*#|X-]?\s*(C\d{3})\s+(.+?)\s*$/)) {
                    if (current) {
                        if (desc) {
                            current.desc = desc;
                        }
                        schema.composite_defs{current.id} = current;
                    }
                    current = <EdifactCompositeDef>{
                        "id": m[0],
                        "name": trim(m[1]),
                        "components": (),
                    };
                    desc = "";
                    continue;
                }
                if (!current) {
                    continue;
                }
                if (*list m = (line =~ x/^\s*Desc:\s*(.+)$/)) {
                    desc = m[0];
                    desc_line = n;
                    continue;
                }
                if (*list m = (line =~ x/^\s*(\d{3})[ +*#|X-]+(\d{4})\s+(.+?)\s+([MC])\s+(\S+)\s*$/i)) {
                    @discard(representation(m[4], path, n));
                    current.components += <EdifactComponentDef>{
                        "id": m[1],
                        "status": m[3],
                        "min": m[3] == "M" ? 1 : 0,
                        "max": 1,
                        "desc": trim(m[2]),
                    };
                    continue;
                }
                if (line =~ /^ {0,3}\d{3}\s/) {
                    throw "EDIFACT-DIR-ERROR", sprintf("%s line %d: invalid component or segment element",
                        get_masked_url(path), n);
                }
                if (desc && desc_line == n - 1 && line =~ /^\s{5,}\S/ && line !~ /^\s*\w+:/) {
                    desc_line = n;
                    desc += " " + trim(line);
                }
            }
            if (current) {
                if (desc) {
                    current.desc = desc;
                }
                schema.composite_defs{current.id} = current;
            }
        }

        private parseSegmentsFromEDSD(EdifactSchema schema, string contents, string path) {
            list<string> lines = partLines(contents);
            *hash<EdifactSegmentDef> current;
            string desc;
            int desc_line = -1;
            int n = 0;
            foreach string raw in (lines) {
                ++n;
                string line = sanitizeLine(raw);
                if (!line.size()) {
                    continue;
                }
                if (*list m = (line =~ x/^\s*(?:[+*#|X-]\s+)?([A-Z]{3})\s+(.+?)\s*$/)) {
                    if (current) {
                        if (desc) {
                            current.desc = desc;
                        }
                        schema.segment_defs{current.tag} = current;
                    }
                    current = <EdifactSegmentDef>{
                        "tag": m[0],
                        "name": trim(m[1]),
                        "segment_elements": (),
                    };
                    desc = "";
                    continue;
                }
                if (!current) {
                    continue;
                }
                if (*list m = (line =~ x/^\s*Function:\s*(.+)$/)) {
                    desc = m[0];
                    desc_line = n;
                    continue;
                }
                if (*list m = (line =~ x/^\s*(\d{3})[ +*#|X-]+([A-Z0-9]{4})\s+(.+?)\s+([MC])\s+(\d+)(?:\s+(\S+))?\s*$/i)) {
                    if (m[5]) {
                        @discard(representation(m[5], path, n));
                    }
                    current.segment_elements += <EdifactSegmentElementDef>{
                        "id": m[1],
                        "status": m[3],
                        "min": m[3] == "M" ? 1 : 0,
                        "max": int(m[4]),
                        "composite": m[1][0] == "C",
                        "desc": trim(m[2]),
                    };
                    continue;
                }
                if (line =~ /^ {0,3}\d{3}\s/) {
                    throw "EDIFACT-DIR-ERROR", sprintf("%s line %d: invalid component or segment element",
                        get_masked_url(path), n);
                }
                if (desc && desc_line == n - 1 && line =~ /^\s{5,}\S/ && line !~ /^\s*\w+:/) {
                    desc_line = n;
                    desc += " " + trim(line);
                }
            }
            if (current) {
                if (desc) {
                    current.desc = desc;
                }
                schema.segment_defs{current.tag} = current;
            }
        }

        #! Loads a release from a directory of flat files
        /** @param dir directory path containing EDIFACT directory files
            @param release release identifier (ex: "D01B")
            @param opts options:
                - encoding: character encoding for the whole file. By default valid UTF-8 is preserved.
                  A DOS directory with box drawing and the legacy directory character repertoire falls
                  back to CP850. For other encodings give an explicit name such as ISO-8859-1.
                - files: list of file names to read
                - raw_storage: "paths" (default: the paths of the files) or "contents" (the contents of the files);
                  a name that is not that of a file or directory in \a dir is that of the first file whose name is
                  the name followed by a dot and a suffix (ex: \c EDSD for \c EDSD.99Z); "contents" reads only files
                - parse: parse elements/composites/segments (default: True)

            @throw PERMISSION-DENIED the calling code is restricted from the file system and gives a local file, also
                when the object was lent to it (see @ref sandbox_caller_domains,
                <a href="https://github.com/qoretechnologies/qore/issues/6980">issue 6980</a>)
        */
        EdifactSchema loadFromFlatDir(string dir, string release, *hash<auto> opts) {
            check_caller_file_access(sprintf("the EDIFACT directory %y", dir));
            if (!is_dir(dir)) {
                throw "EDIFACT-DIR-ERROR", sprintf("directory not found: %s", get_masked_url(dir));
            }
            list<string> files = opts.files ?? ("EDMD", "EDSD", "EDCD", "EDED", "EDCL");
            string raw_storage = opts.raw_storage ?? "paths";
            bool do_parse = opts.parse ?? True;
            *string encoding = opts.encoding;
            EdifactSchema schema(release);
            schema.meta.source = "flat-dir";
            schema.meta.loader_version = DirectoryLoaderVersion;
            schema.meta.release = release;
            schema.meta.source_dir = dir;
            schema.meta.raw_storage = raw_storage;
            schema.meta.parsed = False;

            if (raw_storage == "contents") {
                schema.raw.files = loadRawFiles(dir, files, encoding);
            } else if (raw_storage == "paths") {
                hash<string, string> paths = {};
                foreach string name in (files) {
                    *string path = resolveExistingPath(dir, name);
                    if (!path) {
                        path = findFileByPrefix(dir, name);
                    }
                    if (path) {
                        paths{name} = path;
                    }
                }
                schema.raw.files = paths;
            } else {
                throw "EDIFACT-DIR-ERROR", sprintf("invalid raw_storage option: %y", raw_storage);
            }

            if (do_parse) {
                *string eded_path = findFileByPrefix(dir, "EDED");
                *string edcd_path = findFileByPrefix(dir, "EDCD");
                *string edsd_path = findFileByPrefix(dir, "EDSD");
                *string edmd_dir = findEdmdDir(dir);
                *string edcl_path = findFileByPrefix(dir, "EDCL");
                *string uncl_path = findFileByPrefix(dir, "UNCL");
                if (!uncl_path) {
                    *string uncl_dir = resolveExistingPath(dir, "UNCL");
                    if (uncl_dir) {
                        uncl_path = findFileByPrefix(uncl_dir, "UNCL");
                    }
                }
                if (eded_path) {
                    parseElementsFromEDED(schema, readDirectoryFile(eded_path, encoding), eded_path);
                }
                if (edcd_path) {
                    parseCompositesFromEDCD(schema, readDirectoryFile(edcd_path, encoding), edcd_path);
                }
                if (edsd_path) {
                    parseSegmentsFromEDSD(schema, readDirectoryFile(edsd_path, encoding), edsd_path);
                }
                if (edmd_dir) {
                    bool strict_edmd = opts.strict ?? False;
                    schema.message_defs = parseMessagesFromEdmdDir(edmd_dir, release, strict_edmd, encoding);
                }
                if (edcl_path) {
                    schema.codelists.edcl = parseCodelistsFromEdcl(
                        readDirectoryFile(edcl_path, encoding)
                    );
                }
                if (uncl_path) {
                    schema.codelists.uncl = parseCodelistsFromUncl(
                        readDirectoryFile(uncl_path, encoding)
                    );
                }
                schema.meta.parsed = True;
                hash<string, string> parsed_files = {};
                if (eded_path) {
                    parsed_files{"EDED"} = eded_path;
                }
                if (edcd_path) {
                    parsed_files{"EDCD"} = edcd_path;
                }
                if (edsd_path) {
                    parsed_files{"EDSD"} = edsd_path;
                }
                if (edmd_dir) {
                    parsed_files{"EDMD"} = edmd_dir;
                }
                if (edcl_path) {
                    parsed_files{"EDCL"} = edcl_path;
                }
                if (uncl_path) {
                    parsed_files{"UNCL"} = uncl_path;
                }
                schema.meta.parsed_files = parsed_files;
            }

            if (do_parse ? !schema.element_defs && !schema.segment_defs && !schema.composite_defs
                    && !schema.message_defs && !schema.codelists.uncl && !schema.codelists.edcl
                    : !schema.raw.files) {
                throw "EDIFACT-DIR-ERROR", sprintf("no directory records for release %y in %s",
                    release, get_masked_url(dir));
            }
            return schema;
        }
    }
}
