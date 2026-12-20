" Filetype detection for Qore
" Copyright (C) 2026 Qore Technologies, s.r.o.

au BufRead,BufNewFile *.q,*.qm,*.qr,*.qtest,*.qc,*.ql,*.qsd,*.qfd,*.qwf,*.qjob,*.qclass,*.qconst,*.qconn,*.qsm,*.qstep,*.qmc set filetype=qore

" Detect Qore scripts via shebang
au BufRead,BufNewFile * if getline(1) =~# '^#!.*\<qore\>' | set filetype=qore | endif
