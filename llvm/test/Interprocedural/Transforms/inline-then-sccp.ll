; RUN: opt -load-pass-plugin=%compalgo_plugin \
; RUN:   -passes='simple-inline,function(sparse-cond-const-prop)' -S %s \
; RUN:   | FileCheck %s

; Inliner.h, section 1: inlining is an enabler. Inside @f, the copy of @sq
; sees the constant 3, so SCCP (layer 3) folds the whole call to 10. Without
; inlining, SCCP sees only a call it knows nothing about.

define i32 @sq(i32 %x) {
  %r = mul i32 %x, %x
  ret i32 %r
}

; CHECK-LABEL: define i32 @f(
; CHECK-NOT:     call
; CHECK:         ret i32 10
define i32 @f() {
  %s = call i32 @sq(i32 3)
  %t = add i32 %s, 1
  ret i32 %t
}
