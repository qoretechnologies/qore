# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file EdifactDirectoryCache.qc EDIFACT directory cache utilities

/*  EdifactDirectoryCache.qc Copyright 2026 Qore Technologies, s.r.o.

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
    public const EdifactCacheEnvVar = "QORE_EDIFACT_DIRCACHE";
    public const EdifactCacheDefaultRoot = "~/.qore/edifact";
    const DirectoryLoaderVersion = 2;

    public const EdifactCacheSchemaFile = "schema.qv";

    #! Cache helper for EDIFACT directory schemas
    public class EdifactDirectoryCache {
        private {
            #! the cache root directory given to the constructor, if any
            *string root;
        }

        #! Creates the cache helper
        /** @param root the cache root directory; if not given, the directory in the \c QORE_EDIFACT_DIRCACHE
            environment variable, or \c ~/.qore/edifact

            For code restricted from external information (@ref Qore::PO_NO_EXTERNAL_INFO "PO_NO_EXTERNAL_INFO",
            see @ref Qore::SandboxManager::callerMayReadExternalInfo()
            "SandboxManager::callerMayReadExternalInfo()"), the environment is empty, as it is in that code itself:
            neither \c QORE_EDIFACT_DIRCACHE nor \c HOME is read, so such code gives a root that does not start
            with \c "~" (otherwise \c EDIFACT-CACHE-ERROR is raised when the cache is used; see
            @ref sandbox_ambient_host_data)

            @throw PERMISSION-DENIED the calling code is restricted from the file system and gives a local file, also
                when the object was lent to it (see @ref sandbox_caller_domains,
                <a href="https://github.com/qoretechnologies/qore/issues/6980">issue 6980</a>)
        */
        constructor(*string root) {
            if (root) {
                # the root is the creator's input (qore#6980)
                check_creator_file_access(sprintf("the EDIFACT cache directory %y", root));
            }
            self.root = root;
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

        private string expandUserPath(string path) {
            if (!path.size() || path[0] != "~") {
                return path;
            }
            # the environment of the host only for a caller that could read it itself (qore#7586)
            if (!SandboxManager::callerMayReadExternalInfo()) {
                throw "EDIFACT-CACHE-ERROR", "cannot expand '~' in the cache path: the home directory is external "
                    "information, which the calling code may not read (PO_NO_EXTERNAL_INFO); give the cache root "
                    "explicitly";
            }
            string home = getenv("HOME") ?? "";
            if (!home.size()) {
                throw "EDIFACT-CACHE-ERROR", "HOME is not set; cannot expand '~' in cache path";
            }
            if (path == "~") {
                return home;
            }
            if (path.size() > 1 && path[1] == "/") {
                return home + path.substr(1);
            }
            return path;
        }

        string getCacheRoot() {
            # the environment of the host only for a caller that could read it itself (qore#7586)
            string dir = root.val()
                ? root
                : ((SandboxManager::callerMayReadExternalInfo() ? getenv(EdifactCacheEnvVar) : NOTHING)
                    ?? EdifactCacheDefaultRoot);
            return expandUserPath(dir);
        }

        string getReleaseRoot(string release) {
            # a release names one directory of the cache (qore#6980)
            if (!release.val() || release =~ /[\/\\]/ || release == "." || release == "..") {
                throw "EDIFACT-CACHE-ERROR", sprintf("invalid release name %y: it must name one directory", release);
            }
            return joinPath(joinPath(getCacheRoot(), "UN/EDIFACT"), release);
        }

        string getSchemaPath(string release) {
            return joinPath(getReleaseRoot(release), EdifactCacheSchemaFile);
        }

        private ensureDir(string path) {
            mkdir(path, 0700, True);
        }

        private string serializeCacheString(string val) {
            string out;
            foreach string ch in (val.splitChars()) {
                int code = ord(ch);
                if (ch == "\\") {
                    out += "\\\\";
                } else if (ch == "\"") {
                    # Util::parse_to_qore_value() ends a quoted string at the next double quote, whatever precedes it
                    out += "\\x22";
                } else if (code == 0x0a) {
                    out += "\\n";
                } else if (code == 0x0d) {
                    out += "\\r";
                } else if (code == 0x09) {
                    out += "\\t";
                } else if (code < 0x20 || code == 0x7f) {
                    out += sprintf("\\x%02x", code);
                } else {
                    out += ch;
                }
            }
            return "\"" + out + "\"";
        }

        #! Decodes the escape sequences that serializeCacheString() writes
        /** Util::parse_to_qore_value() reads a quoted string up to the next quote character and decodes no escape
            sequences.  A backslash that does not start one of them is kept as it is; a cache written before the
            double quote was written as <tt>\\x22</tt> has no double quote in its strings, as
            Util::parse_to_qore_value() could not read them
        */
        private string decodeCacheString(string val) {
            if (val.find("\\") == -1) {
                return val;
            }
            list<string> chars = val.splitChars();
            int size = chars.size();
            string out = "";
            for (int i = 0; i < size; ++i) {
                string ch = chars[i];
                if (ch != "\\" || (i + 1) == size) {
                    out += ch;
                    continue;
                }
                switch (chars[i + 1]) {
                    case "\\": out += "\\"; ++i; break;
                    case "\"": out += "\""; ++i; break;
                    case "n": out += "\n"; ++i; break;
                    case "r": out += "\r"; ++i; break;
                    case "t": out += "\t"; ++i; break;
                    case "x": {
                        # only the ASCII characters that serializeCacheString() writes this way
                        if ((i + 3) < size && (chars[i + 2] + chars[i + 3]) =~ /^[0-7][0-9a-fA-F]$/) {
                            out += chr(parse_hex_string(chars[i + 2] + chars[i + 3])[0]);
                            i += 3;
                        } else {
                            out += ch;
                        }
                        break;
                    }
                    default:
                        out += ch;
                        break;
                }
            }
            return out;
        }

        #! Decodes the escape sequences in the strings and hash keys of a value that Util::parse_to_qore_value() read
        private auto decodeCacheValue(auto val) {
            switch (val.typeCode()) {
                case NT_STRING:
                    return decodeCacheString(val);
                case NT_LIST: {
                    list<auto> out = ();
                    foreach auto item in (val) {
                        push out, decodeCacheValue(item);
                    }
                    return auto_cast(out);
                }
                case NT_HASH: {
                    hash<auto> out = {};
                    foreach hash<auto> i in (val.pairIterator()) {
                        out{decodeCacheString(i.key)} = decodeCacheValue(i.value);
                    }
                    return auto_cast(out);
                }
            }
            return val;
        }

        private string serializeCacheValue(auto val) {
            if (val === NOTHING) {
                throw "SERIALIZATION-ERROR", "cannot serialize NOTHING value";
            }
            switch (val.typeCode()) {
                case NT_STRING:
                    return serializeCacheString(val);
                case NT_INT:
                    return sprintf("%d", val);
                case NT_FLOAT:
                    return Util::serialize_to_string(val);
                case NT_BOOLEAN:
                    return val ? "true" : "false";
                case NT_DATE:
                    return serializeCacheString(val.format("IF"));
                case NT_LIST:
                    if (!val.size()) {
                        return "()";
                    }
                    string out = "(";
                    for (int i = 0; i < val.size(); ++i) {
                        if (i) {
                            out += ",";
                        }
                        out += serializeCacheValue(val[i]);
                    }
                    # Util::parse_to_qore_value() reads "(x)" as x and "(x,)" as a list with one element
                    return out + (val.size() == 1 ? ",)" : ")");
                case NT_HASH:
                    if (!val.size()) {
                        return "{}";
                    }
                    string out = "{";
                    list<string> key_list = sort(keys val);
                    for (int i = 0; i < key_list.size(); ++i) {
                        string key = key_list[i];
                        if (i) {
                            out += ",";
                        }
                        out += serializeCacheString(key) + "=" + serializeCacheValue(val{key});
                    }
                    return out + "}";
            }
            throw "SERIALIZATION-ERROR", sprintf("cannot serialize values of type %y", val.type());
        }

        #! Loads a cached schema for a release if available
        /** @param release the release
            @param opts options:
                - cache_error: how to handle a cache file that cannot be read or whose contents are not a valid
                  schema: \c "ignore" (return \c NOTHING), \c "warn" (the default: return \c NOTHING with a warning)
                  or \c "error" (raise \c EDIFACT-CACHE-ERROR)
                - cache_warnings: a reference to a list that receives the warnings; otherwise they are written to
                  \c stderr if terminal I/O is allowed

            @return the cached schema, or \c NOTHING if the release has no cache file or the cache cannot be used
            (see \c cache_error)

            @throw EDIFACT-CACHE-ERROR invalid option; the cache cannot be used and \c cache_error is \c "error"

            Other errors are raised as they are
        */
        *EdifactSchema loadSchema(string release, *hash opts = NOTHING) {
            # the cache is read with the module's access: not for code restricted from the file system (qore#6980)
            check_creator_file_access("the EDIFACT cache");
            string schema_path = getSchemaPath(release);
            # hstat() returns NOTHING for a path that does not exist
            if (!hstat(schema_path)) {
                return NOTHING;
            }
            string cache_error = opts ? (opts.cache_error ?? "warn") : "warn";
            auto cache_warnings = opts ? opts.cache_warnings : NOTHING;
            if (cache_error != "ignore" && cache_error != "warn" && cache_error != "error") {
                throw "EDIFACT-CACHE-ERROR", sprintf("invalid cache_error value: %y", cache_error);
            }
            if (cache_warnings != NOTHING && cache_warnings.typeCode() != NT_LIST) {
                throw "EDIFACT-CACHE-ERROR", "cache warnings target must be a list";
            }
            try {
                string contents = FileLocationHandler::getTextFileFromLocation(schema_path);
                hash data = cast<hash>(decodeCacheValue(Util::parse_to_qore_value(contents)));
                # Caches written by the old flat directory parser can silently omit records.
                if (data.meta.source == "flat-dir" && data.meta.loader_version != DirectoryLoaderVersion) {
                    return NOTHING;
                }
                return new EdifactSchema(data);
            } catch (hash<ExceptionInfo> ex) {
                # a cache file that cannot be opened or read, or whose contents are not a valid schema
                if (ex.err == "LOCATION-ERROR" || ex.err == "FILE-ERROR"
                    || ex.err == "FILE-OPEN2-ERROR" || ex.err == "FILE-READ-ERROR"
                    || ex.err == "PARSE-ERROR" || ex.err == "PARSE-EXCEPTION"
                    || ex.err == "RUNTIME-TYPE-ERROR" || ex.err == "RUNTIME-OVERLOAD-ERROR"
                    || ex.err == "SERIALIZATION-ERROR" || ex.err == "RUNTIME-CAST-ERROR") {
                    if (cache_error == "error") {
                        throw "EDIFACT-CACHE-ERROR",
                            sprintf("cache load failed for release %y: %y: %y", release, ex.err, ex.desc);
                    }
                    if (cache_error == "warn") {
                        string msg = sprintf("cache load failed for release %y: %y: %y",
                            release, ex.err, ex.desc);
                        if (cache_warnings != NOTHING) {
                            push cache_warnings, msg;
                        } else if (SandboxManager::isTerminalIoAllowed()) {
                            stderr.printf("%s\n", msg);
                        }
                    }
                    return NOTHING;
                }
                rethrow;
            }
        }

        #! Writes a schema to the cache
        writeSchema(EdifactSchema schema) {
            check_creator_file_access("the EDIFACT cache");
            string release_root = getReleaseRoot(schema.release);
            ensureDir(release_root);
            string schema_path = getSchemaPath(schema.release);
            string contents = serializeCacheValue(schema.toHash());
            # a random suffix, not the PID, which is external information that the calling code may not read (qore#9153)
            string tmp_path = sprintf("%s.%s.tmp", schema_path, get_random_bytes(8).toHex());
            FileLocationHandler::writeFileToLocation(tmp_path, contents);
            rename(tmp_path, schema_path);
        }
    }
}
