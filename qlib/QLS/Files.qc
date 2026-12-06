# -*- mode: qore; indent-tabs-mode: nil -*-

/*  Files.qc Copyright 2017 - 2026 Qore Technologies, s.r.o.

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

public namespace QLS {

public namespace Files {

public const QORE_EXTENSIONS = {
    # Qore file extensions
    "q":        "Qore script",
    "ql":       "Qore library",
    "qc":       "Qore class",
    "qm":       "Qore user module",
    "qr":       "Qore script",
    "qtest":    "Qore unit test",

    # Qorus file extensions
    "qclass":   "Qorus class",
    "qconn":    "Qorus connection",
    "qwf":      "Qorus workflow definition",
    "qsd":      "Qorus service",
    "qfd":      "Qorus functions",
    "qjob":     "Qorus job",
    "qconst":   "Qorus constant",
    "qsm":      "Qorus schema module",
    "qstep":    "Qorus workflow step",
    "qmc":      "Qorus mapper code",
};

#! The maximum size of the interpreter line (\c "#!...") of a script that is checked, as Linux reads it
const MaxInterpreterLineSize = 256;

#! Returns True if the given file is a %Qore source file
/** @param path the path of the file; a symbolic link is followed

    @return True if the file is a regular file with an extension in @ref QORE_EXTENSIONS, or a script whose first
    line, in its first 256 bytes, runs \c qore, as in \c "#!/usr/bin/env qore"; False for other files, AOT build
    artifacts, files that are not regular files, such as named pipes, and files that cannot be read
*/
public bool sub is_valid_qore_file(string path) [dom=FILESYSTEM] {
    *hash<StatInfo> info = hstat(path);
    if (!info) {
        # return False if we can't stat() the file
        return False;
    }
    # only regular files are source files; opening a named pipe, for example, would wait for a writer
    if (info.type != "REGULAR") {
        return False;
    }

    # AOT build artifacts are binary metadata/code, not parseable Qore source.
    # Avoid probing them as text when qlib contains generated .qmod symlinks.
    if (path =~ /\.(qmod|qo|qoa)(\.d)?$/i) {
        return False;
    }

    *string ext = (path =~ x/\.([a-z0-9]+)$/i)[0];
    if (ext && QORE_EXTENSIONS{ext}) {
        return True;
    }

    # here we are trying to simulate magic as specified in Freedesktop's
    # Shared MIME-info Database specification.
    # For Qore we just assume that "#!/usr/bin/env qore" is used
    try {
        ReadOnlyFile f(path);
        # the interpreter line is searched for in the first bytes of the file only; reading a line would read a
        # file without a line break, such as generated JSON, completely, one byte at a time
        *binary prefix = f.readBinary(MaxInterpreterLineSize);
        if (!prefix) {
            return False;
        }
        int eol = prefix.find(<0a>);
        if (eol >= 0) {
            prefix = prefix.substr(0, eol);
        }
        string line = prefix.toString("UTF-8");
        if (line.size() && line[line.size() - 1] == "\r") {
            line = line.substr(0, line.size() - 1);
        }
        return (line =~ /^#!\/usr\/bin\/env qore/)
            || (line =~ /^#![^ ]+\/qore($| )/);
    } catch (hash<ExceptionInfo> ex) {
        # ignore exceptions and return False
    }

    return False;
}

#! Directory name patterns that are not searched for source files by default
/** Patterns are shell-style globs (@c * and <tt>?</tt>) matched against the name of each subdirectory; version control
    metadata, dependency trees, agent worktrees and build output hold copies of sources or generated files that
    would otherwise be indexed again.
*/
public const DefaultExcludeDirs = (
    ".git",
    ".hg",
    ".svn",
    ".claude",
    ".vscode-test",
    "node_modules",
    "build",
    "build-*",
);

#! Source files larger than this are not indexed by default (8 MiB)
public const DefaultMaxIndexFileSize = 8 * 1024 * 1024;

#! Options for finding source files
public hashdecl FileScanOptions {
    #! Shell-style glob patterns for subdirectory names that are not searched
    list<string> excludeDirs = DefaultExcludeDirs;

    #! Files larger than this many bytes are skipped; 0 means no limit
    int maxFileSize = DefaultMaxIndexFileSize;
}

#! Returns a regular expression matching any of the given shell-style glob patterns
/** @param patterns glob patterns using @c * and <tt>?</tt>

    @return an anchored regular expression, or @ref nothing if there are no patterns
*/
public *string sub glob_list_to_regex(list<string> patterns) {
    list<string> alternatives = ();
    foreach string pattern in (patterns) {
        string re;
        for (int i = 0; i < pattern.size(); ++i) {
            string c = pattern[i];
            switch (c) {
                case "*":
                    re += ".*";
                    break;
                case "?":
                    re += ".";
                    break;
                default:
                    if (c =~ /[\\^$.|+(){}\[\]]/) {
                        re += "\\";
                    }
                    re += c;
                    break;
            }
        }
        push alternatives, re;
    }
    return alternatives ? "^(" + alternatives.join("|") + ")$" : NOTHING;
}

#! Returns @ref True if the given path is not indexed according to the options
/** A path is excluded if any directory component below @p root matches an exclude pattern, or if the file is
    larger than the maximum file size.

    @param path the absolute file path
    @param root the root directory that was scanned
    @param opts the scan options

    @return @ref True if the file would not have been found by find_qore_files() with the same options
*/
public bool sub is_excluded_path(string path, string root, hash<FileScanOptions> opts = <FileScanOptions>{}) {
    if (opts.maxFileSize > 0) {
        *hash<StatInfo> info = hstat(path);
        if (info && info.size > opts.maxFileSize) {
            return True;
        }
    }
    *string excludeRegex = glob_list_to_regex(opts.excludeDirs);
    if (!excludeRegex) {
        return False;
    }
    string rel = path;
    string prefix = root + DirSep;
    if (path.equalPartial(prefix)) {
        rel = path.substr(prefix.size());
    }
    list<string> components = rel.split(DirSep);
    # the last component is the file name
    pop components;
    foreach string component in (components) {
        if (regex(component, excludeRegex)) {
            return True;
        }
    }
    return False;
}

#! Find files in given root path
/** Subdirectories matching @ref QLS::Files::FileScanOptions::excludeDirs "FileScanOptions.excludeDirs" are not
    searched, files larger than @ref QLS::Files::FileScanOptions::maxFileSize "FileScanOptions.maxFileSize" are
    skipped, and each real directory is searched once, so symbolic links cannot cause loops or duplicate results.
    The files of each directory are returned sorted by name, before the files of its subdirectories, so the
    result is the same on every file system.

    @param path the root directory to search
    @param opts the scan options
    @param skippedFiles if given, receives the paths of Qore files skipped because of their size

    @return list of file paths

    @throw WORKSPACE-PATH-ERROR the root directory cannot be opened

    @par Example
    @code{.py}
# index a project but skip generated code and files over 4 MiB
list<string> skipped;
list<string> files = Files::find_qore_files("/src/project", <FileScanOptions>{
    "excludeDirs": Files::DefaultExcludeDirs + ("generated",),
    "maxFileSize": 4 * 1024 * 1024,
}, \skipped);
    @endcode
*/
public list<string> sub find_qore_files(string path, hash<FileScanOptions> opts = <FileScanOptions>{},
        *reference<list<string>> skippedFiles) [dom=FILESYSTEM] {
    hash<string, bool> visited = {};
    list<string> skipped = ();
    list<string> ret = find_qore_files_intern(path, opts, glob_list_to_regex(opts.excludeDirs), \visited,
        \skipped);
    skippedFiles = skipped;
    return ret;
}

#! Searches one directory recursively for find_qore_files()
list<string> sub find_qore_files_intern(string path, hash<FileScanOptions> opts, *string excludeRegex,
        reference<hash<string, bool>> visited, reference<list<string>> skipped) {
    Dir d();
    if (!d.chdir(path)) {
        throw "WORKSPACE-PATH-ERROR", sprintf("%s: cannot open directory: %s", path, strerror());
    }
    visited{realpath(path)} = True;

    list<string> ret = ();

    # sorted, so that files are found and indexed in the same order on every file system
    foreach string entry in (sort(d.listFileNames())) {
        string fpath = sprintf("%s%s%s", path, DirSep, entry);
        if (!is_valid_qore_file(fpath)) {
            continue;
        }
        if (opts.maxFileSize > 0 && hstat(fpath).size > opts.maxFileSize) {
            push skipped, fpath;
            continue;
        }
        push ret, fpath;
    }

    foreach string entry in (sort(d.listDirNames())) {
        if (excludeRegex && regex(entry, excludeRegex)) {
            continue;
        }
        string targ = path + DirSep + entry;
        if (hstat(targ).type != "DIRECTORY") {
            continue;
        }
        try {
            if (visited{realpath(targ)}) {
                continue;
            }
            ret += find_qore_files_intern(targ, opts, excludeRegex, \visited, \skipped);
        } catch (hash<ExceptionInfo> ex) {
            # ignore errors and continue
        }
    }

    return ret;
}

#! Returns the directory of the standard modules that a qmod of a build tree was compiled from, if it has a dependency file
/** @param module_file the path of a compiled module (\c .qmod)

    @return the directory of the module's source, from the first source of the dependency file
    <tt>&lt;module_file&gt;.d</tt> that qcc writes for each module of a build tree (\c --depfile) whose file name is
    the module's with the \c .qm extension; the directory above it for a module in a directory of its own name (ex:
    \c qlib/QLS/QLS.qm gives \c qlib); or @ref nothing if the module has no dependency file or the file names no such
    source.  The dependency file names the sources whatever the name of the build directory, also for a build outside
    the source tree (qore#8697)
*/
public *string sub get_qmod_source_dir(string module_file) [dom=FILESYSTEM] {
    *string name = (module_file =~ x/([^\/]+)\.qmod$/)[0];
    if (!name) {
        return;
    }
    string depfile = module_file + ".d";
    if (!is_file(depfile)) {
        return;
    }
    # the prerequisites of the file's rule, without their escapes
    list<string> paths = ();
    try {
        string text = ReadOnlyFile::readTextFile(depfile);
        # the file is read as the module loader reads it (qore_read_module_depfile()): its rule's target ends at the
        # first colon that is not escaped and is on one line; the prerequisites follow it, separated by blanks and
        # line breaks, where a backslash before a line break continues the rule and a backslash before any other
        # character stands for that character (qcc escapes a space and a backslash in a path with a backslash); the
        # target is not checked
        *list<*string> rule = regex_extract(text, "^[ \\t]*(?:\\\\[^\\n\\r]|[^\\\\: \\t\\n\\r])+[ \\t]*:(.*)\\z",
            RE_DotAll);
        if (!rule) {
            return;
        }
        foreach *string escaped_path in (regex_extract(rule[0] ?? "",
                "((?:\\\\[^\\n\\r]|\\\\\\z|[^ \\t\\n\\r\\\\])+)", RE_Global)) {
            push paths, regex_subst(escaped_path ?? "", "\\\\(.)", "$1", RE_Global | RE_DotAll);
        }
    } catch (hash<ExceptionInfo> ex) {
        # a file that cannot be read, or a path in it that is not valid in the character encoding of the text
        return;
    }
    foreach string path in (paths) {
        if (basename(path) != name + ".qm") {
            continue;
        }
        string dir = dirname(path);
        # a module in a directory of its own name (qlib/<name>/<name>.qm) is in the directory above it
        return basename(dir) == name ? dirname(dir) : dir;
    }
}

#! Returns the directories that are searched for the source files of the standard Qore modules, in order
/** @param module_file the file of the module that the standard modules are found with, as it was loaded
    @param user_module_dir the directory of the installed source modules of this version of Qore, if any
    @param module_dir_env the value of the \c QORE_MODULE_DIR environment variable, if any

    @return the directories, without duplicates; the first one with source files holds the standard modules

    The directory of the module comes first.  A module can be loaded from a compiled qmod in a directory without its
    source: the source directory of a qmod of a build tree comes next, from the source that its dependency file
    (<tt>&lt;qmod&gt;.d</tt>, see get_qmod_source_dir()) names, or else, for a qmod in the \c qlib-qmod directory of
    a build directory of any name, the \c qlib directory beside the build directory (qore#8697); an installed Qore
    installs its source modules in the user module directory.  The directories of the module path in
    \c QORE_MODULE_DIR come last.
*/
public list<string> sub get_std_module_dirs(string module_file, *string user_module_dir, *string module_dir_env)
        [dom=FILESYSTEM] {
    string module_path = dirname(module_file);
    list<string> ret = (module_path,);
    hash<string, bool> seen = {module_path: True};

    *string source_module_path = get_qmod_source_dir(module_file);
    if (!source_module_path) {
        # a qmod of a build directory directly in the source tree: <src>/<build>/qlib-qmod -> <src>/qlib, also for a
        # module in a directory of its own name (<src>/<build>/qlib-qmod/<name>/<name>.qmod), as with a dependency
        # file
        source_module_path = regex_subst(module_path, "^(.*)/[^/]+/qlib-qmod($|/.*$)", "$1/qlib");
    }
    if (!seen{source_module_path} && is_dir(source_module_path)) {
        seen{source_module_path} = True;
        push ret, source_module_path;
    }

    if (user_module_dir) {
        # without a trailing directory separator, so that it is recognized as a duplicate
        user_module_dir = regex_subst(user_module_dir, "(.)/+$", "$1");
        if (!seen{user_module_dir}) {
            seen{user_module_dir} = True;
            push ret, user_module_dir;
        }
    }

    if (module_dir_env) {
        foreach string path in (module_dir_env.split(":")) {
            if (path && !seen{path}) {
                seen{path} = True;
                push ret, path;
            }
        }
    }
    return ret;
}

#! Find standard Qore module files.
/** The standard modules are in the first directory of @ref QLS::Files::get_std_module_dirs() "get_std_module_dirs()"
    that holds Qore source files; the scan options only select the files of that directory, so files skipped because
    of their size never make the search continue in the directories of other modules.

    @param opts the scan options

    @return the matching paths, or an empty list if no standard module files were found or all were skipped
*/
public list<string> sub find_std_modules(hash<FileScanOptions> opts = <FileScanOptions>{}) [dom=FILESYSTEM] {
    # find module path
    Program p(PO_NO_CHILD_PO_RESTRICTIONS | PO_NEW_STYLE);
    p.disableParseOptions(PO_NO_TOP_LEVEL_STATEMENTS);
    p.parse("%requires Util\nint x = 0;", "label", 0);
    hash<auto> mh = p.callFunction("get_module_hash");
    *string filename = mh.Util.filename;
    if (!filename) {
        return ();
    }
    foreach string path in (get_std_module_dirs(filename, get_qore_library_info().UserModuleVerDir,
            ENV.QORE_MODULE_DIR)) {
        if (!is_dir(path)) {
            continue;
        }
        # the first directory with source files holds the standard modules, also when the size limit skips all of
        # them: the later directories hold other modules
        list<string> skipped;
        list<string> moduleFiles = find_qore_files(path, opts, \skipped);
        if (moduleFiles || skipped) {
            return moduleFiles;
        }
    }

    return ();
}

} # namespace Files

} # namespace QLS
