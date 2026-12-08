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
  `QoreProgram::setSandboxManager()` in the C++ API), `qore_refill_standard_descriptors()` (`lib/QoreFile.cpp`) reopens
  each closed standard descriptor on the null device before the manager is set, in
  `qore_program_private::setOwnSandboxManager()` under the Program's sandbox lock once the check of the caller's
  permission to replace a manager has passed, so that a refused call changes nothing in the process (the C++ API makes
  no such check).  The descriptors are checked in ascending order, so each open takes the number checked, also when
  several are closed; the reopened descriptors are not close-on-exec, as at startup.  Other threads may change the
  descriptor table meanwhile, so a standard descriptor number is never given to `dup2()` (unlike
  `qore_ensure_standard_fds()` at single-threaded startup): a descriptor that another thread created on the number
  between the check and the open is kept and the extra one is closed, and if the open takes another standard number the
  descriptors are checked again.  POSIX only.  If one cannot be checked, reopened or made inheritable
  (`SANDBOX-STANDARD-DESCRIPTOR-ERROR`), the activation fails closed without a C++ exception:
  `Program::setSandboxManager()` and `QoreProgram::setSandboxManager(sm, xsink)` raise the error and set no manager;
  `QoreProgram::setSandboxManager(sm)`, which reports no errors and which callers use to give a Program a sandbox that
  is already active (binary modules such as the Python module), sets the manager together with the manager that denies
  every policy access (`qore_program_private::addDenyAllSandbox()`; refusing the manager there would leave the code
  unsandboxed), so that the code cannot create the descriptors that a policy governs.  The faults and concurrent changes
  are tested deterministically with a debug plan (`QoreDbgStandardRefillPlan`, `dbg_standard_refill_run()`).  This is
  the measure that covers the descriptors that the library does not create itself (those of binary modules and of the
  libraries they use), which the measures below cannot: they act only where the library creates the descriptor.  It does
  not cover a descriptor that another thread of the process holds on a closed standard number at the moment of the
  reopening (a library's background thread reading a configuration file, for example): the descriptor is open, so it is
  left to the thread, and when the thread closes it the number is free with the sandbox active (qore#8533).  The
  reopening cannot tell such a descriptor from one that stays, and replacing it would close another thread's descriptor;
  the descriptors that the library creates are therefore also moved when they are created (below).  A sandbox that
  restricts code is given to it with these APIs: a Program that sandboxed code creates or parses code in, and a module's
  Program (`inherit_module_sandbox_manager()`, which calls `setOwnSandboxManager()` directly), inherit the sandbox of
  code that was activated before, and do not reopen the descriptors again.  The cost is three `fcntl(F_GETFD)` calls per
  activation.  The host descriptor table rule completes it: native host code that closes a standard descriptor after the
  activation opens the gap again for the descriptors that the library does not create, so a host that no longer needs a
  standard descriptor makes it refer to the null device (`dup2()`) instead of closing it (documented in the sandboxing
  chapter, `sandbox_standard_descriptors`).
- *At creation*: a descriptor that the library creates for restricted code never takes a standard number, and
  neither does a socket that it creates for any code once a sandbox was activated in the process.  Both helpers
  duplicate a descriptor numbered 0-2 above 2 (`F_DUPFD_CLOEXEC`, or `F_DUPFD` and `FD_CLOEXEC` where the system has
  no `F_DUPFD_CLOEXEC`) and release the original; if the duplicate cannot be made, the original is closed and the
  creation fails (errno set), so they fail closed (`q_std_move_dup()` in `lib/QoreFile.cpp`).  Once a sandbox was
  activated in the process (`qore_standard_descriptors_reserved`), the standard number is not closed but given the
  null device (`q_std_heal()`: the null device is opened, and `dup2()` puts it on the number, which the caller holds
  until then, so that no other thread's descriptor can be replaced), as the activation does for a closed standard
  descriptor; the descriptor is inherited by the programs that the process starts.  A standard descriptor that
  became free after the activation (held across it by another thread, or closed by native code) is so filled again
  by the next descriptor that the library creates on it, and no descriptor that a library or module creates
  afterwards can take it.  If the null device cannot be put on it, the number is closed as before (qore#8540).
  - Sockets: `qore_move_from_standard_descriptor()` (`include/qore/intern/QoreLibIntern.h`) moves the descriptor when
    `qore_standard_descriptors_reserved` is set or the caller is restricted.  The flag is set when
    `qore_refill_standard_descriptors()` succeeds, and by `QoreProgram::setSandboxManager(sm)` when it sets the
    manager although the reopening failed; it is never cleared.  It does not depend on the thread that creates the
    socket, so the sockets that an async I/O thread or the resolver creates for restricted code are covered as well,
    and so are the host's own sockets.  The callers are the socket helpers of
    `include/qore/intern/qore_socket_private.h` (`qore_socket_cloexec()`, `qore_socket_cloexec_nonblock()`,
    `qore_accept_cloexec()`, `qore_accept_nonblock()`), through which every socket of the library is created or
    accepted: TCP, UDP and UNIX sockets, connect, bind, `accept()` and the accept poll operation, the HTTP/2
    connections (on a Socket) and the UDP sockets of HTTP/3 and QUIC.  The sockets that the library makes for itself
    are internal descriptors (below): those of the resolver (`QoreCaresSockets::asocket()` in `lib/QoreSocket.cpp`),
    of a QUIC connection migration (`lib/QuicPollOperations.cpp`), the probes of a port and the sockets that hold
    ports for a bind (`qore_socket_cloexec_internal()`), and the accepted end of the connection that holds a port for
    a bind on macOS (`qore_accept_cloexec_internal()`).
  - Files: `qore_qf_private::moveFromStandardDescriptor()` moves the descriptor only when the caller is restricted, as
    Files are opened in the thread of their caller.  `qore_qf_private::openFd()` (every policy-checked open:
    File::open(), open2(), the reopening methods, the file streams, named pipes, `q_open_policy_checked()`),
    `qore_qf_private::openUnnamed()` (File::openUnnamed()) and `File::getPipe()` call it (the pipe of
    `File::getPipe()` is created with `q_pipe_cloexec()`, the same routine as `qore_pipe_cloexec()` without its
    move: qore#8641).  The duplicate shares the
    open file description, so an unnamed file stays unnamed and File::linkUnnamed() links it through the moved
    descriptor.  Without it the File would be the process's standard stream for every Program from the moment it is
    opened (the standard I/O objects read and write that number), which no check of later method calls could undo.  A
    File of code that the rule allows keeps the lowest free descriptor, as before, also with a sandbox active: a host
    that puts a File on a standard number does so on purpose, and the File is refused to restricted code (*At call*).
    Code under a manager opens a path after the policy has pinned it, and the descriptor of the pin, an internal
    descriptor (below), takes a closed standard number first: once a sandbox was activated, it is moved and the null
    device put on the number, so that such a File does not take it (qore#8540).
  - Internal descriptors: `qore_move_internal_descriptor()` (`include/qore/intern/QoreLibIntern.h`) moves every
    descriptor that the library creates for itself whenever it is numbered 0-2, whether a sandbox was activated or
    not, as no such descriptor is ever meant to be a standard stream (qore#8540): the cancellation wakeup channels of
    threads (`lib/thread.cpp`), the event notifiers (`lib/QoreEventNotifier.cpp`), the event loops' epoll and kqueue
    descriptors (`lib/QoreEventLoop.cpp`), the eventfd and the ring of io_uring (`lib/QoreIoUring.cpp`: liburing
    cannot give a ring another descriptor, so a ring created on a standard number is kept while another one is set up,
    which then takes a higher number, and the kept ring's number is released as a moved descriptor's is; if no other
    ring can be set up, io_uring is not used), the pipes that `qore_pipe_cloexec()` creates (the commands of
    `backquote()`, the wakeup pipes of the systems without eventfd and kqueue), the resolver's sockets
    (`QoreCaresSockets::asocket()`), the socket of a QUIC connection migration, the probes of a port and the sockets
    that hold ports for a bind (`qore_socket_cloexec_internal()`, `qore_accept_cloexec_internal()`), the inert socket
    of a UNIX socket path check, and the descriptors that the library opens and closes again while it works: time
    zone files and directories, the descriptors with which a sandbox policy pins or checks a path
    (`lib/QoreSandboxManager.cpp`, `q_path_is_readable()`, `is_writable()`, the UNIX socket and DBI path pins), parsed
    source files and `%include` files (`qore_program_private::parseFile()`, `lib/scanner.lpp`), the files and
    directories of module loading, the certificate and key files, the AOT and `qcc` files and the jobserver pipe, and
    `/dev/tty`.  `FILE` and `DIR` streams are opened through
    `qore_fopen_internal()` and `qore_opendir_internal()`, which open the descriptor first and wrap the moved one, and
    the files that it reads whole are read with `qore_read_file_internal()` instead of `std::ifstream`, whose descriptor
    cannot be moved (the hosts file that a name lookup reads on an async I/O thread, for example).
    Moving them unconditionally also removes them as holders of a closed standard number across an activation: a
    descriptor that a library thread creates on a closed number before the activation and closes after it would be
    left to it by the reopening (it is open), and free the number with the sandbox active.  A binary module applies the
    same rule to its own descriptors with the public `q_move_from_standard_descriptor()` (`include/qore/QoreLib.h`),
    which the modules of this repository use for their own sockets, files and directories (mongodb, krb5, ml, i18n, and
    dataframe's Parquet reading via Arrow's descriptor-taking `Open(int fd)`), and with `QoreFdIStream`/`QoreFdOStream`
    (`include/qore/QoreFdStreambuf.h`, `_QORE_HAS_FD_STREAMBUF`, qore#8639), which open C++ file streams with
    `O_CLOEXEC` and move descriptors off 0-2 (used by dataframe's CSV reading and astparser's file parsing and tree
    printing).
    The module API for pinned paths moves the descriptors that it creates the same way: the directory that
    `qore_pin_path()` holds and each descriptor that `qore_pinned_path_open()` returns (qore#8548), so a module that
    writes files through a pinned path, as the dataframe module's `writeCSV()` and `writeParquet()` do (the target, a
    FIFO or device written directly, and the temporary file), gets no standard number for them.

  Code that the rule allows keeps the lowest free descriptor for its sockets and Files while no sandbox was activated
  in the process, as before.
- *At call*: a File with a standard descriptor that other code created and lent to restricted code is refused as
  described above.

The decision is made only for a descriptor numbered 0-2, so other creations cost one comparison.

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
- The descriptors that the C library and the third-party libraries create inside their own code are not moved
  from standard numbers: the library cannot reach them where they are created.  This covers the files that the C
  library opens for its own lookups (name resolution, user and group databases, character set conversion, the
  naming of another thread, the processor count; the library names its threads only from the threads themselves,
  which opens no file: qore#8598), the files and sockets of dynamic loading, TLS libraries, the resolver library's own
  configuration reads, the JIT compiler, and the libraries that binary modules use (a database client library, for
  example; the vendored line editor of the linenoise module is one).  Such a descriptor from an external library can
  still take a closed standard number, and hold it across an activation; the reopening at activation and the host
  descriptor table rule cover them.
- The parse-time `%include` path in `lib/scanner.lpp` still opens files with `fopen()` (tracked separately in
  qore#8652).
- The remaining direct opens of the library run only at process startup, before a sandbox can exist (the
  relocation check of the `qore` command, `qore_ensure_standard_fds()`, the `/etc/TIMEZONE` read on Solaris), or on
  Windows, or in debug test code (`lib/ql_debug.cpp`); the `popen()` fallback of `backquote()` is used only where
  neither `posix_spawn()` nor `fork()` is available.
- A descriptor that the host itself put on a closed standard number before the activation is open, so the reopening
  leaves it; it is the host's (a File that holds it is refused to restricted code as described above).
- `check_terminal_io()` stays keyed on the object.
