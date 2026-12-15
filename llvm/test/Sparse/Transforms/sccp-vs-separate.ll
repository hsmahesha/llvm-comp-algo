; RUN: opt -load-pass-plugin=%compalgo_plugin \
; RUN:   -passes='simple-const-prop,aggressive-dce,simple-const-prop,aggressive-dce' \
; RUN:   -S %s | FileCheck %s --check-prefix=SEPARATE
; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=sparse-cond-const-prop \
; RUN:   -S %s | FileCheck %s --check-prefix=SCCP

; SCCP.h, section 5: SCCP finds more than constant propagation and dead
; branch removal run one after the other, even twice. On the worked
; example, each needs the other's answer first: the separate passes change
; nothing, SCCP folds the loop.

; SEPARATE-LABEL: define i32 @worked_example(
; SEPARATE:         %i = phi i32 [ 1, %entry ], [ %i.next, %latch ]
; SEPARATE:         br i1 %c, label %then, label %else
; SEPARATE:         ret i32 %i

; SCCP-LABEL: define i32 @worked_example(
; SCCP-NOT:     phi
; SCCP-NOT:     %else
; SCCP:         ret i32 1

declare i1 @more()

define i32 @worked_example() {
entry:
  br label %loop
loop:
  %i = phi i32 [ 1, %entry ], [ %i.next, %latch ]
  %c = icmp eq i32 %i, 1
  br i1 %c, label %then, label %else
then:
  br label %latch
else:
  br label %latch
latch:
  %i.next = phi i32 [ %i, %then ], [ 2, %else ]
  %again = call i1 @more()
  br i1 %again, label %loop, label %exit
exit:
  ret i32 %i
}
