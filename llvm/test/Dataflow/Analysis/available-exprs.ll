; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<available-exprs>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; The output lists the numbered expressions (in order of first appearance),
; the expressions available at the start and end of each block, then the
; fully redundant instructions: those whose expression is already available
; where they run. In builds with assertions enabled, the analysis also
; checks every set and every redundancy against a walk over the paths.

; The worked example from AvailableExprs.h. add %a, %b is computed in both
; arms, so %t3 is redundant though neither %t1 nor %t2 dominates it. mul is
; computed in one arm only. The store in %else kills load %x.
; CHECK-LABEL: Available expressions for function 'worked_example':
; CHECK-NEXT:    expressions:
; CHECK-NEXT:      e0: load %x
; CHECK-NEXT:      e1: add %a, %b
; CHECK-NEXT:      e2: mul %a, %b
; CHECK-NEXT:    %entry
; CHECK-NEXT:      available-in:  none
; CHECK-NEXT:      available-out: e0
; CHECK-NEXT:    %then
; CHECK-NEXT:      available-in:  e0
; CHECK-NEXT:      available-out: e0 e1
; CHECK-NEXT:    %else
; CHECK-NEXT:      available-in:  e0
; CHECK-NEXT:      available-out: e1 e2
; CHECK-NEXT:    %join
; CHECK-NEXT:      available-in:  e1
; CHECK-NEXT:      available-out: e0 e1 e2
; CHECK-NEXT:    redundant:
; CHECK-NEXT:      %t3 in %join: e1
define i32 @worked_example(i1 %c, i32 %a, i32 %b) {
entry:
  %x = alloca i32
  store i32 %a, ptr %x
  %l0 = load i32, ptr %x
  br i1 %c, label %then, label %else
then:
  %t1 = add i32 %a, %b
  br label %join
else:
  %t2 = add i32 %a, %b
  %m1 = mul i32 %a, %b
  store i32 %b, ptr %x
  br label %join
join:
  %t3 = add i32 %a, %b
  %m2 = mul i32 %a, %b
  %l1 = load i32, ptr %x
  ret i32 %t3
}

; Local CSE. Operand order matters (a limitation): add %b, %a is a
; different expression from add %a, %b.
; CHECK-LABEL: Available expressions for function 'straight_line':
; CHECK-NEXT:    expressions:
; CHECK-NEXT:      e0: add %a, %b
; CHECK-NEXT:      e1: add %b, %a
; CHECK-NEXT:      e2: sub %t2, %t3
; CHECK-NEXT:    %entry
; CHECK-NEXT:      available-in:  none
; CHECK-NEXT:      available-out: e0 e1 e2
; CHECK-NEXT:    redundant:
; CHECK-NEXT:      %t2 in %entry: e0
define i32 @straight_line(i32 %a, i32 %b) {
entry:
  %t1 = add i32 %a, %b
  %t2 = add i32 %a, %b
  %t3 = add i32 %b, %a
  %s = sub i32 %t2, %t3
  ret i32 %s
}

; A "must" problem: computed on one path only, so not available at the
; join. (This is a partial redundancy, PRE's job.)
; CHECK-LABEL: Available expressions for function 'one_path':
; CHECK-NEXT:    expressions:
; CHECK-NEXT:      e0: mul %a, %b
; CHECK-NEXT:    %entry
; CHECK-NEXT:      available-in:  none
; CHECK-NEXT:      available-out: none
; CHECK-NEXT:    %then
; CHECK-NEXT:      available-in:  none
; CHECK-NEXT:      available-out: e0
; CHECK-NEXT:    %join
; CHECK-NEXT:      available-in:  none
; CHECK-NEXT:      available-out: e0
; CHECK-NEXT:    redundant: none
define i32 @one_path(i1 %c, i32 %a, i32 %b) {
entry:
  br i1 %c, label %then, label %join
then:
  %t1 = mul i32 %a, %b
  br label %join
join:
  %t2 = mul i32 %a, %b
  ret i32 %t2
}

; Why sets start full: In(header) = Out(entry) ∩ Out(body), and Out(body)
; depends on In(header). Starting from full, mul %a, %b survives around the
; back edge and %t1 in the loop is redundant. The compare reads the phi %i
; and is computed only in the loop, so it is not available at the start of
; header: SSA needs no kill for it (AvailableExprs.h, section 3).
; CHECK-LABEL: Available expressions for function 'loop_invariant':
; CHECK-NEXT:    expressions:
; CHECK-NEXT:      e0: mul %a, %b
; CHECK-NEXT:      e1: icmp slt %i, %n
; CHECK-NEXT:      e2: add %i, 1
; CHECK-NEXT:    %entry
; CHECK-NEXT:      available-in:  none
; CHECK-NEXT:      available-out: e0
; CHECK-NEXT:    %header
; CHECK-NEXT:      available-in:  e0
; CHECK-NEXT:      available-out: e0 e1
; CHECK-NEXT:    %body
; CHECK-NEXT:      available-in:  e0 e1
; CHECK-NEXT:      available-out: e0 e1 e2
; CHECK-NEXT:    %exit
; CHECK-NEXT:      available-in:  e0 e1
; CHECK-NEXT:      available-out: e0 e1
; CHECK-NEXT:    redundant:
; CHECK-NEXT:      %t1 in %body: e0
define i32 @loop_invariant(i32 %a, i32 %b, i32 %n) {
entry:
  %t0 = mul i32 %a, %b
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i1, %body ]
  %c = icmp slt i32 %i, %n
  br i1 %c, label %body, label %exit
body:
  %t1 = mul i32 %a, %b
  %i1 = add i32 %i, 1
  br label %header
exit:
  ret i32 %t0
}

; Loads of a variable are expressions, and a store kills them: %l2 can
; reuse %l1, %l3 cannot reuse anything, %l4 can reuse %l3.
; CHECK-LABEL: Available expressions for function 'loads':
; CHECK-NEXT:    expressions:
; CHECK-NEXT:      e0: load %x
; CHECK-NEXT:      e1: add %l1, %l2
; CHECK-NEXT:      e2: add %l3, %l4
; CHECK-NEXT:      e3: add %s1, %s2
; CHECK-NEXT:    %entry
; CHECK-NEXT:      available-in:  none
; CHECK-NEXT:      available-out: e0 e1 e2 e3
; CHECK-NEXT:    redundant:
; CHECK-NEXT:      %l2 in %entry: e0
; CHECK-NEXT:      %l4 in %entry: e0
define i32 @loads() {
entry:
  %x = alloca i32
  store i32 1, ptr %x
  %l1 = load i32, ptr %x
  %l2 = load i32, ptr %x
  store i32 2, ptr %x
  %l3 = load i32, ptr %x
  %l4 = load i32, ptr %x
  %s1 = add i32 %l1, %l2
  %s2 = add i32 %l3, %l4
  %s = add i32 %s1, %s2
  ret i32 %s
}

; Loads of an escaping alloca are not expressions: the call might write it.
; CHECK-LABEL: Available expressions for function 'escaping':
; CHECK-NEXT:    no expressions
declare void @clobber(ptr)
define i32 @escaping() {
entry:
  %p = alloca i32
  call void @clobber(ptr %p)
  %l1 = load i32, ptr %p
  call void @clobber(ptr %p)
  %l2 = load i32, ptr %p
  ret i32 %l2
}

; No path reaches %dead, so "every path computes e" holds for every e: all
; expressions are available there, and %t2 counts as redundant.
; CHECK-LABEL: Available expressions for function 'unreachable':
; CHECK-NEXT:    expressions:
; CHECK-NEXT:      e0: add %a, %b
; CHECK-NEXT:      e1: sub %a, %b
; CHECK-NEXT:    %entry
; CHECK-NEXT:      available-in:  none
; CHECK-NEXT:      available-out: e0
; CHECK-NEXT:    %dead
; CHECK-NEXT:      available-in:  e0 e1
; CHECK-NEXT:      available-out: e0 e1
; CHECK-NEXT:    redundant:
; CHECK-NEXT:      %t2 in %dead: e1
define i32 @unreachable(i32 %a, i32 %b) {
entry:
  %t1 = add i32 %a, %b
  ret i32 %t1
dead:
  %t2 = sub i32 %a, %b
  ret i32 %t2
}
