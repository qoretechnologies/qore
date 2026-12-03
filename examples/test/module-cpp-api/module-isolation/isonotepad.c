/* a note of another owner of 8 KiB, linked into isomode before its module flags note, so that the note segment of
   the module is larger than a page (qore#8402)

   Copyright (C) 2026 Qore Technologies, s.r.o.  MIT license (see the module sources of this directory).
*/

__asm__(
    ".pushsection .note.qore.amodule,\"a\",%note\n"
    ".balign 4\n"
    ".long 4\n"
    ".long 8192\n"
    ".long 1\n"
    ".asciz \"Pad\"\n"
    ".balign 4\n"
    ".fill 8192, 1, 0x5a\n"
    ".popsection\n");
