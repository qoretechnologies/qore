# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore GivenPaths class definition

/*  GivenPaths.qc Copyright (C) 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the ConnectionProvider module
namespace ConnectionProvider {
#! The paths of a connection in which environment variables were replaced, as they were written and as they are used
/** The class is not public: only this module makes the errors of a connection without the values of the variables
*/
class GivenPaths {
    private:internal {
        #! The options as they were written
        *hash<string, string> given_opts;

        #! The options with the values of the variables
        *hash<string, string> used_opts;

        #! The path of the URL as it was written, if variables were replaced in it
        *string given_path;

        #! The path of the URL with the values of the variables
        string used_path;
    }

    #! Creates the object
    /** @param given_opts the options in which variables were replaced, as they were written
        @param used_opts these options with the values of the variables
        @param given_path the path of the URL as it was written, if variables were replaced in it
        @param used_path the path of the URL with the values of the variables
    */
    constructor(*hash<string, string> given_opts, *hash<string, string> used_opts, *string given_path,
            *string used_path) {
        self.given_opts = given_opts;
        self.used_opts = used_opts;
        self.given_path = given_path;
        self.used_path = used_path ?? "";
    }

    #! Returns the error with the path as it was written, or @ref nothing if the error names none of the paths
    *hash<ExceptionInfo> getError(hash<ExceptionInfo> ex) {
        try {
            return findError(ex);
        } catch (hash<ExceptionInfo> ex0) {
            # a path that is not valid in its encoding cannot be compared or given
            return <ExceptionInfo>{
                "err": ex.err,
                "desc": "the error cannot be given, as a path of the connection is not valid in its encoding",
            };
        }
    }

    #! Returns the error with the path as it was written, or @ref nothing if the error names none of the paths
    private:internal *hash<ExceptionInfo> findError(hash<ExceptionInfo> ex) {
        string text = "";
        *hash<ExceptionInfo> i = ex;
        while (i) {
            # an error of the resolver or of a connection names a host, which can have the name of a file; a client can
            # give it as the description of an error of its own
            if (!GivenPaths::isConnectError(i)) {
                # other arguments, such as the answer of a server, do not say what the error is about
                text += sprintf("%s\n%s\n", i.desc, i.arg.typeCode() == NT_STRING ? i.arg : "");
            }
            i = i.next;
        }
        # the longest path that the error names: one path can be the beginning of another
        string named = "";
        string given;
        string prefix;
        foreach hash<auto> opt in (used_opts.pairIterator()) {
            if ((*string path = GivenPaths::getNamedPath(text, given_opts{opt.key}, opt.value))
                && path.length() > named.length()) {
                named = path;
                given = GivenPaths::withoutType(given_opts{opt.key});
                prefix = sprintf("the path of the %y option: ", opt.key);
            }
        }
        if (exists given_path && (*string path = GivenPaths::getNamedPath(text, given_path, used_path))
            && path.length() > named.length()) {
            named = path;
            given = given_path;
            prefix = "";
        }
        if (!named) {
            return;
        }
        if (*hash<auto> e = get_expanded_path_error(given, named, ex, True)) {
            return <ExceptionInfo>{
                "err": e.err,
                "desc": prefix + e.desc,
                "arg": e.arg,
            };
        }
    }

    #! Returns @ref True for an error of the resolver or of a connection, also if it is the description of another error
    private:internal static bool isConnectError(hash<ExceptionInfo> ex) {
        try {
            return sprintf("%s: %s", ex.err, ex.desc)
                =~ /^([\w-]+: )?(QOREADDRINFO-GETINFO-ERROR|SOCKET-CONNECT-ERROR): /;
        } catch (hash<ExceptionInfo> ex0) {
            # a description that is not valid in its encoding cannot be compared
            return False;
        }
    }

    #! Returns a path without the type or the scheme in front of it, ex: \c "FILE:/path" or \c "file:///path"
    /** A type has more than one letter, as one letter is a drive
    */
    private:internal static string withoutType(string path) {
        path =~ s/^(file:\/\/|[A-Za-z]{2,}::?)//;
        return path;
    }

    #! Returns the path that the text names
    /** @param text the text
        @param given the path as it was written
        @param used the path with the values of the variables

        @return the path as the text names it, also for a file below it, or @ref nothing; for a file of a directory of
        credential caches (\c "DIR::<path>") this can be its directory, unless \a given shows it
    */
    private:internal static *string getNamedPath(string text, string given, string used) {
        if (!used.val()) {
            return;
        }
        if (GivenPaths::holdsPath(text, used)) {
            return used;
        }
        # an error names the file of a Kerberos option without the type in front of it
        string path = GivenPaths::withoutType(used);
        if (path.val() && GivenPaths::holdsPath(text, path)) {
            return path;
        }
        # such an error can have the name of a key table or cache in memory or in a keyring with a prefix of the module
        if (used =~ /^(MEMORY|KEYRING):/) {
            # the names in a keyring follow its kind: "process:<collection>:<name>"; the collection can be empty
            list<string> names = used =~ /^KEYRING:/ ? path.split(":") : (path,);
            if (names.size() > 1) {
                shift names;
            }
            # the host's own names have no prefix; the library gives a collection as "<kind>:<collection>:<collection>",
            # also if it is a number, which looks like a port after a path
            if (names.size() == 1 && GivenPaths::holdsText(text, path + ":" + names[0], False)) {
                return path;
            }
            foreach string name in (names) {
                if (name.val() && GivenPaths::holdsName(text, name)) {
                    return path;
                }
            }
        }
        if (absolute_path(path) && GivenPaths::holdsPath(text, normalize_dir(path))) {
            return normalize_dir(path);
        }
        if (used !~ /^DIR::/) {
            return;
        }
        # an error names the directory of such a file as it was written
        path =~ s/\/+[^\/]*$//;
        if (path.val() && GivenPaths::withoutType(given).find(path) != 0 && GivenPaths::holdsPath(text, path, True)) {
            return path;
        }
    }

    #! Returns @ref True if the text holds the name after a prefix of the module for code that a sandbox governs
    private:internal static bool holdsName(string text, string name) {
        try {
            int pos = -1;
            while ((pos = text.find("-" + name, pos + 1)) != -1) {
                if (text.substr(0, pos) =~ /qore-sandbox-(d[0-9a-fA-F]+|p\d+)$/
                    && text.substr(pos + name.length() + 1, 1) !~ /^\w/) {
                    return True;
                }
            }
            return False;
        } catch (hash<ExceptionInfo> ex) {
            if (text.encoding() == "ISO-8859-1") {
                rethrow;
            }
            return GivenPaths::holdsName(GivenPaths::asBytes(text), GivenPaths::asBytes(name));
        }
    }

    #! Returns the string with one character for each byte: also a string that is not valid can be searched like this
    private:internal static string asBytes(string str) {
        return force_encoding(str, "ISO-8859-1");
    }

    #! Returns @ref True if the text holds the path as a path of its own, as it is or as a value that is given in quotes
    /** @param text the text
        @param path the path
        @param exact do not accept a file below the path
    */
    private:internal static bool holdsPath(string text, string path, bool exact = False) {
        if (GivenPaths::holdsText(text, path, exact)) {
            return True;
        }
        # "%y" writes quotes, backslashes and control characters as escape sequences
        string quoted = sprintf("%y", path);
        quoted = quoted.substr(1, quoted.length() - 2);
        return quoted != path && GivenPaths::holdsText(text, quoted, exact);
    }

    #! Returns @ref True if the text holds the path as a path of its own
    /** The same text as a part of a longer name, as the host of a URL or before a port number is no path.  A text that
        begins with an absolute path has the value of the variable also if more follows, such as the number of a line;
        the file of another option or of no option with the same beginning is therefore taken for this one.  A relative
        path is also the path of a file beside it with a suffix, such as the public key of a private key
        (\c "keys/id.pub"): a path with a directory with any suffix, and a single name, which can be the beginning of
        the name of a host, with \c ".pub"

        @param text the text
        @param path the path
        @param exact do not accept a file below the path
    */
    private:internal static bool holdsText(string text, string path, bool exact) {
        try {
            int pos = -1;
            while ((pos = text.find(path, pos + 1)) != -1) {
                string before = pos > 1 ? text.substr(pos - 2, 2) : text.substr(0, pos);
                string after = text.substr(pos + path.length(), 6);
                if (before !~ /[\w.@-]$/ && (absolute_path(path) || before != "//")
                    && (absolute_path(path) || path[path.length() - 1] == DirSep
                        || (after !~ /^([\w-]|:\d)/
                            && (path.find(DirSep) != -1 || after !~ /^\.(?!pub([^\w.-]|\.?(\s|$)))\w/)))
                    && (!exact || after !~ /^\/[^\s"']/)) {
                    return True;
                }
            }
            return False;
        } catch (hash<ExceptionInfo> ex) {
            if (text.encoding() == "ISO-8859-1") {
                rethrow;
            }
            # a text that is not valid in its encoding cannot be searched like this
            return GivenPaths::holdsText(GivenPaths::asBytes(text), GivenPaths::asBytes(path), exact);
        }
    }
}

#! Base class of poll operations of connections whose errors give the paths of the connection as they were written
/** The connection decides when it creates the operation whether its errors do so, as another thread can continue it
    (see @ref ConnectionProvider::AbstractConnection::givePathErrors() "AbstractConnection::givePathErrors()")

    @since %ConnectionProvider 3.26
*/
public class GivenPathsUser {
    private:internal {
        *GivenPaths given_paths;

        # the Program of the code that may not receive the values of the host and that caused the creation of the
        # operation, if there is such code
        *int created_for = SandboxManager::callerMayReceiveHostSecrets()
            ? NOTHING
            : SandboxManager::getCallerProgramId();
    }

    #! Sets the paths that the errors of the operation give as they were written
    /** Only the connections of this module can create the first argument.  The first paths stay, so a connection of
        other code cannot change what the errors of an operation show that a connection of the host returned.

        @param paths the paths; the class of the object is not public, so it is not named here: the Java class of a
        poll operation has this method and could not be loaded with a class that is not exported
        @param created_only do nothing if the operation was not created for the %Program of the calling code, or if
        that code may receive the values of the host: for a connection that restricted code created, which can be
        given an operation of other code
    */
    final setGivenPaths(object paths, bool created_only) {
        # refuses an object of any other class
        GivenPaths given = cast<GivenPaths>(paths);
        if (!given_paths && (!created_only
            || (exists created_for && created_for == SandboxManager::getCallerProgramId()))) {
            given_paths = given;
        }
    }

    #! Throws the error to give instead of one that names a path of the connection, if there is one
    /** @param ex the error
    */
    final private throwGivenPathError(hash<ExceptionInfo> ex) {
        if (given_paths && (*hash<ExceptionInfo> e = given_paths.getError(ex))) {
            throw e.err, e.desc, e.arg;
        }
    }
}
}
