; Smoke test: checks the lit setup and that upstream tools are found.
; RUN: opt -S -passes=verify %s | FileCheck %s

; CHECK-LABEL: define i32 @id(
define i32 @id(i32 %x) {
  ret i32 %x
}
