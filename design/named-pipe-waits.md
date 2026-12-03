# Readiness waits on named pipes

Copyright (C) 2026 Qore Technologies, s.r.o.

## The platform difference

On Darwin (macOS 26.6 measured), `poll(2)` and kqueue (`EVFILT_READ`, `EVFILT_WRITE`) report neither:

- the end of a named pipe (FIFO) whose writers have all closed: no `POLLIN`, no `POLLHUP`, no `EV_EOF`, while
  `read(2)` returns 0;
- the write end of a full named pipe whose readers have all closed: nothing, while `write(2)` fails with `EPIPE`.

`select(2)` reports both: the descriptor is readable, or writable.  Anonymous pipes, socket pairs and ptys are
reported correctly by all three, and on Linux `poll(2)` and epoll report a named pipe's hang-up (`POLLHUP`,
`EPOLLHUP`, `EPOLLERR`).

`select(2)` reports the end of a named pipe only until a read has returned it: the kernel clears the pipe's end
condition when `read(2)` returns 0, so that a new writer can connect, while `read(2)` returns 0 again, without
waiting, as long as the pipe has no writer.  A wait after the end has been read therefore never ends, unless a new
writer connects and writes or closes.  With a new writer that has written nothing, a blocking `read(2)` waits, and a
nonblocking one fails with `EAGAIN`; with no writer, both return 0.  The two cases cannot be told apart without
making the descriptor nonblocking, which the other holders of its file description would see (see `FileStreamIo.h`).

A named pipe is told from an anonymous pipe with `fstat()`: both are `S_IFIFO`, and on Darwin an anonymous pipe has
`st_dev == 0`, a named pipe the device of its file system (also once unlinked).  Should an anonymous pipe ever be
taken for a named pipe, its wait would only use `select(2)`, which handles it the same way.

## The rule

A readiness wait on a descriptor that can be a named pipe uses one of:

- `qore_cancellable_poll()` (the cancellable wait; `lib/thread.cpp`);
- `qore_poll_compat()` (`include/qore/intern/QorePollCompat.h`): `poll(2)`, or `qore_select_poll()` when a descriptor
  is a named pipe on Darwin;
- `QoreEventLoop` (the AsyncIoController's loop and the `EventLoop` class), which keeps named pipes out of kqueue
  on Darwin and waits with `select(2)` for them and for the kqueue descriptor (readable when kqueue has events,
  including `EVFILT_USER` wakeups).

`qore_select_poll()` sizes its descriptor sets for the highest descriptor, so it has no `FD_SETSIZE` limit; libqore
is built with `_DARWIN_C_SOURCE`, which selects the variant of `select(2)` that takes descriptors above
`FD_SETSIZE` (the default variant fails with `EINVAL`).  It reports `POLLIN`, `POLLOUT` and `POLLPRI` as requested,
and `POLLNVAL` for a closed descriptor.  The event loop adds `QORE_EV_ERROR` to read readiness when nothing can be
read (`FIONREAD` is 0), as epoll and kqueue do for a hang-up, and drops a named pipe found closed, as kqueue drops a
closed descriptor.

## Reads after the end

`qore_qf_private` records that a read of a named pipe on Darwin returned the end (`fifo_end_read`; a read that
returns data clears it, as do closing the file and changing its descriptor).  Every read of a file's descriptor
records it: `readData()`, the character reads of `readLine()`, the poll read of `ReadOnlyFile::startPollRead()`
(`FileReadPollState`) and `FileInputStream::readNonBlock()`.  While it is set:

- a read with a wait (`readData()`), a read of the reads of lines, characters and binary integers
  (`qore_qf_private::read()`, see below) and `FileInputStream::readNonBlock()` return the end again unless the pipe
  has data at once, which `qore_fd_readable_now()` tells without the registry below; `File::isDataAvailable()` reports
  the end at once;
- the descriptor is in a process-wide registry (`qore_fifo_end_read_set()`, `QorePollCompat.cpp`; a leaf lock with
  a fork handler, keyed by descriptor and checked against its device and inode), and `qore_select_poll()` reports a
  registered descriptor readable at once, with the other descriptors as they are then; so do the waits built on it:
  `qore_cancellable_poll()` (also in binary modules), `qore_poll_compat()` (`InputStream::readWithTimeout()`, the
  stream pumps of sockets, `Socket::poll()`), and `QoreEventLoop` (`EventLoop`, `Socket::poll()`, the
  AsyncIoController), as a wait on Linux reports the hang-up.

The end is also returned while a new writer has connected but written nothing, where Linux would wait; its data is
read once the pipe has it.  A nonblocking descriptor is read without a wait first, which tells the cases apart.

Not covered (the kernel limit): a wait on a descriptor that no File has read, such as an `EventLoop` or a binary
module's `qore_cancellable_poll()` given a plain descriptor, or `Socket::poll()` on a pollable object of a binary
module, after a read of the descriptor outside a File returned the end; it waits until a new writer connects and
writes or closes.

## The end missed by a blocking read

On Darwin a named pipe is a pair of local sockets, and a blocking `read(2)` that starts while the writer is still open
can miss the end of the pipe and wait for ever: `soreceive()` drops the socket lock before it sleeps (to update the
sender, `uipc_rcvd()`), a last close in that gap sets `SS_CANTRCVMORE` and wakes nobody, and `soreceive()` then
rechecks only for data before `sbwait()` (issues #7998, #8008).  `select(2)` does not lose it: the close sets the
condition under the read socket's lock, under which `soo_select()` checks and registers.  Measured (4 processes at
once, the writer opening first): a threaded C reader of a named pipe hung 41 times in 160,000 rounds, while a reader
of an anonymous pipe (`pipe_read()`, which checks for the end and sleeps under the pipe lock) or of a socket pair hung
in none of 160,000 each.  Linux (`pipe_read()`, `unix_stream_data_wait()`) and FreeBSD (`pipe_read()`) check for the
end and sleep under one lock, so they have no such gap.

`readData()` waits before it reads.  The other reads of a file (`qore_qf_private::read()`: the character reads of
`readLine()`, `readUntil()` and `getchar()`, `readCheck()` for the binary integers, and the decoder of a stateful
encoding) wait on Darwin as well when the descriptor is a named pipe or a socket (the receive path of both is
`soreceive()`): with `qore_fd_readable_now()` first, then the cancellable wait of `qore_fd_wait_ready()`, and at the
end that a read has returned as `readData()` does.  The kind of the descriptor is found out with `fstat()` at the
first read after it changes (`read_wait`, reset by an open, a close, a redirect and `makeSpecial()`), so a read of a
regular file, an anonymous pipe or a device checks a flag only; on other platforms the code is not compiled.  A
descriptor changed outside the File (`dup2()` over a standard stream by other code) keeps the kind found before.

## Wait sites

| Site | Wait |
|------|------|
| `qore_qf_private::readData()` (File reads with a wait), `File::isDataAvailable()` | `qore_cancellable_poll()` |
| `qore_qf_private::read()` (reads of lines, characters and binary integers; Darwin) | `qore_cancellable_poll()` |
| `StdoutOutputStream`, `StderrOutputStream` (blocked writes) | `qore_cancellable_poll()` |
| `InputStream::readWithTimeout()`, `OutputStream::writeWithTimeout()` | `qore_poll_compat()` |
| stream pumps of sockets (`qore_socket_poll_fd_revents_now()`), the `Socket::poll()` pre-check | `qore_poll_compat()` |
| HTTP/3 request bodies from a stream (`QuicPollOperations.cpp`) | `qore_poll_compat()` |
| `ReadOnlyFile::startPollRead()`, `Socket::poll()`, `EventLoop` | `QoreEventLoop` |
| `FileInputStream::readNonBlock()`, `FileOutputStream::writeNonBlock()` (checks that do not wait) | `qore_poll_compat()` (`FileStreamIo.h`) |

Not affected: the backquote operator (anonymous pipes), socket waits, the terminal reads of `linenoise`, File reads
without a wait on other platforms than Darwin (`read(2)` returns 0 at the end), and the `poll(2)` fallback of the
event loop (not used on Darwin).

Tests: `examples/test/qore/classes/File/FileFifo.qtest`, `examples/test/qore/classes/File/FileFifoReadEnd.qtest`
and `examples/test/module-cpp-api/fifo/fifo-waits.qtest`.
