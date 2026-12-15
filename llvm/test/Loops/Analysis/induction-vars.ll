; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<induction-vars>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; In builds with assertions enabled, every recurrence and known
; backedge-taken count is also checked against LLVM's ScalarEvolution.

; InductionVariables.h, sections 1 and 3: the example of section 1, and a
; shift. The loop leaves when %i == %n, counting up from 0: the back edge
; is taken %n times.
; CHECK-LABEL: Induction variables for function 'basic_up':
; CHECK-NEXT:    loop %header:
; CHECK-NEXT:      %i = {0,+,1}  basic
; CHECK-NEXT:      %t = {0,+,4}
; CHECK-NEXT:      %u = {8,+,4}
; CHECK-NEXT:      %w = {0,+,8}
; CHECK-NEXT:      %i.next = {1,+,1}
; CHECK-NEXT:      backedge-taken count: %n
define void @basic_up(i32 %n, ptr %p) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
  %done = icmp eq i32 %i, %n
  br i1 %done, label %exit, label %body
body:
  %t = mul i32 %i, 4
  %u = add i32 %t, 8
  %w = shl i32 %i, 3
  store i32 %u, ptr %p
  store i32 %w, ptr %p
  %i.next = add i32 %i, 1
  br label %header
exit:
  ret void
}

; A down-counter and a symbolic step. The sum of two recurrences adds starts
; and steps. The latch leaves when %i.next = {%n - 1,+,-1} <= 0.
; CHECK-LABEL: Induction variables for function 'down_and_symbolic':
; CHECK-NEXT:    loop %loop:
; CHECK-NEXT:      %i = {%n,+,-1}  basic
; CHECK-NEXT:      %j = {0,+,%s}  basic
; CHECK-NEXT:      %sum = {%n,+,%s - 1}
; CHECK-NEXT:      %i.next = {%n - 1,+,-1}
; CHECK-NEXT:      %j.next = {%s,+,%s}
; CHECK-NEXT:      backedge-taken count: %n - 1  (if 0 <=s %n - 1, else 0)
define void @down_and_symbolic(i32 %n, i32 %s, ptr %p) {
entry:
  br label %loop
loop:
  %i = phi i32 [ %n, %entry ], [ %i.next, %loop ]
  %j = phi i32 [ 0, %entry ], [ %j.next, %loop ]
  %sum = add i32 %i, %j
  store i32 %sum, ptr %p
  %i.next = sub i32 %i, 1
  %j.next = add i32 %j, %s
  %done = icmp sle i32 %i.next, 0
  br i1 %done, label %exit, label %loop
exit:
  ret void
}

; Section 3: i * i and the accumulator %s are nested recurrences, %k goes
; through a select, %d doubles (both operands on the cycle), and %e flips
; between 0 and 5 (5 - %e: the cycle is the second operand): none is
; affine. The latch leaves when %i.next >= 10: 9 back edges.
; CHECK-LABEL: Induction variables for function 'not_affine':
; CHECK-NEXT:    loop %loop:
; CHECK-NEXT:      %i = {0,+,1}  basic
; CHECK-NEXT:      %i.next = {1,+,1}
; CHECK-NEXT:      backedge-taken count: 9
define void @not_affine(i32 %n, ptr %p) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %s = phi i32 [ 0, %entry ], [ %s.next, %loop ]
  %k = phi i32 [ 0, %entry ], [ %k.next, %loop ]
  %d = phi i32 [ 1, %entry ], [ %d.next, %loop ]
  %e = phi i32 [ 0, %entry ], [ %e.next, %loop ]
  %d.next = add i32 %d, %d
  %e.next = sub i32 5, %e
  %sq = mul i32 %i, %i
  store i32 %sq, ptr %p
  %s.next = add i32 %s, %i
  %c = icmp slt i32 %k, 5
  %k1 = add i32 %k, 1
  %k.next = select i1 %c, i32 %k1, i32 0
  %i.next = add i32 %i, 1
  %done = icmp slt i32 %i.next, 10
  br i1 %done, label %loop, label %exit
exit:
  store i32 %s.next, ptr %p
  store i32 %d.next, ptr %p
  store i32 %e.next, ptr %p
  ret void
}

; Section 4: with step 2 and ==, %n odd means wrapping around: unknown.
; CHECK-LABEL: Induction variables for function 'step_two':
; CHECK-NEXT:    loop %loop:
; CHECK-NEXT:      %i = {0,+,2}  basic
; CHECK-NEXT:      %i.next = {2,+,2}
; CHECK-NEXT:      backedge-taken count: unknown
define void @step_two(i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %i.next = add i32 %i, 2
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  ret void
}

; Section 4: while (i < n) leaves when %i >= %n; if %n < 0, at once.
; CHECK-LABEL: Induction variables for function 'while_lt':
; CHECK-NEXT:    loop %header:
; CHECK-NEXT:      %i = {0,+,1}  basic
; CHECK-NEXT:      %i.next = {1,+,1}
; CHECK-NEXT:      backedge-taken count: %n  (if 0 <=s %n, else 0)
define void @while_lt(i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
  %c = icmp slt i32 %i, %n
  br i1 %c, label %body, label %exit
body:
  %i.next = add i32 %i, 1
  br label %header
exit:
  ret void
}

; Section 4: two exiting blocks: unknown.
; CHECK-LABEL: Induction variables for function 'two_exits':
; CHECK-NEXT:    loop %header:
; CHECK-NEXT:      %i = {0,+,1}  basic
; CHECK-NEXT:      %i.next = {1,+,1}
; CHECK-NEXT:      backedge-taken count: unknown
define void @two_exits(i32 %n, i1 %b) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %latch ]
  br i1 %b, label %exit, label %latch
latch:
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %header
exit:
  ret void
}
