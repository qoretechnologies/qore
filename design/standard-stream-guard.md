# The standard-stream guard of File

The process-wide standard I/O objects (`stdin`, `stdout`, `stderr`) are shared by every Program of the process.  Code
that the rule of the process-wide settings restricts cannot change their state (qore#7670): restricted code, code that
acts for restricted code (a system-policy capability that it calls), and code that a sandbox with an isolation domain
governs.  The decision is `qore_check_system_object_change()` (`lib/QoreSandboxManager.cpp`, built on
`qore_process_wide_registration_decision()`); code that no sandbox governs and code that a trusted (allow-all) manager
governs are allowed.  The refusal is `SHARED-OBJECT-ERROR`.

The guard follows the descriptor, not only the object (qore#8338, qore#8347).  A File *refers to* a standard stream
when it is a standard I/O object, when its own descriptor is numbered 0, 1 or 2 (*has a standard descriptor*), or when
its descriptor shares the open file description of a standard stream.

## What is checked where

|!Methods|!Check (include/qore/intern/QC_File.h)|!Refused for restricted code when the File
|ReadOnlyFile::setPos(), File::lock(), lockBlocking(), chown(), chmod(), linkUnnamed(), setTerminalAttributes(); the target of File::redirect()|`check_standard_stream_change()` (redirect: see below)|refers to a standard stream
|ReadOnlyFile::open(), File::open(), open2(), openUnnamed(), ReadOnlyFile::close(), the object of File::redirect(), ReadOnlyFile::startPollRead(), the FilePollOperation constructor|`check_standard_descriptor_change()` (redirect: see below)|is a standard I/O object or has a standard descriptor
|setCharset(), setEncoding(), setEncodingErrors(), setEventQueue()|`check_system_object_change()`|is a standard I/O object

For File::redirect(), the standard I/O objects are checked by the method (`check_system_object_change()` for the
object and the target), and the descriptor checks (an object with a standard descriptor, a target that refers to a
standard stream) are made by `qore_file_redirect_guarded()` in `qore_qf_private::redirect()` with both Files locked:
the answer then holds for the `dup2()`, and the two locks are taken only in address order (qore#6567), which a check
that locked each File before the redirect would bypass.  A redirect of a File onto itself changes nothing, but it is
refused like a redirect onto any target that refers to a standard stream, so that the answer does not depend on the
target.

The first group acts on what the descriptor refers to (the shared offset, the process's record locks on the file, the
file's owner, the terminal).  The second closes or replaces the object's own descriptor: for a descriptor numbered 0-2
that is the process's standard stream, while a File that only shares a standard stream's description closes or
replaces a descriptor of its own.  The third changes only the object.

`QoreFile::detachFd()` (public C++ API) does not hand over a descriptor that refers to a standard stream when the code
calling the module is restricted: it returns -1 and leaves the File unchanged, as the owner of a detached descriptor
acts on it outside these checks.  The standard I/O objects keep their contract (the descriptor is returned and kept).
No module calls `detachFd()`; the in-tree caller is the `cppapiuser` test module
(`examples/test/module-cpp-api/file-detach/`).

## Descriptor numbers 0-2

A descriptor numbered 0, 1 or 2 is a process standard stream whatever object holds it: the standard I/O objects, C
stdio and the programs that the process starts use the numbers.  A process with a standard descriptor closed gives
that number to the next descriptor it creates.  The startup of the process (`qore_ensure_standard_fds()` in
`include/qore/intern/qore_stdio.h`, called by the `qore` and `qcc` commands and `qore_init()`) opens the null device
on missing standard descriptors, but native code (a module, an embedding application) can close one later.  Three
measures cover that case:

- *At activation*: when a sandbox manager is given to a Program (`Program::setSandboxManager()` in `QC_Program.qpp`,
  `QoreProgram::setSandboxManager()` in the C++ API), `qore_refill_standard_descriptors()` (`lib/QoreFile.cpp`)
  reopens each closed standard descriptor on the null device before the manager is set, in
  `qore_program_private::setOwnSandboxManager()` under the Program's sandbox lock once the check of the caller's
  permission to replace a manager has passed, so that a refused call changes nothing in the process (the C++ API makes
  no such check).  The descriptors are checked in ascending order, so each open takes the number checked, also when
  several are closed; the reopened descriptors are not close-on-exec, as at startup.  Other threads may change the descriptor table meanwhile, so a standard
  descriptor number is never given to `dup2()` (unlike `qore_ensure_standard_fds()` at single-threaded startup): a
  descriptor that another thread created on the number between the check and the open is kept and the extra one is
  closed, and if the open takes another standard number the descriptors are checked again.  POSIX only.  If one
  cannot be checked, reopened or made inheritable (`SANDBOX-STANDARD-DESCRIPTOR-ERROR`), the activation fails closed
  without a C++ exception: `Program::setSandboxManager()` and `QoreProgram::setSandboxManager(sm, xsink)` raise the
  error and set no manager; `QoreProgram::setSandboxManager(sm)`, which reports no errors and which callers use to
  give a Program a sandbox that is already active (binary modules such as the Python module), sets the manager
  together with the manager that denies every policy access (`qore_program_private::addDenyAllSandbox()`; refusing
  the manager there would leave the code unsandboxed), so that the code cannot create the descriptors that a policy
  governs.  The faults and concurrent changes are tested deterministically with a debug plan
  (`QoreDbgStandardRefillPlan`, `dbg_standard_refill_run()`).  This is the measure that covers every way of creating a
  descriptor (sockets, `accept()`, pipes, files, the descriptors of binary modules), which the measures below cannot:
  they act only where the guard sees the descriptor.  It is made at activation rather than where a closed descriptor
  is detected because detection needs a hook in every descriptor-creating path, and the first descriptor created
  through a path without one (a socket, for example) already takes the number.  A sandbox that restricts code is
  given to it with these APIs: a Program that sandboxed code creates or parses code in, and a module's Program
  (`inherit_module_sandbox_manager()`, which calls `setOwnSandboxManager()` directly), inherit the sandbox of code
  that was activated before, and do not reopen the descriptors again.  The cost is three `fcntl(F_GETFD)` calls per
  activation.  The host descriptor table rule completes it: native host code that closes a standard descriptor after
  the activation opens the gap again for every descriptor-creating path but the File paths below, so a host that no
  longer needs a standard descriptor makes it refer to the null device (`dup2()`) instead of closing it (documented
  in the sandboxing chapter, `sandbox_standard_descriptors`).
- *At open*: a descriptor that restricted code creates through a File never takes a standard number.
  `qore_qf_private::openFd()` (every policy-checked open: File::open(), open2(), the reopening methods, the file
  streams, `q_open_policy_checked()`), `qore_qf_private::openUnnamed()` (File::openUnnamed()) and `File::getPipe()`
  call `qore_qf_private::moveFromStandardDescriptor()`, which duplicates a descriptor numbered 0-2 above 2
  (close-on-exec) and closes the original when the caller is restricted.  The duplicate shares the open file
  description, so an unnamed file stays unnamed and File::linkUnnamed() links it through the moved descriptor.
  Without it the File would be the process's standard stream for every Program from the moment it is opened (the
  standard I/O objects read and write that number), which no check of later method calls could undo.  Code that the
  rule allows keeps the lowest free descriptor, as before.
- *At call*: a File with a standard descriptor that other code created and lent to restricted code is refused as
  described above.

The decision is made only for a descriptor numbered 0-2, so other opens cost one comparison.

## Shared open file descriptions

`File::redirect()` is the only way that Qore code makes two File objects share an open file description (no other
core API takes or duplicates a descriptor).  The Files then share a reference-counted record
(`QoreFileDescriptionShare`, `include/qore/intern/qore_qf_private.h`), created lazily by the first redirect onto a
File.  After a successful `dup2()`, the object takes a reference to the target's record; if either side refers to a
standard stream by itself (a standard I/O object or a standard descriptor), the record is marked.  Because the record
is shared, the mark reaches every File of the description, also one that joined it before a standard stream did.

The record pointer of a File is read and changed under the File's lock; `redirect()` holds both files' locks (in
address order).  The mark is atomic, as the Files of a description are locked independently.  The mark of a
description can only be set by a redirect with a standard stream on one side, which restricted code cannot make, so
restricted code cannot race its own check.

### The mark is never cleared

A File leaves its record, and with it the mark, only when its own descriptor is closed or replaced (close(), open(),
open2(), a redirect onto another description) or when the File is destroyed; the record is freed with its last File.
While a File keeps the record it stays refused, also after the standard stream was redirected elsewhere and the
description may no longer be a standard stream's (ex: a capture File that a host redirected stdout onto and back).
This fails closed on purpose: whether a description still refers to a standard stream cannot be decided reliably from
the File objects, as descriptors that they do not track (made by a module, inherited by a child, duplicated by C code)
can keep it one.  Comparing files with `fstat()` identifies the file, not the description, and `kcmp()` is Linux-only
and can be disabled.

## Not covered

- Opening a standard stream's file by path (`/dev/stdin`, `/dev/fd/N`, `/proc/self/fd/N`, `/dev/tty`) is a new open
  of a path, governed by the filesystem policy.
- Descriptors that other classes create (sockets, the pipes of process modules) are not moved from standard numbers;
  they are covered only by the reopening at activation, so a standard descriptor that native code closes after the
  activation can be given to one of them.
- A descriptor that the host itself put on a closed standard number before the activation is open, so the reopening
  leaves it; it is the host's (a File that holds it is refused to restricted code as described above).
- `check_terminal_io()` stays keyed on the object.
