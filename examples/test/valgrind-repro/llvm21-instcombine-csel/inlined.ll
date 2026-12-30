; Copyright (C) 2026 Qore Technologies, s.r.o.
;
; a select that feeds an "and" only after g() was inlined into f(): InstCombine of LLVM 21.1 on aarch64 has the same
; report as for f.ll, in the pipeline of the inliner (see run.sh)
define internal i64 @g(i1 %c, i64 %a, i64 %b) {
  %s = select i1 %c, i64 %a, i64 %b
  ret i64 %s
}

define i64 @f(i1 %c, i64 %a, i64 %b, i64 %m) {
  %s = call i64 @g(i1 %c, i64 %a, i64 %b)
  %r = and i64 %s, %m
  ret i64 %r
}
