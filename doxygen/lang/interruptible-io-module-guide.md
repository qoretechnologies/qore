# Interruptible I/O and Sandboxing for Binary Modules

The module author's guide to interruptible I/O is published with the language reference as the page
`interruptible_io_module_guide`; its source is `doxygen/lang/228_interruptible_io_module_guide.dox.tmpl`.
The design behind it is in `design/cooperative-cancellation.md`.

Carrying the sandbox of a call to another thread (`QoreSandboxCapture`) and the whole context of a call - its
application, restrictions, sandbox and caller - to a module's worker thread (`QoreCallContext` and
`QoreCallContextHelper` in `qore/QoreCallContext.h`) are described in its sections
`interruptible_io_sandbox_threads` and `interruptible_io_call_context`; the design is in `design/call-context.md`.
