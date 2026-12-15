; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<very-busy-exprs>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; The output lists the numbered expressions (in order of first appearance),
; the expressions very busy at the start and end of each block, then the
; hoisting opportunities: an expression very busy at the end of a branching
; block that does not compute it. In builds with assertions enabled, the
; analysis also checks every set against a walk over the paths.

; The worked example from VeryBusyExprs.h. add %a, %b is computed on both
; paths from entry, so it can be hoisted there. load %x cannot: %else
; stores to %x before loading it.
; CHECK-LABEL: Very busy expressions for function 'worked_example':
; CHECK-NEXT:    expressions:
; CHECK-NEXT:      e0: add %a, %b
; CHECK-NEXT:      e1: load %x
; CHECK-NEXT:      e2: mul %t2, %l2
; CHECK-NEXT:    %entry
; CHECK-NEXT:      very-busy-in:  e0
; CHECK-NEXT:      very-busy-out: e0
; CHECK-NEXT:    %then
; CHECK-NEXT:      very-busy-in:  e0 e1
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    %else
; CHECK-NEXT:      very-busy-in:  e0
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    %join
; CHECK-NEXT:      very-busy-in:  none
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    hoistable:
; CHECK-NEXT:      e0 to the end of %entry
define i32 @worked_example(i1 %c, i32 %a, i32 %b) {
entry:
  %x = alloca i32
  store i32 %a, ptr %x
  br i1 %c, label %then, label %else
then:
  %t1 = add i32 %a, %b
  %l1 = load i32, ptr %x
  br label %join
else:
  store i32 %b, ptr %x
  %t2 = add i32 %a, %b
  %l2 = load i32, ptr %x
  %m = mul i32 %t2, %l2
  br label %join
join:
  %p = phi i32 [ %t1, %then ], [ %m, %else ]
  ret i32 %p
}

; A "must" problem: computed on one path only, so not very busy at the
; branch, and hoisting it would waste work on the other path.
; CHECK-LABEL: Very busy expressions for function 'one_path':
; CHECK-NEXT:    expressions:
; CHECK-NEXT:      e0: mul %a, %b
; CHECK-NEXT:    %entry
; CHECK-NEXT:      very-busy-in:  none
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    %then
; CHECK-NEXT:      very-busy-in:  e0
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    %join
; CHECK-NEXT:      very-busy-in:  none
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    hoistable: none
define void @one_path(i1 %c, i32 %a, i32 %b) {
entry:
  br i1 %c, label %then, label %join
then:
  %t = mul i32 %a, %b
  br label %join
join:
  ret void
}

; The kill that SSA does not remove (VeryBusyExprs.h, section 3): every
; path from entry computes add %i, %b at once, but the phi defines %i in
; between, so it is not very busy anywhere, not even at the start of %loop.
; CHECK-LABEL: Very busy expressions for function 'phi_kills':
; CHECK-NEXT:    expressions:
; CHECK-NEXT:      e0: add %i, %b
; CHECK-NEXT:      e1: icmp eq %i1, 0
; CHECK-NEXT:    %entry
; CHECK-NEXT:      very-busy-in:  none
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    %loop
; CHECK-NEXT:      very-busy-in:  none
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    %exit
; CHECK-NEXT:      very-busy-in:  none
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    hoistable: none
define i32 @phi_kills(i32 %a, i32 %b) {
entry:
  br label %loop
loop:
  %i = phi i32 [ %a, %entry ], [ %i1, %loop ]
  %i1 = add i32 %i, %b
  %done = icmp eq i32 %i1, 0
  br i1 %done, label %exit, label %loop
exit:
  ret i32 %i1
}

; mul %a, %b runs on every trip, but the path that runs the loop zero times
; skips it: it is not very busy before the loop (a job for LICM instead).
; CHECK-LABEL: Very busy expressions for function 'loop_body':
; CHECK-NEXT:    expressions:
; CHECK-NEXT:      e0: icmp slt %i, %n
; CHECK-NEXT:      e1: mul %a, %b
; CHECK-NEXT:      e2: add %i, 1
; CHECK-NEXT:    %entry
; CHECK-NEXT:      very-busy-in:  none
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    %header
; CHECK-NEXT:      very-busy-in:  none
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    %body
; CHECK-NEXT:      very-busy-in:  e1 e2
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    %exit
; CHECK-NEXT:      very-busy-in:  none
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    hoistable: none
define i32 @loop_body(i32 %a, i32 %b, i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i1, %body ]
  %c = icmp slt i32 %i, %n
  br i1 %c, label %body, label %exit
body:
  %t = mul i32 %a, %b
  %i1 = add i32 %i, 1
  br label %header
exit:
  ret i32 %i
}

; A path that never reaches an exit never fails "every path computes e":
; inside the infinite loop %spin, add %a, %b counts as very busy. At the
; end of entry it is not, because of the path to %exit.
; CHECK-LABEL: Very busy expressions for function 'no_exit':
; CHECK-NEXT:    expressions:
; CHECK-NEXT:      e0: add %a, %b
; CHECK-NEXT:    %entry
; CHECK-NEXT:      very-busy-in:  e0
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    %spin
; CHECK-NEXT:      very-busy-in:  e0
; CHECK-NEXT:      very-busy-out: e0
; CHECK-NEXT:    %exit
; CHECK-NEXT:      very-busy-in:  none
; CHECK-NEXT:      very-busy-out: none
; CHECK-NEXT:    hoistable: none
define void @no_exit(i1 %c, i32 %a, i32 %b) {
entry:
  %t = add i32 %a, %b
  br i1 %c, label %spin, label %exit
spin:
  br label %spin
exit:
  ret void
}

; Not SSA values, not expressions: nothing to anticipate.
; CHECK-LABEL: Very busy expressions for function 'no_expressions':
; CHECK-NEXT:    no expressions
define i32 @no_expressions(i32 %a) {
entry:
  ret i32 %a
}
