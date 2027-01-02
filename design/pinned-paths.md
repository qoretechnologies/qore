# Pinned Paths

A sandbox filesystem policy decides on canonical paths.  A check by name followed by an operation by the same name
leaves a window in which the file, or a directory of the path, can be replaced by a symbolic link, so that the
operation acts on a file the policy does not allow.  The library closes the window by pinning: the directory that holds
the file is opened along the canonical path, component by component with `O_NOFOLLOW` (`open_dir_nofollow()`), the
policy is checked for the canonical path of the file in it, and the operation acts relative to the directory
descriptor on a single name, without following a link.

## Layers (lib/QoreSandboxManager.cpp)

- `q_pin_path_intern()`: the mechanics: canonicalization, the descriptor alias case (macOS `/dev/fd/N`), the pinned
  directory, the policy check of the canonical path with one manager or none.  With `os_errno`, an error of the
  operating system met while resolving the path is returned in `errno` instead of an exception (`SANDBOX-PATH-ERROR`).
- `q_sandbox_pin_path()`: the core file operations (File, Dir, the name-based functions), with the policy of the
  calling code (qore#7518).
- `q_sandbox_pin_path_managers()`: pins with the first of several managers and checks the canonical path with the
  others; DBI uses it with the managers of the code that chose a connection.
- `q_pinned_name_check()`: a name relative to a pinned directory is a single component.

## The module API (qore#8548)

`qore_pin_path()` and the `qore_pinned_path_*()` functions in `include/qore/QoreSandboxManager.h`, documented for
module authors in `doxygen/lang/228_interruptible_io_module_guide.dox.tmpl` (`interruptible_io_pinned_paths`).

- The path is checked with `QoreSandboxManagerHelper(Policy)` by name, then pinned (entry pin: the directory of the
  file and its name), and always pinned on POSIX, also without a policy, so that the module behaves the same way with
  and without a sandbox.  `QORE_PIN_RESOLVE_LEAF_LINK` follows a link at the path once, at the pin, as core File does
  for an open that follows links: the directory of the file at the end of the chain (which need not exist) is pinned
  and checked.
- `QORE_PIN_TREE` checks the path pinned with `QSEC_PIN_TREE`, as core does for a rename and a new link.  The first
  check by name leaves the flag out, as it follows a link at the path, which has nothing below it itself.
- `QORE_PIN_ENTRY` leaves out the first check by name, so that a link to a place that is not allowed can be replaced
  or removed: the decision is the check of the canonical path of the entry in the directory pinned, which fails closed
  like the other one.  `qore_pinned_path_open()`, and `qore_pinned_path_access()` for more than `F_OK`, refuse the
  entry of such a pin, also by its name, so that it is used only to make, replace, rename or remove an entry.  It
  cannot be combined with `QORE_PIN_RESOLVE_LEAF_LINK` (`EINVAL`). An error of the system tells what is at a path, so
  it is returned only if the policy allows the place where it was met: `canonicalize()` gives that place
  (`QoreCanonFailure::place`) for an error while the directory is resolved, and the canonical path is asked for if the
  directory cannot be opened.  The error is the one that the walk along the path met itself.  If it is not one of the
  path (no descriptor is left), or the walk meets none while the system gave one (a link was changed), the place is
  unknown and the access is denied, with one text for all such cases.  A path that goes through a place that is not
  allowed and back with `..` is judged by where it ends if it can be resolved, as in every check.
  On Windows, where the check by name is the only one, it is made with the flag, too.
- The access pinned must not be 0 (`EINVAL`).
- A path that reaches a descriptor whose file has no path (a procfs descriptor link of a pipe or socket, as
  `/dev/stdout` can; a descriptor alias such as macOS `/dev/fd/N`) cannot be pinned.  Without a policy,
  `q_pin_path_intern()` reports it (`descriptor`, return -3) instead of the policy's denial, and the handle is made
  `by_name`: no directory is held (`qore_pinned_path_dirfd()` returns -1), and the operations use the path as given,
  following links (an open keeps an `O_NOFOLLOW` of the caller), as on Windows.  Without
  `QORE_PIN_RESOLVE_LEAF_LINK`, a link at the path is never followed, whatever it reaches (also a descriptor without
  a path, such as `/dev/stdout` of a process whose output is a pipe), so the rule for links does not depend on the
  file at the end of one; a module that replaces an open by name passes the flag.  With a policy the path is
  denied.
- On macOS, the policy judges an entry of the pinned directory by its stored name (`q_policy_entry_name()`).  If that
  name cannot be found out (several links of the file in the directory and a name that matches none of them, or
  several links and a directory that cannot be read), the access is refused; without a policy, the name given is used.
- The handle (`struct QorePinnedPath`) holds the pinned directory, the canonical directory, the access pinned, a
  reference to the policy manager and the generation of the work that pinned it (`runtime_get_thread_generation()`:
  unique in the process for a thread and for each work item of other code that a pooled thread runs, as Qore thread
  IDs are reused and an OS thread runs the work of several callers).  It is immutable after the pin.
- The file of the path (name `nullptr`) needs an access that the path was pinned for: read for `O_RDONLY`/`O_RDWR`,
  write for a write, `O_TRUNC` or `O_APPEND`, create for `O_CREAT`, delete for an unlink or a rename away from it or
  over it when it exists.  Another file of the directory is checked with the policy itself for each operation
  (`QoreSandboxComposition::checkCanonicalFilesystemAccess()` on the canonical directory and the name), in the work
  that pinned the path, as the messages and some decisions of the policy depend on the code that the thread runs; in
  other work (another thread, a pooled thread running a task of other code, or a thread with generation 0, which
  Qore does not know) such a check is denied.  A path used by its name (Windows) checks another file by its name (the
  directory part of the path as given, split at the separators of the platform or after the drive of a
  drive-relative path such as `C:x.csv`, and the name), which the policy resolves as the operation does.  The DBI
  form keeps its own rules: a suffix of the name of the file is covered by the check of the file, and its open for
  reading needs no read access.
- The flags of an open are an allow-list (`O_PATH`, `O_DIRECTORY`, `O_TMPFILE` and unknown flags fail with
  `EINVAL`); `O_NOFOLLOW` (not for a path used by its name, which keeps the caller's), `O_CLOEXEC` and `O_NOCTTY`
  are added.  A link met by an
  operation (`ELOOP`, `EMLINK` on FreeBSD) is a denial: "the path changed while it was checked" for the file of the
  path if it was not a link at the pin.  A FIFO or a device is not refused; the access check does not open the file.
- A rename moves everything below a directory to other paths, and the rules of a policy are compared with paths.  The
  checks of a rename therefore carry the internal flag `QSEC_PIN_TREE`: a path above a denied one is refused like an
  access that is not allowed (`QoreFilesystemRules::checkRules()`), for the source and the target, by each policy in
  force.  `symlink()` checks the path of the link in the same way.  The first check of `rename()` resolves a link at
  the end of a path, so it leaves the flag out for a link; the check of the pinned entry has it.  For the file of the
  path of a pin of the module API (name `nullptr`), the answer is taken at the pin (`move_denied`).
- A rename to a name that no file had at the check uses the call that does not replace a file
  (`q_renameat_no_replace()` from `lib/ql_file.qpp`); if a file got the name since, its deletion is checked before it
  is replaced; without such a call the rename replaces it.
- Denials are raised in the `ExceptionSink` of the operation (`FILESYSTEM-ACCESS-DENIED`), or set `EACCES`/`ELOOP`
  without one; errors of the operating system set `errno`.
- The debug test hook `q_dbg_fs_swap_point()` runs at the end of `qore_pin_path()` (after the link resolution) and in
  `qore_pinned_path_rename()` between the check of the new name and the rename, and
  the debug functions `dbg_pin_path()`, `dbg_pinned_path_op()` and `dbg_pinned_path_free()` call the API from Qore
  (`examples/test/qore/security/sandbox-pinned-path-api.qtest`).

## Not protected

A pinned directory that is moved after the check (the operations act in the directory moved), hard links of a file
written in place, and Windows, where the path is checked but not pinned.
