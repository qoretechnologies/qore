" Vim syntax file for Qore
" Language: Qore (https://qore.org)
" Copyright (C) 2026 Qore Technologies, s.r.o.

if exists("b:current_syntax")
  finish
endif

let s:cpo_save = &cpo
set cpo&vim

" Comments
syn keyword qoreTodo contained TODO FIXME XXX NOTE HACK
syn match qoreDocLineComment /#!.*$/ contains=qoreTodo,@Spell
syn match qoreLineComment /#[^!].*$\|#$/ contains=qoreTodo,@Spell
syn region qoreDocBlockComment start="/\*\*[^/]" end="\*/" contains=qoreTodo,@Spell fold
syn region qoreBlockComment start="/\*" end="\*/" contains=qoreTodo,@Spell fold

" Parse & conditional directives
syn match qoreDirective /^\s*%\(modern\|new-style\|strict-args\|strict-types\|require-types\|require-our\|require-dollar\|allow-bare-refs\|assume-local\|no-global-vars\|no-subroutine-defs\|no-threads\|no-thread-classes\|no-thread-control\|no-top-level\|no-child-restrictions\|no-external-process\|no-external-info\|no-external-access\|no-filesystem\|no-network\|no-io\|no-database\|no-gui\|no-terminal-io\|no-modules\|no-reflection\|no-transient\|no-debugging\|no-uncontrolled-apis\|allow-debugger\|allow-injection\|allow-weak-references\|broken-int-assignments\|broken-list-parsing\|broken-logic-precedence\|broken-loop-statement\|broken-operators\|broken-references\|broken-sprintf\|broken-cast\|broken-range\|broken-varargs\|correct-int-assignments\|correct-list-parsing\|correct-logic-precedence\|correct-loop-statement\|correct-operators\|correct-references\|correct-sprintf\|correct-cast\|correct-range\|correct-varargs\|old-style\|loose-args\|loose-types\|perl-bool-eval\|strict-bool-eval\|strong-encapsulation\|allow-returns\|disable-all-warnings\|disable-warning\|enable-all-warnings\|enable-warning\|append-include-path\|append-module-path\|prepend-module-path\|define\|undef\|ifdef\|ifndef\|else\|endif\|elif\|include\|try-module\|try-reexport-module\|endtry\|requires\|exec-class\|push-parse-options\|lock-options\|lockdown\|set-time-zone\|module-cmd\|correct-list-parsing\)\>/

" Keywords
syn keyword qoreConditional if else switch case default
syn keyword qoreRepeat while do for foreach break continue
syn keyword qoreReturn return thread_exit
syn keyword qoreException try catch throw rethrow on_exit on_success on_error
syn keyword qoreFunction sub returns constructor destructor copy
syn keyword qoreStructure class namespace hashdecl typedef enum module inherits
syn keyword qoreModifier abstract final static synchronized deprecated transient public private const our my thread_local reexport
syn match qoreModifier /\<private:\(internal\|hierarchy\)\>/
syn match qoreModifier /@\(override\|debug\|assert\|discard\)\>/
syn keyword qoreOperator new cast background delete remove exists elements keys shift pop chomp trim push unshift splice extract map select foldl foldr find in where iterate instanceof first any all take drop takewhile takeuntil
" count is a soft keyword. Avoid member access, calls and assignments.
syn match qoreOperator /\%(\.\s*\)\@<!\<count\>\ze\s\+[[:alnum:]_$("'[]/
syn keyword qoreKeyword context summarize by sortBy sortDescendingBy

" Types
syn keyword qoreType int float number bool char string date binary hash list object code reference nothing any auto data softint softfloat softnumber softbool softchar softstring softdate softlist timeout absolute relative union

" Constants & builtins
syn keyword qoreBoolean True False
syn keyword qoreConstant NULL NOTHING
syn keyword qoreSpecial self
syn match qoreConstant /\<[A-Z][A-Z0-9_]*[A-Z0-9]\>/
syn match qoreSpecial /\$\(\d\+\|#\|%\)\|\$/

" Strings & characters
syn match qoreEscape contained /\\\(x\x\{1,2}\|u\x\{4}\|U\x\{8}\|[0-7]\{1,3}\|.\)/
syn region qoreDoubleString start=+"+ skip=+\\\\\|\\"+ end=+"+ contains=qoreEscape,@Spell
syn region qoreSingleString start=+'+ skip=+\\\\\|\\'+ end=+'+ contains=@Spell
syn match qoreCharLiteral /c'\([^'\\]\|\\.\)'/
syn region qoreBackquote start=+`+ skip=+\\`+ end=+`+

" Regex literals (after =~, !~, or standalone match/subst/trans)
syn match qoreRegex /\([=!]\~\s*\)\@<=s\/\(\\\/\|\[^\/]\)*\/\(\\\/\|\[^\/]\)*\/[imsxgu]*/
syn match qoreRegex /\([=!]\~\s*\)\@<=x\?\/\(\\\/\|\[^\/]\)*\/[imsxgu]*/
syn match qoreRegex /\([=!]\~\s*\)\@<=tr\/\(\\\/\|\[^\/]\)*\/\(\\\/\|\[^\/]\)*\//

" Numbers, binary literals, dates, times
syn match qoreNumber /\<\d\+\(n\)\?\>/
syn match qoreFloat /\<\d\+\.\d\+\([eE][+-]\?\d\+\)\?\(n\)\?\>/
syn match qoreNumber /\<0[xX]\x\+\>/
syn match qoreNumber /\<0[bB][01]\+\>/
syn match qoreFloat /@\(inf\|nan\)@\(n\)\?/
syn match qoreBinary /<\(\x\x\)\+>/
syn match qoreDate /\<\d\{4}-\d\{2}-\d\{2}\([T ]\d\{2}:\d\{2}:\d\{2}\(\.\d\+\)\?\(Z\|[+-]\d\{2}\(:\d\{2}\)\?\)\?\)\?\>/
syn match qoreDate /\<P\(\d\+[YMWD]\)\+\(T\(\d\+[HMS]\)\+\)\?\>\|\<PT\(\d\+[HMS]\)\+\>/
syn match qoreDate /\<\d\+\(Y\|M\|D\|h\|m\|s\|ms\|us\)\>/

" Variables (legacy $var)
syn match qoreVariable /\$\h\w*/

" Function calls
syn match qoreFunctionCall /\<\h\w*\ze\s*(/

" Highlight links
hi def link qoreTodo Todo
hi def link qoreLineComment Comment
hi def link qoreBlockComment Comment
hi def link qoreDocLineComment SpecialComment
hi def link qoreDocBlockComment SpecialComment
hi def link qoreDirective PreProc
hi def link qoreConditional Conditional
hi def link qoreRepeat Repeat
hi def link qoreReturn Statement
hi def link qoreException Exception
hi def link qoreFunction Keyword
hi def link qoreStructure Structure
hi def link qoreModifier StorageClass
hi def link qoreOperator Operator
hi def link qoreKeyword Keyword
hi def link qoreType Type
hi def link qoreBoolean Boolean
hi def link qoreConstant Constant
hi def link qoreSpecial Special
hi def link qoreEscape SpecialChar
hi def link qoreDoubleString String
hi def link qoreSingleString String
hi def link qoreCharLiteral Character
hi def link qoreBackquote Special
hi def link qoreRegex String
hi def link qoreNumber Number
hi def link qoreFloat Float
hi def link qoreBinary Number
hi def link qoreDate Number
hi def link qoreVariable Identifier
hi def link qoreFunctionCall Function

let b:current_syntax = "qore"

let &cpo = s:cpo_save
unlet s:cpo_save
