# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FileDataProviderBase class definition

/** FileDataProviderBase.qc Copyright 2023 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the FileDataProvider module
public namespace FileDataProvider {
# proves that the calling code is this module's (see FileDataProviderBase::checkRootAccess()); not exported
class FileProviderKey {
}

#! The base file data provider class
public class FileDataProviderBase inherits DataProvider::AbstractDataProvider {
    public {
        #! Constructor options
        const ConstructorOptions = {
            "lock": <DataProviderOptionInfo>{
                "display_name": "Enforce sandbox",
                "short_desc": "Do not allot access to files outside the root directory",
                "type": AbstractDataProviderTypeMap."bool",
                "desc": "If `True` and `root` is set, then no files may be accessed outside of `root`; symbolic "
                    "links are resolved, so a link that leads outside of `root` is refused",
                "default_value": True,
            },
            "readonly": <DataProviderOptionInfo>{
                "display_name": "Enforce read-only",
                "short_desc": "Enforce read-only operations",
                "type": AbstractDataProviderTypeMap."bool",
                "desc": "If `True` then only read operations will be permitted",
            },
            "root": <DataProviderOptionInfo>{
                "display_name": "Root directory",
                "short_desc": "The root directory for relative paths",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Any root directory for relative paths or for sandboxing access; environment variables "
                    "(`$VAR`, `${VAR}`, `$(VAR)`) are substituted with `Util::substitute_env_vars()`, where an "
                    "undefined variable becomes an empty string and `$` has no escape syntax; code "
                    "that gets no environment variables is given the paths relative to the root directory then",
            },
        };
    }

    private {
        #! Any anchoring dir for filesystem actions
        *string root;

        #! Lock down access to the root?
        bool lock = False;

        #! Read only flag
        bool readonly = False;
    }

    private:internal {
        #! True if code that may use the file system confined the provider to its root (qore#7806)
        transient bool creator_bound;

        #! True if no sandbox governed the code that confined the provider to its root (qore#6980)
        /** Only then do the FsUtil functions of its requests run through @ref fsutil_confined for a caller restricted
            from the file system: the capability masks the file-system policy of a sandbox, which a sandboxed creator
            must not be able to lift by confining a provider itself
        */
        transient bool creator_unsandboxed = False;

        #! The root directory when code that may use the file system confined the provider (qore#6980)
        /** With @ref confined_readonly, what the provider's checks and confinement use whenever it is confined by
            such code (@ref creator_bound): the \c private members \c root, \c lock and \c readonly can be changed
            by a subclass, also of an object that is lent (qore#8007); see getRootDirIntern(), isRootLocked() and
            isReadOnly()
        */
        transient *string confined_root;

        #! The real path of the root directory when code that may use the file system confined the provider (qore#6980)
        /** With @ref confined_readonly, the only state of the provider that @ref fsutil_confined trusts: the
            \c private members of the provider can be changed by a subclass, also of an object that is lent
            (qore#8007), so the capability confines its operation to this snapshot and never to \c root
        */
        transient *string confined_real_root;

        #! The read-only flag of the provider when code that may use the file system confined it (qore#6980)
        transient bool confined_readonly = False;

        #! True if the root directory holds the values of environment variables or comes from an object of the host
        bool root_expanded = False;

        #! The capability that runs the FsUtil functions of a request confined to a root directory (qore#6980)
        /** FsUtil's path functions are in the @ref Qore::DOM_FILESYSTEM "FILESYSTEM" functional domain, so code
            restricted from the file system cannot call them, also through this module.  A provider that code that
            may use the file system confined to a root directory (the data provider of a lent file connection, see
            checkCallerFileAccess()) acts on the files under its root for such a caller deliberately: it runs the
            removal, copy or move through this capability, created in the trusted initialization of the module with
            @ref Qore::SandboxManager::createSystemPolicyCall() "SandboxManager::createSystemPolicyCall()", which
            applies the root confinement itself.  Without it (the module was loaded first by code that may not create
            it), those requests of a restricted caller are refused (fails closed)
        */
        static *code fsutil_confined = FileDataProviderBase::initFsUtilConfined();

        #! The text given for a value that can name the root directory's host path (qore#7954)
        const HiddenPath = "<path not shown>";

        #! The description of an error of the root directory for code that the directory is not shown to
        const RootNotResolved = "the root directory of the data provider cannot be used";

        #! The description of a cancellation or an interruption while the root directory is resolved, for the same code
        const RootCancelled = "the request was cancelled while the root directory of the data provider was resolved";

        #! The description of a cancellation or an interruption of a request, for the same code
        const RequestCancelled = "the request was cancelled";
    }

    private:internal {
        #! True if the "root" option has a reference to an environment variable; \c root is then the text of the option
        bool root_reference = False;

        #! The root directory if \c root is a text with a reference; not serialized
        transient *string root_dir;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        options = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (options.root.val()) {
            if (!has_env_reference(options.root)) {
                root = normalize_dir(options.root);
            } else {
                # the provider keeps the text: the directory is only in a member that is not serialized
                root = options.root;
                root_reference = True;
                root_expanded = True;
                root_dir = EnvReferenceProof::readLocation(root, string sub (string l) { return normalize_dir(l); });
            }
        }
        if (options.lock) {
            lock = True;
        }
        if (options.readonly) {
            readonly = True;
        }
        setCreatorBound();
    }

    #! Creates the object from the arguments
    constructor(*string root, *bool lock, *bool readonly) {
        if (root.val()) {
            self.root = root;
        }
        if (lock) {
            self.lock = True;
        }
        if (readonly) {
            self.readonly = True;
        }
        setCreatorBound();
    }

    #! Refuses a request of code restricted from the file system (qore#7806)
    /** The paths of a request are the caller's input, also when the provider was created by other code and lent to
        it: code restricted from the file system cannot use the provider's actions, unless code that may use the file
        system created the provider with a \c root directory and \c lock (the data provider of a lent file
        connection, for example, see @ref sandbox_lent_connections): the paths are then confined to the root that the
        creator chose.  A host that gives restricted code access to some files can also govern it with a
        @ref Qore::SandboxManager "SandboxManager" whose file-system policy allows them.

        @throw PERMISSION-DENIED the calling code is restricted from the file system (see
        @ref Util::check_caller_file_access() "check_caller_file_access()"), and the provider is not confined to a root
        directory by code that may use the file system
    */
    final private checkCallerFileAccess() {
        if (!creator_bound) {
            check_caller_file_access(sprintf("the paths of a file %y request", getName()));
        }
    }

    #! Creates a child provider with the root, lock and read-only options of this provider (qore#7806)
    /** The child is confined to the root that this provider's creator chose, as this provider is (see
        checkCallerFileAccess())

        @param cls the class of the child provider, a subclass of FileDataProviderBase
        @param key proves that the calling code is this module's

        @return the child provider

        @throw PERMISSION-DENIED see checkRootAccess()
    */
    final private FileDataProviderBase createChildProvider(Class cls, *FileProviderKey key) {
        checkRootAccess(key);
        # the root and flags that the checks use: a confined provider's snapshot (qore#6980)
        FileDataProviderBase child;
        try {
            child = cls.newObject(getRootDirIntern(), isRootLocked(), isReadOnly());
        } catch (hash<ExceptionInfo> ex) {
            # the child does not know yet that its root directory may not be shown
            if (mayShowRoot()) {
                rethrow;
            }
            FileDataProviderBase::throwWithoutRoot(ex);
        }
        # a deserialized provider has none of the transient flags (which are then not set)
        child.root_expanded = root_expanded ? True : False;
        if (root_reference) {
            child.root = root;
            child.root_reference = True;
            child.root_dir = getRootDirIntern();
        }
        child.creator_bound = creator_bound ? True : False;
        child.creator_unsandboxed = creator_unsandboxed ? True : False;
        child.confined_root = confined_root;
        child.confined_real_root = confined_real_root;
        child.confined_readonly = confined_readonly ? True : False;
        return child;
    }

    #! Records whether code that may use the file system confined the provider to its root (qore#7806)
    private:internal setCreatorBound() {
        creator_bound = root.val() && lock && !SandboxManager::isCallerRestricted(DOM_FILESYSTEM);
        creator_unsandboxed = creator_bound && !SandboxManager::isSandboxed();
        if (creator_bound) {
            # what the checks and the confinement of the provider trust from now on; a root that cannot be resolved
            # now gives the capability no root (the requests of a restricted caller that need it are then refused)
            confined_root = normalize_dir(root_dir ?? root);
            confined_real_root = resolveRoot();
            confined_readonly = readonly ? True : False;
        }
    }

    #! Marks the root directory as one that errors do not show to code that may not receive the values of the host
    /** Called by the code that created the provider with a root directory that holds the values of environment
        variables.  The mark can only be set.

        @since FileDataProvider 2.3
    */
    final setRootExpanded() {
        root_expanded = True;
    }

    #! Returns @ref True if an error may show the root directory to the calling code
    /** Code restricted from external information (see
        @ref Qore::SandboxManager::callerMayReadExternalInfo() "SandboxManager::callerMayReadExternalInfo()") gets no
        host path; a root directory made from the environment is shown only to code that may receive the values of the
        host (see
        @ref Qore::SandboxManager::callerMayReceiveHostSecrets() "SandboxManager::callerMayReceiveHostSecrets()"), and
        that gets environment variables if the \c root option has a reference to one (see
        @ref Util::env_vars_allowed() "env_vars_allowed()")
    */
    final private bool mayShowRoot() {
        return SandboxManager::callerMayReadExternalInfo()
            && (!root_expanded || SandboxManager::callerMayReceiveHostSecrets())
            && (!root_reference || env_vars_allowed());
    }

    #! Returns the root directory of the provider: the one that it had when it was confined (qore#6980)
    /** For a provider that code that may use the file system confined (@ref creator_bound), the snapshot
        (@ref confined_root); otherwise \c root
    */
    private:internal *string getRootDirIntern() {
        if (creator_bound) {
            return confined_root;
        }
        if (root_reference && !exists root_dir) {
            # a deserialized provider: replaced for the code that uses it, if it gets environment variables
            root_dir = EnvReferenceProof::readLocation(root, string sub (string l) { return normalize_dir(l); });
        }
        return root_dir ?? root;
    }

    #! Returns the root directory of the provider for the code of a subclass
    /** @param key proves that the calling code is this module's

        @throw PERMISSION-DENIED see checkRootAccess()
    */
    final private *string getRootDir(*FileProviderKey key) {
        checkRootAccess(key);
        return getRootDirIntern();
    }

    #! Refuses the root directory to code that gets no environment variables if the \c root option has a reference
    /** A class that such code declares can call the private methods of a provider that was lent to it (see
        @ref Util::env_vars_allowed() "env_vars_allowed()").  The immediate caller of this module's own subclasses is
        the code that called the module, so they prove with the key that the call is theirs

        @param key proves that the calling code is this module's

        @throw PERMISSION-DENIED the calling code gets no environment variables
    */
    private:internal checkRootAccess(*FileProviderKey key) {
        if (key || !root_reference || env_vars_allowed()) {
            return;
        }
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        if (!caller || caller.restricted) {
            throw "PERMISSION-DENIED", "the root directory of the provider has a reference to an environment variable, "
                "whose value the calling code does not get";
        }
    }

    #! Returns True if the provider is locked to its root directory (qore#6980): always for a confined provider
    final private bool isRootLocked() {
        return creator_bound ? True : (lock ? True : False);
    }

    #! Returns True if the provider is read-only: the flag that it had when it was confined, if it was (qore#6980)
    final private bool isReadOnly() {
        return creator_bound ? confined_readonly : (readonly ? True : False);
    }

    #! Returns True if the paths of the provider's requests are confined to its root directory ("root" and "lock")
    final private bool isConfined() {
        *string r = getRootDirIntern();
        return r.val() && isRootLocked();
    }

    #! Creates the capability of fsutil_confined, in the trusted initialization of the module (qore#6980)
    /** The method is called by name, so that the module can be loaded by any %Program; code that may not create a
        system-policy call gets none

        @return the capability, or @ref nothing if it cannot be created
    */
    private:internal static *code initFsUtilConfined() {
        try {
            return call_static_method("SandboxManager", "createSystemPolicyCall",
                \FileDataProviderBase::fsUtilConfinedIntern());
        } catch (hash<ExceptionInfo> ex) {
            # no capability: the requests of a restricted caller that need it are refused (fails closed)
        }
    }

    #! The operation of fsutil_confined: an FsUtil path function, confined to the root directory
    /** Only the removal, copy and move of the file actions are run; the paths were checked with checkPath()

        @param real_root the real path of the root directory
        @param readonly True if the provider is read-only
        @param op the name of the FsUtil function: \c remove_path, \c copy_path or \c move_path
        @param args its arguments
    */
    private:internal static auto fsUtilConfinedIntern(string real_root, bool readonly, string op, list<auto> args) {
        return SandboxManager::callWithFilesystemRoot(real_root, readonly ? QSEC_READ : QSEC_ALL, auto sub () {
            return FileDataProviderBase::fsUtilOp(op, args);
        });
    }

    #! Runs an FsUtil path function of a file action
    private:internal static auto fsUtilOp(string op, list<auto> args) {
        switch (op) {
            case "remove_path":
                remove_path(args[0]);
                return;
            case "copy_path":
                return copy_path(args[0], args[1], args[2] ?? False, args[3] ?? False);
            case "move_path":
                return move_path(args[0], args[1], args[2] ?? False);
        }
        throw "FILE-DATA-PROVIDER-ERROR", sprintf("unsupported file operation %y", op);
    }

    #! Returns the snapshot of the real root that @ref fsutil_confined confines an operation to, if it is used for the
    #! calling code (qore#6980)
    /** The capability masks the file-system policy of a sandbox: it is never used for sandboxed code

        @return the snapshot of the real root (@ref confined_real_root), or @ref nothing if the capability is not
        used: the provider was not confined by code that may use the file system and that no sandbox governed, the
        capability does not exist, or the calling code is not restricted from the file system or is sandboxed
    */
    private:internal *string getCapabilityRoot() {
        if (creator_bound && creator_unsandboxed && confined_real_root && fsutil_confined
                && SandboxManager::isCallerRestricted(DOM_FILESYSTEM) && !SandboxManager::isSandboxed()) {
            return confined_real_root;
        }
    }

    #! Runs an FsUtil path function of a request, confined to the root directory (qore#6980)
    /** For a caller restricted from the file system that no sandbox governs, the provider of a creator that may use
        it (and that no sandbox governed) runs it through @ref fsutil_confined, confined to the root directory and with
        the read-only flag that the provider had when it was confined (@ref confined_real_root,
        @ref confined_readonly); otherwise it is run with runConfined(), where FsUtil's \c FILESYSTEM domain refuses a
        restricted caller and the file-system policy of a sandbox applies

        @param op the name of the FsUtil function: \c remove_path, \c copy_path or \c move_path
        @param args its arguments
        @param given the paths of the request as the caller gave them (see runConfined())
    */
    final private auto runFsUtilConfined(string op, list<auto> args, *softlist<string> given) {
        if (*string real_root = getCapabilityRoot()) {
            *code confined_op = fsutil_confined;
            bool ro = confined_readonly;
            return runHidingRoot(auto sub () { return confined_op(real_root, ro, op, args); }, given);
        }
        return runConfined(auto sub () { return FileDataProviderBase::fsUtilOp(op, args); }, given);
    }

    #! Check the given path when "lock" and "root" are set
    /** The path is normalized relative to the root directory, and it must be under the root directory both as given
        and by its real path, with symbolic links resolved (qore#7821): a symbolic link that leads outside of the root
        directory is refused, also for an action on the link itself (deleting or moving it, getting its own status),
        as the file-system policy of a sandbox refuses it.  For a path that does not exist yet, the real path of its
        nearest existing parent directory is used.  A path that cannot be resolved (a dangling symbolic link, a loop
        of links, or a directory that cannot be searched) is refused.

        A request is run in the root directory with runConfined(), which also refuses a path that a concurrent change
        of the file system made leave the root directory after this check.

        The error names the normalized path and the root directory, except for code that the root directory may not be
        shown to (see mayShowRoot()), such as code that the provider is lent to: it names the path as the caller gave
        it, and not the root directory (qore#7927).  Such code can use only relative paths that do not lead out of the
        root directory by their text: an absolute path, or one whose \c ".." parts leave the root directory, is refused
        before it is joined with the root directory, always with the same error, so that such a path tells nothing of
        the root directory's name.

        @param path the path to check; normalized relative to the root directory on output
        @param key proves that the calling code is this module's

        @throw PERMISSION-DENIED see checkRootAccess()
        @throw SANDBOX-ERROR the path is outside of the root directory, or it cannot be resolved
    */
    final private checkPath(reference<string> path, *FileProviderKey key) {
        checkRootAccess(key);
        string given = path;
        bool shown = mayShowRoot();
        if (!shown) {
            if (FileDataProviderBase::leavesRoot(given)) {
                throw "SANDBOX-ERROR", sprintf("%y: attempt to access path outside of the sandbox", given);
            }
            FileDataProviderBase::checkEncoding(given);
        }
        string root = getRootDirIntern();
        path = normalize_dir(path, root);
        if (!FileDataProviderBase::isUnder(path, root)) {
            # the host directories only for a caller that could read them itself (qore#7927)
            if (!shown) {
                throw "SANDBOX-ERROR", sprintf("%y: attempt to access path outside of the sandbox", given);
            }
            throw "SANDBOX-ERROR", sprintf("%y: attempt to access path outside of sandbox %y", path, root);
        }
        string real_root = getRealRoot();
        string checked = path;
        # a file-system policy can refuse to resolve the path: its error names the path under the root directory
        *string err = runHidingRoot(*string sub () { return getRealPathError(checked, real_root, given); }, given);
        if (err) {
            throw "SANDBOX-ERROR", err;
        }
    }

    #! Refuses the root directory itself as the source of a copy or a move for code that it may not be shown to
    /** The target of a copy or a move into a directory has the name of the source

        @param path the path of the source, checked with checkPath()
        @param given the path as the caller gave it

        @throw SANDBOX-ERROR the path is the root directory
    */
    final private checkSource(string path, string given) {
        if (isConfined() && !mayShowRoot() && getRootRelativePath(path) == ".") {
            throw "SANDBOX-ERROR", sprintf("%y: the root directory cannot be copied or moved", given);
        }
    }

    #! Raises an exception if the bytes of a path as given are not valid in its encoding
    /** Called before the path is joined with a root directory that is not shown to the caller: the error has the
        position of the first byte that is not valid, which is that in the caller's path then and says nothing about
        the length of the root directory

        @throw INVALID-ENCODING the bytes of the path are not valid in its encoding
    */
    final private static checkEncoding(string path) {
        # the pattern matches every text; the text is checked before
        if (path !~ /^/) {
            throw "INVALID-ENCODING", "the path is not valid in its encoding";
        }
    }

    #! Returns @ref True if a path as given is absolute, or if its \c ".." parts lead out of the directory it is in
    /** Decided from the text of the path alone, so the answer says nothing about the root directory
    */
    final private static bool leavesRoot(string path) {
        if (absolute_path(path) || FileDataProviderBase::hasNul(path)) {
            return True;
        }
        int depth = 0;
%ifdef Windows
        # both separators separate the parts of a path
        path = replace(path, "/", DirSep);
%endif
        foreach string name in (path.split(DirSep)) {
            if (name == "..") {
                if (!depth) {
                    return True;
                }
                --depth;
            } else if (!name.empty() && name != ".") {
                ++depth;
            }
        }
        return False;
    }

    #! Returns @ref True if a path has a NUL character
    /** The system reads a path only up to it, so such a path does not name what its text says
    */
    final private:internal static bool hasNul(string path) {
        try {
            return path =~ /\x00/;
        } catch (hash<ExceptionInfo> ex) {
            # the bytes of the path are not valid in its encoding: refused by checkEncoding()
            return False;
        }
    }

    #! Removes the given path, as @ref FsUtil::remove_path() "remove_path()" does, confined to the root directory
    /** A directory is checked first: if it holds a symbolic link that leads outside of the root directory, or one
        that cannot be resolved, nothing is removed (the file-system policy of the confinement would refuse to remove
        the link after the rest of the directory was removed).  The removal is then run with runConfined()
        (qore#7821).

        @param path the path to remove, checked with checkPath()
        @param given the path as the caller gave it (see runConfined())

        @throw SANDBOX-ERROR the directory holds a symbolic link that leads outside of the root directory or that
        cannot be resolved
    */
    final private removePathConfined(string path, string given) {
        # the removal of a restricted caller runs through the capability, which confines it to the snapshot of the
        # root: the path must be under it before anything about it is read (qore#6980)
        *string err;
        if (*string snapshot = getCapabilityRoot()) {
            # the path as code restricted from external information may see it: relative to the root (qore#7927)
            err = runHidingRoot(*string sub () {
                return getRealPathError(path, snapshot, getRootRelativePath(path));
            }, given);
        }
        if (!err) {
            string real_root = getRealRoot();
            err = runHidingRoot(*string sub () {
                *hash<auto> h = hlstat(path);
                return h.type == "DIRECTORY" ? getTreeLinkError(path, real_root, getRootRelativePath(path)) : NOTHING;
            }, given);
        }
        if (err) {
            throw "SANDBOX-ERROR", err;
        }
        runFsUtilConfined("remove_path", (path,), given);
    }

    #! Returns the error if the real path of the given path is not under the real path of the root directory
    /** @param path the normalized path to check, under the root directory
        @param real_root the real path of the root directory
        @param given the path as the caller gave it, or relative to the root directory, for the error given to code
        restricted from external information (qore#7927)

        @return the description of the error, or @ref nothing if the path can be used; the error is not raised here, as
        its description is not one of the system (see runHidingRoot())
    */
    private:internal *string getRealPathError(string path, string real_root, string given) {
        *string real = FileDataProviderBase::getRealPath(path);
        # the host directories only for a caller that could read them itself (qore#7927)
        if (!real) {
            return mayShowRoot()
                ? sprintf("%y: attempt to access a path that cannot be resolved in sandbox %y", path,
                    getRootDirIntern())
                : sprintf("%y: attempt to access a path that cannot be resolved in the sandbox", given);
        }
        if (!FileDataProviderBase::isUnder(real, real_root)) {
            return mayShowRoot()
                ? sprintf("%y: attempt to access path outside of sandbox %y through a symbolic link", path,
                    getRootDirIntern())
                : sprintf("%y: attempt to access path outside of the sandbox through a symbolic link", given);
        }
    }

    #! Returns the error of the first symbolic link in the directory and its subdirectories that cannot be used
    /** @param dir_path the normalized path of the directory, under the root directory
        @param real_root the real path of the root directory
        @param rel_path the path of the directory relative to the root directory, for the errors given to code
        restricted from external information (qore#7927)

        @return see getRealPathError()
    */
    private:internal *string getTreeLinkError(string dir_path, string real_root, string rel_path) {
        # directory entries are file-system bytes, which may not be valid text in the path's encoding
        Dir dir("ISO-8859-1");
        dir.chdir(dir_path);
        string parent = binary_to_string(binary(dir_path), "ISO-8859-1");
        string rel_parent = binary_to_string(binary(rel_path), "ISO-8859-1");
        foreach string name in (dir.listNames()) {
            string path = join_paths(parent, name);
            string rel = join_paths(rel_parent, name);
            *hash<auto> h = hlstat(path);
            *string err;
            if (h.type == "SYMBOLIC-LINK") {
                err = getRealPathError(path, real_root, rel);
            } else if (h.type == "DIRECTORY") {
                err = getTreeLinkError(path, real_root, rel);
            }
            if (err) {
                return err;
            }
        }
    }

    #! Returns the normalized path under the root directory relative to the root directory (\c "." for the root)
    private:internal string getRootRelativePath(string path) {
        string root = getRootDirIntern();
        if (path == root || path + DirSep == root) {
            return ".";
        }
        # character lengths and offsets, as in isUnder()
        int len = root.length();
        if (len && root[len - 1] != DirSep) {
            ++len;
        }
        return path.substr(len);
    }

    #! Runs the file-system operation of a request, confined to the root directory when "lock" and "root" are set
    /** The operation is run with
        @ref Qore::SandboxManager::callWithFilesystemRoot() "SandboxManager::callWithFilesystemRoot()" in the real path
        of the root directory (read access only for a read-only provider): every file that it reaches must be under
        the root directory by its real path, also if a path that checkPath() checked is changed concurrently, for
        example by a symbolic link that replaces a component of it (qore#7821)

        @param op the operation
        @param given the paths of the request as the caller gave them, for its errors (see runHidingRoot())

        @return the return value of the operation

        @throw SANDBOX-ERROR the root directory cannot be resolved
        @throw FILESYSTEM-ACCESS-DENIED the operation reached a file outside of the root directory
    */
    final private auto runConfined(code op, *softlist<string> given) {
        if (!isConfined()) {
            # only a root directory that holds the values of environment variables is not shown then
            return root_expanded || root_reference ? runHidingRoot(op, given) : op();
        }
        string real_root = getRealRoot();
        # every path is under the root directory of the file system
        if (real_root == DirSep) {
            return runHidingRoot(op, given);
        }
        return runHidingRoot(auto sub () {
            return SandboxManager::callWithFilesystemRoot(real_root, isReadOnly() ? QSEC_READ : QSEC_ALL, op);
        }, given);
    }

    #! Runs the operation, giving the errors that it raises without a host path (qore#7927)
    /** The errors of the file system name the paths that were used, which are under the root directory or lead out of
        it.  For code that the root directory may not be shown to (see mayShowRoot()), such as code that the provider is
        lent to, a text with a directory separator is not given, whatever it names: a description is made anew from the
        paths of the request as the caller gave them and the system's text of the error number, if the argument of the
        exception is one; the error code, and the strings and binary values in the argument, are replaced by
        <tt>"&lt;path not shown&gt;"</tt> (qore#7954).  That depends on the text alone and never on the root directory:
        a text of the caller's own that an error repeats, such as an option or the name of a directory that it has
        created, does not tell whether it names the root directory or a part of it.  A text without a directory
        separator is given as it is.  The exceptions chained to it are treated in the same way.

        The exception is rethrown with its call stack; if a chained exception is changed, the exception is raised again
        here, as a rethrow keeps the chain as it is: only the error codes, descriptions and arguments are kept then,
        and the call stacks and locations of the exception and of the chained exceptions start here.

        The error of a request with a path that leaves the root directory by its text (see leavesRoot()) always gets a
        new description, and no chained exceptions.

        @param op the operation
        @param given the paths of the request as the caller gave them

        @return the return value of the operation
    */
    private:internal auto runHidingRoot(code op, *softlist<string> given) {
        if (mayShowRoot()) {
            return op();
        }
        try {
            return op();
        } catch (hash<ExceptionInfo> ex) {
            bool cancelled = FileDataProviderBase::isCancelled(ex);
            if (!cancelled && (map True, given, FileDataProviderBase::leavesRoot($1))[0]) {
                throw FileDataProviderBase::hideValue(ex.err), FileDataProviderBase::getErrorText(ex.arg, given),
                    FileDataProviderBase::getErrorNumber(ex.arg);
            }
            hash<auto> e = FileDataProviderBase::hideError(ex, given);
            # the chained exceptions; the loop also raises a pending cancellation
            list<hash<auto>> chain = ();
            bool chain_changed;
            *hash<auto> next = ex.next;
            while (next) {
                hash<auto> e0 = FileDataProviderBase::hideError(next);
                if (!chain_changed && (e0.err !== next.err || e0.desc !== next.desc || e0.arg !== next.arg)) {
                    chain_changed = True;
                }
                push chain, e0;
                next = next.next;
            }
            if (chain_changed) {
                # its destructor raises the chained exceptions after this one (qore#7954)
                FileDataProviderChainedExceptions chained(chain);
                throw e.err, e.desc, e.arg;
            }
            # an exception that names no path is the operation's own: it is rethrown unchanged, so that it keeps its
            # origin (an exception that restricted code raised keeps its text, qore#9181)
            if (e.err === ex.err && e.desc === ex.desc && e.arg === ex.arg) {
                rethrow;
            }
            rethrow e.err, e.desc, e.arg;
        }
    }

    #! Returns the error code, the description and the argument of an exception without a host path
    /** See runHidingRoot().  The argument of a cancellation is given as it is: it holds the cancellation request, which
        the code that made the request recognizes the exception by (see throwWithoutRoot())
    */
    private:internal static hash<auto> hideError(hash<auto> ex, *softlist<string> given) {
        bool cancelled = ex.err === "THREAD-CANCELLED" || ex.err === "PROGRAM-INTERRUPTED";
        auto desc = ex.desc;
        if (desc.typeCode() != NT_STRING) {
            desc = FileDataProviderBase::hideValue(desc);
        } else if (FileDataProviderBase::hasSeparator(desc)) {
            desc = cancelled ? RequestCancelled : FileDataProviderBase::getErrorText(ex.arg, given);
        }
        return {
            "err": FileDataProviderBase::hideValue(ex.err),
            "desc": desc,
            "arg": cancelled ? ex.arg : FileDataProviderBase::hideValue(ex.arg),
        };
    }

    #! Returns the error number in the argument of an exception, if it is one
    private:internal static *int getErrorNumber(auto arg) {
        return arg.typeCode() == NT_INT && arg > 0 ? arg : NOTHING;
    }

    #! Returns the description of an error made from the paths given and the system's text of the error number
    private:internal static string getErrorText(auto arg, *softlist<string> given) {
        *int errnum = FileDataProviderBase::getErrorNumber(arg);
        return (given ? (map sprintf("%y", $1), given).join(", ") + ": " : "") + "the request failed"
            + (errnum ? ": " + strerror(errnum) : "");
    }

    #! Returns @ref True if the text can name a path: it has a directory separator
    /** Decided by the bytes of the text, so that a text whose bytes are not in its encoding is found as well, and by
        its characters in an encoding that gives a directory separator other bytes
    */
    private:internal static bool hasSeparator(string text) {
        if (FileDataProviderBase::hasSeparatorByte(binary(text))) {
            return True;
        }
        if (text.encoding() == "UTF-8") {
            return False;
        }
        try {
            return FileDataProviderBase::hasSeparatorByte(binary(convert_encoding(text, "UTF-8")));
        } catch (hash<ExceptionInfo> ex) {
            # what the text says is not known
            return True;
        }
    }

    #! Returns @ref True if the bytes hold that of a directory separator
    private:internal static bool hasSeparatorByte(binary b) {
        string bytes = binary_to_string(b, "ISO-8859-1");
%ifdef Windows
        if (bytes.find("\\") != -1) {
            return True;
        }
%endif
        return bytes.find("/") != -1;
    }

    #! Returns the value with the strings and binary values that can name a path replaced, also in hashes and lists
    /** Other values (objects, for example) are returned as they are.  A value that cannot be changed (a typed hash that
        cannot take the text, for example) is replaced as a whole: no error is raised here
    */
    private:internal static auto hideValue(auto v) {
        try {
            switch (v.typeCode()) {
                case NT_STRING:
                    return FileDataProviderBase::hasSeparator(v) ? HiddenPath : v;
                case NT_BINARY:
                    return FileDataProviderBase::hasSeparatorByte(v) ? binary(HiddenPath) : v;
                case NT_HASH: {
                    # the type of a typed hash is kept: only its string and binary values change
                    foreach string k in (keys v) {
                        # a key cannot be replaced without the risk that two get the same name
                        if (FileDataProviderBase::hasSeparator(k)) {
                            return HiddenPath;
                        }
                        auto val = v{k};
                        switch (val.typeCode()) {
                            case NT_STRING:
                            case NT_BINARY:
                            case NT_HASH:
                            case NT_LIST:
                                v{k} = FileDataProviderBase::hideValue(val);
                                break;
                        }
                    }
                    return v;
                }
                case NT_LIST: {
                    for (int i = 0, int e = v.size(); i < e; ++i) {
                        auto val = v[i];
                        switch (val.typeCode()) {
                            case NT_STRING:
                            case NT_BINARY:
                            case NT_HASH:
                            case NT_LIST:
                                v[i] = FileDataProviderBase::hideValue(val);
                                break;
                        }
                    }
                    return v;
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            # the error is always raised: a value that cannot be changed is not given
            return HiddenPath;
        }
        return v;
    }

    #! Returns @ref True if the paths of the responses and errors are given relative to the root directory
    /** That is for code restricted from external information (see
        @ref Qore::SandboxManager::callerMayReadExternalInfo() "SandboxManager::callerMayReadExternalInfo()"), such as
        code that the provider is lent to, when the provider is locked to its root directory (qore#7954), and for code
        that may not get the values of environment variables when the root directory holds them (see setRootExpanded()),
        such as with a \c root option that has a reference to one
    */
    final private bool hidesRoot() {
        # the root and lock of a confined provider: the snapshot (qore#6980, qore#8007)
        return (root_expanded || root_reference || isConfined()) && !mayShowRoot();
    }

    #! Returns the path for the response of a request (qore#7954)
    /** For code restricted from external information, when the provider is locked to its root directory (see
        hidesRoot()), a path under the root directory is given relative to it (\c "." for the root directory itself),
        and any other path exactly as the caller gave it: one that leaves the root directory by its text (see
        leavesRoot()), also if it is under the root directory, as the normalized path would name a parent of the root
        directory or confirm a guess; for other code, the path as it is

        @param path the path that was used, such as a path that checkPath() checked
        @param given the path as the caller gave it
    */
    final private string getResponsePath(string path, string given) {
        if (!hidesRoot()) {
            return path;
        }
        if (FileDataProviderBase::leavesRoot(given)) {
            return given;
        }
        if (FileDataProviderBase::isUnder(path, getRootDirIntern())) {
            return getRootRelativePath(path);
        }
        # an operation can return the path by its real path
        *string real_root = isConfined() ? resolveRoot() : NOTHING;
        return real_root && absolute_path(path) && FileDataProviderBase::isUnder(path, real_root)
            ? FileDataProviderBase::getRealRootRelativePath(path, real_root)
            : given;
    }

    #! Returns the path of the target of a copy or a move for the response of a request
    /** As getResponsePath(); the target is in the directory given if there is one, under the name of the source

        @param result the path of the target that the operation returned
        @param target the path of the target that was used
        @param given_target the path of the target as the caller gave it
        @param source the path of the source that was used: the last component of the path that the caller gave can be
        \c "..", which is not the name of the source
    */
    final private string getResponseTarget(string result, string target, string given_target, string source) {
        return getResponsePath(result, result == target ? given_target
            : join_paths(given_target, basename(source)));
    }

    #! Returns the target of a symbolic link in a directory under the root directory for a listing (qore#7954)
    /** For code restricted from external information, when the provider is locked to its root directory (see
        hidesRoot()), the target is resolved on disk as the system resolves it (a \c ".." after a symbolic link leads
        to the parent of its target): a relative target is followed component by component from the real path of the
        link's directory and given as it is if it does not lead above the root directory on the way; an absolute
        target is given relative to the link's directory, as a relative target names it, if the real path of the
        link (the link followed by the system) is under the root directory; any other target, or one that cannot be
        resolved, has no value (one that leads above the root directory names host directories, and the provider
        refuses to reach one outside of it).  When the provider is not locked, a target is given if it is a relative
        path that does not leave the directory of the link by its text, whatever the root directory is; for other code,
        the target as it is

        @param dir_path the normalized path of the directory that holds the link, under the root directory
        @param name the name of the link in the directory
        @param link the target of the link
    */
    final private *string getResponseLinkTarget(string dir_path, string name, *string link) {
        if (!exists link || !hidesRoot()) {
            return link;
        }
        if (!isConfined()) {
            return FileDataProviderBase::leavesRoot(link) ? NOTHING : link;
        }
        try {
            # the root of a confined provider: the snapshot (qore#6980, qore#8007)
            *string real_root = resolveRoot();
            *string real_dir = FileDataProviderBase::getRealPath(dir_path);
            if (!real_root || !real_dir || !FileDataProviderBase::isUnder(real_dir, real_root)) {
                return;
            }
            if (!absolute_path(link)) {
                # a relative target names no host directory unless it leads above the root directory
                string current = real_dir;
                foreach string comp in (link.split(DirSep)) {
                    if (comp == "..") {
                        if (current == real_root) {
                            return;
                        }
                        current = dirname(current);
                    } else if (comp.val() && comp != ".") {
                        *string real = FileDataProviderBase::getRealPath(current == DirSep ? DirSep + comp
                            : current + DirSep + comp);
                        if (!real || !FileDataProviderBase::isUnder(real, real_root)) {
                            return;
                        }
                        current = real;
                    }
                }
                return link;
            }
            # the link followed by the system (the confined listing has left out the links that lead outside of
            # the root directory)
            string current = realpath(real_dir == DirSep ? DirSep + name : real_dir + DirSep + name);
            if (!FileDataProviderBase::isUnder(current, real_root)) {
                return;
            }
            # the target relative to the link's directory, from their real paths
            list<string> dir_names = FileDataProviderBase::getPathNames(getRealRootRelativePath(real_dir,
                real_root));
            list<string> target_names = FileDataProviderBase::getPathNames(getRealRootRelativePath(current,
                real_root));
            int i = 0;
            while (i < dir_names.size() && i < target_names.size() && dir_names[i] == target_names[i]) {
                ++i;
            }
            list<string> rel = (map "..", xrange(dir_names.size() - i)) + target_names[i..];
            return rel ? rel.join(DirSep) : ".";
        } catch (hash<ExceptionInfo> ex) {
            # a target that cannot be resolved is not given
            return;
        }
    }

    #! Returns the path under the real path of the root directory relative to it (\c "." for the root)
    private:internal static string getRealRootRelativePath(string real, string real_root) {
        if (real == real_root) {
            return ".";
        }
        return real.substr(real_root.length() + (real_root[real_root.length() - 1] == DirSep ? 0 : 1));
    }

    #! Returns the names of the components of a relative path (none for \c ".")
    private:internal static list<string> getPathNames(string rel) {
        return map $1, rel.split(DirSep), $1.val() && $1 != ".";
    }

    #! Returns the real path of the root directory, or @ref nothing if it cannot be resolved
    /** An error raised while it is resolved (by a file-system policy, for example) can name the root directory or a
        parent of it: code that the root directory is not shown to gets it with a description that names no directory
    */
    private:internal *string resolveRoot() {
        *string dir = getRootDirIntern();
        if (!dir.val()) {
            return;
        }
        try {
            return FileDataProviderBase::getRealPath(dir);
        } catch (hash<ExceptionInfo> ex) {
            if (mayShowRoot()) {
                rethrow;
            }
            FileDataProviderBase::throwWithoutRoot(ex);
        }
    }

    #! Raises the error of the root directory again with a description that names no directory
    /** A cancellation, or an interruption of the program, gets a description of its own, and its argument is given:
        that of a cancellation holds the cancellation request (for @ref Qore::cancel_thread() "cancel_thread()", with
        the reason given there), and the code that made the request recognizes the exception by it (see
        @ref Qore::Thread::CancellationScope::isOwn() "CancellationScope::isOwn()"); an interruption has none.
        Nothing else of the exception is given, neither its description nor the exceptions chained to it.
    */
    private:internal static throwWithoutRoot(hash<ExceptionInfo> ex) {
        if (FileDataProviderBase::isCancelled(ex)) {
            throw ex.err, RootCancelled, ex.arg;
        }
        throw ex.err, RootNotResolved;
    }

    #! Returns @ref True if the exception ends the thread's work: a cancellation or an interruption of its program
    private:internal static bool isCancelled(hash<ExceptionInfo> ex) {
        return ex.err === "THREAD-CANCELLED" || ex.err === "PROGRAM-INTERRUPTED";
    }

    #! Returns the real path of the root directory
    /** The error names the root directory, except for code restricted from external information (qore#7927)

        @throw SANDBOX-ERROR the root directory cannot be resolved
    */
    private:internal string getRealRoot() {
        string root = getRootDirIntern();
        *string real_root = resolveRoot();
        if (!real_root) {
            # the host directories only for a caller that could read them itself (qore#7927)
            if (!mayShowRoot()) {
                throw "SANDBOX-ERROR", "the sandbox directory cannot be resolved";
            }
            throw "SANDBOX-ERROR", sprintf("the sandbox directory %y cannot be resolved", root);
        }
        return real_root;
    }

    #! Returns the real path of a normalized absolute path, or @ref nothing if it cannot be resolved
    /** For a path that does not exist, the real path of its nearest existing parent directory followed by the rest
        of the path; a component that exists but cannot be resolved (a dangling symbolic link, for example) makes the
        path unresolvable
    */
    private:internal static *string getRealPath(string path) {
        string rest;
        while (True) {
            # a symbolic link exists as a link, whether its target exists or not
            if (hlstat(path)) {
                string real;
                try {
                    real = realpath(path);
                } catch (hash<ExceptionInfo> ex) {
                    return;
                }
                if (!rest.val()) {
                    return real;
                }
                return real == DirSep ? DirSep + rest : real + DirSep + rest;
            }
            int err = errno();
            # a component that cannot be searched, or that is not a directory, makes the path unresolvable
            if (err != ENOENT) {
                return;
            }
            string parent = dirname(path);
            if (parent == path || !parent.val() || parent == ".") {
                return;
            }
            string name = basename(path);
            rest = rest.val() ? name + DirSep + rest : name;
            path = parent;
        }
    }

    #! Returns @ref True if the normalized path is the given directory or a path under it
    /** Only a directory separator after the directory's name makes a path one under it (<tt>"/a/b?c"</tt> is not
        under <tt>"/a/b"</tt>)
    */
    private:internal static bool isUnder(string path, string dir) {
        if (path == dir) {
            return True;
        }
        # character lengths and offsets: the strings are compared as text
        if (dir.val() && dir[dir.length() - 1] != DirSep) {
            dir += DirSep;
        }
        return path.length() > dir.length() && path.substr(0, dir.length()) == dir;
    }

    #! Checks if the readonly flag is set
    final private checkReadOnly(string op) {
        if (isReadOnly()) {
            throw "READONLY-ERROR", sprintf("the read-only flag is set; cannot perform %y operation", op);
        }
    }
}

#! Raises the exceptions of a chain from its destructor, each after the one before it (qore#7954)
/** Used to raise the chained exceptions of an exception that is raised again with their texts rewritten: the
    exceptions that a destructor raises while an exception is raised follow it
*/
class FileDataProviderChainedExceptions {
    private:internal {
        #! the exceptions to raise: \c err, \c desc and \c arg
        list<hash<auto>> chain;
    }

    #! Creates the object with the exceptions to raise
    constructor(list<hash<auto>> chain) {
        self.chain = chain;
    }

    #! Raises the first exception, and the others when the object that holds them is destroyed after it
    destructor() {
        if (!chain) {
            return;
        }
        hash<auto> e = shift chain;
        FileDataProviderChainedExceptions rest(chain);
        throw e.err, e.desc, e.arg;
    }
}
}
