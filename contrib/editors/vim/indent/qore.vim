" Vim indent file for Qore
" Language: Qore (https://qore.org)
" Copyright (C) 2026 Qore Technologies, s.r.o.

if exists("b:did_indent")
  finish
endif
let b:did_indent = 1

setlocal cindent
setlocal cinoptions=L0,(0,w1,W4,j1,J1
setlocal indentexpr=GetQoreIndent(v:lnum)
setlocal indentkeys=0{,0},0),0],:,0#,!^F,o,O,e

let b:undo_indent = "setlocal cindent< cinoptions< indentexpr< indentkeys<"

if exists("*GetQoreIndent")
  finish
endif

function! GetQoreIndent(lnum) abort
  let l:line = getline(a:lnum)
  " Parse directives always start at column 0
  if l:line =~# '^\s*%'
    return 0
  endif
  return cindent(a:lnum)
endfunction
