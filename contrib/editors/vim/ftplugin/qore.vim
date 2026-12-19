" Vim filetype plugin for Qore
" Copyright (C) 2026 Qore Technologies, s.r.o.

if exists("b:did_ftplugin")
  finish
endif
let b:did_ftplugin = 1

setlocal commentstring=#\ %s
setlocal comments=s1:/*,mb:*,ex:*/,:#!,:#
setlocal formatoptions-=t formatoptions+=croql
setlocal shiftwidth=4
setlocal tabstop=4
setlocal softtabstop=4
setlocal expandtab
setlocal suffixesadd=.qm,.qc,.q,.qr

let b:undo_ftplugin = "setlocal commentstring< comments< formatoptions< shiftwidth< tabstop< softtabstop< expandtab< suffixesadd<"
