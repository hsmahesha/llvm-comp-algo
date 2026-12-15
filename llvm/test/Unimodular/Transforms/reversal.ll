; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='unimodular-transform<-1 0;0 1>' \
; RUN:   -S %s | FileCheck %s

; Reversal of the outer loop: y = -i runs from -(n - 1) to 0, and the body
; recomputes i = -y.
; CHECK-LABEL: @triangle(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %0 = sub i64 0, %n
; CHECK-NEXT:    %i.rev.lb = add i64 %0, 1
; CHECK-NEXT:    br label %i.rev.header
; CHECK-EMPTY:
; CHECK-NEXT:  i.rev.header:
; CHECK-NEXT:    %i.rev = phi i64 [ %i.rev.lb, %entry ], [ %i.rev.next, %i.rev.latch ]
; CHECK-NEXT:    %i.rev.done = icmp sgt i64 %i.rev, 0
; CHECK-NEXT:    br i1 %i.rev.done, label %exit, label %j.pre
; CHECK-EMPTY:
; CHECK-NEXT:  j.pre:
; CHECK-NEXT:    %j.ub = sub i64 0, %i.rev
; CHECK-NEXT:    br label %j.header
; CHECK-EMPTY:
; CHECK-NEXT:  j.header:
; CHECK-NEXT:    %j = phi i64 [ 0, %j.pre ], [ %j.next, %j.latch ]
; CHECK-NEXT:    %j.done = icmp sgt i64 %j, %j.ub
; CHECK-NEXT:    br i1 %j.done, label %i.rev.latch, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %i = sub i64 0, %i.rev
; CHECK-NEXT:    %p = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
; CHECK-NEXT:    %v = trunc i64 %i to i32
; CHECK-NEXT:    %w = trunc i64 %j to i32
; CHECK-NEXT:    %vw = mul i32 %v, %w
; CHECK-NEXT:    store i32 %vw, ptr %p, align 4
; CHECK-NEXT:    br label %j.latch
; CHECK-EMPTY:
; CHECK-NEXT:  j.latch:
; CHECK-NEXT:    %j.next = add i64 %j, 1
; CHECK-NEXT:    br label %j.header
; CHECK-EMPTY:
; CHECK-NEXT:  i.rev.latch:
; CHECK-NEXT:    %i.rev.next = add i64 %i.rev, 1
; CHECK-NEXT:    br label %i.rev.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @triangle(ptr noalias %A, i64 %n) {
entry:
  br label %i.header
i.header:
  %i = phi i64 [ 0, %entry ], [ %i.next, %i.latch ]
  %i.done = icmp sge i64 %i, %n
  br i1 %i.done, label %exit, label %i.body
i.body:
  %i1 = add nsw i64 %i, 1
  br label %j.header
j.header:
  %j = phi i64 [ 0, %i.body ], [ %j.next, %j.latch ]
  %j.done = icmp sge i64 %j, %i1
  br i1 %j.done, label %i.latch, label %j.body
j.body:
  br label %body
body:
  %p = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
  %v = trunc i64 %i to i32
  %w = trunc i64 %j to i32
  %vw = mul i32 %v, %w
  store i32 %vw, ptr %p
  br label %j.latch
j.latch:
  %j.next = add nsw i64 %j, 1
  br label %j.header
i.latch:
  %i.next = add nsw i64 %i, 1
  br label %i.header
exit:
  ret void
}

