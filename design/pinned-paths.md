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
- The handle (`struct QorePinnedPath`) holds the pinned directory, the canonical directory, the access pinned, a
  reference to the policy manager and the thread that pinned it.  It is immutable after the pin.
- The file of the path (name `nullptr`) needs an access that the path was pinned for: read for `O_RDONLY`/`O_RDWR`,
  write for a write, `O_TRUNC` or `O_APPEND`, create for `O_CREAT`, delete for an unlink or a rename away from it or
  over it when it exists.  Another file of the directory is checked with the policy itself for each operation
  (`QoreSandboxComposition::checkCanonicalFilesystemAccess()` on the canonical directory and the name), on the thread
  that pinned the path, as the messages and some decisions of the policy depend on the code of the thread; on another
  thread such a check is denied.  The DBI form keeps its own rules: a suffix of the name of the file is covered by the
  check of the file, and its open for reading needs no read access.
- The flags of an open are an allow-list (`O_PATH`, `O_DIRECTORY`, `O_TMPFILE` and unknown flags fail with
  `EINVAL`); `O_NOFOLLOW`, `O_CLOEXEC` and `O_NOCTTY` are added.  A link met by an operation (`ELOOP`) is a denial:
  "the path changed while it was checked" for the file of the path if it was not a link at the pin.
- Denials are raised in the `ExceptionSink` of the operation (`FILESYSTEM-ACCESS-DENIED`), or set `EACCES`/`ELOOP`
  without one; errors of the operating system set `errno`.
- The debug test hook `q_dbg_fs_swap_point()` runs at the end of `qore_pin_path()` (after the link resolution), and
  the debug functions `dbg_pin_path()`, `dbg_pinned_path_op()` and `dbg_pinned_path_free()` call the API from Qore
  (`examples/test/qore/security/sandbox-pinned-path-api.qtest`).

## Not protected

A pinned directory that is moved after the check (the operations act in the directory moved), hard links of a file
written in place, and Windows, where the path is checked but not pinned.
