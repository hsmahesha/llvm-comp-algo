; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='unimodular-transform<1 0;1 1>' \
; RUN:   -S %s | FileCheck %s

; Skew j by i: y = (i, i + j). The (1, -1) vector becomes (1, 0): still
; legal, and the inner bounds lean: y1 from i to i + 98.
; CHECK-LABEL: @interchange_blocker(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %i.header
; CHECK-EMPTY:
; CHECK-NEXT:  i.header:
; CHECK-NEXT:    %i = phi i64 [ 1, %entry ], [ %i.next, %i.latch ]
; CHECK-NEXT:    %i.done = icmp sgt i64 %i, 98
; CHECK-NEXT:    br i1 %i.done, label %exit, label %y1.pre
; CHECK-EMPTY:
; CHECK-NEXT:  y1.pre:
; CHECK-NEXT:    %y1.ub = add i64 %i, 98
; CHECK-NEXT:    br label %y1.header
; CHECK-EMPTY:
; CHECK-NEXT:  y1.header:
; CHECK-NEXT:    %y1 = phi i64 [ %i, %y1.pre ], [ %y1.next, %y1.latch ]
; CHECK-NEXT:    %y1.done = icmp sgt i64 %y1, %y1.ub
; CHECK-NEXT:    br i1 %y1.done, label %i.latch, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %0 = sub i64 0, %i
; CHECK-NEXT:    %j = add i64 %0, %y1
; CHECK-NEXT:    %im1 = add nsw i64 %i, -1
; CHECK-NEXT:    %jp1 = add nsw i64 %j, 1
; CHECK-NEXT:    %src = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %im1, i64 %jp1
; CHECK-NEXT:    %x = load i32, ptr %src, align 4
; CHECK-NEXT:    %x1 = add i32 %x, 1
; CHECK-NEXT:    %dst = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
; CHECK-NEXT:    store i32 %x1, ptr %dst, align 4
; CHECK-NEXT:    br label %y1.latch
; CHECK-EMPTY:
; CHECK-NEXT:  y1.latch:
; CHECK-NEXT:    %y1.next = add i64 %y1, 1
; CHECK-NEXT:    br label %y1.header
; CHECK-EMPTY:
; CHECK-NEXT:  i.latch:
; CHECK-NEXT:    %i.next = add i64 %i, 1
; CHECK-NEXT:    br label %i.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @interchange_blocker(ptr noalias %A) {
entry:
  br label %i.header
i.header:
  %i = phi i64 [ 1, %entry ], [ %i.next, %i.latch ]
  %i.done = icmp sge i64 %i, 99
  br i1 %i.done, label %exit, label %i.body
i.body:
  br label %j.header
j.header:
  %j = phi i64 [ 0, %i.body ], [ %j.next, %j.latch ]
  %j.done = icmp sge i64 %j, 99
  br i1 %j.done, label %i.latch, label %j.body
j.body:
  br label %body
body:
  %im1 = add nsw i64 %i, -1
  %jp1 = add nsw i64 %j, 1
  %src = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %im1, i64 %jp1
  %x = load i32, ptr %src
  %x1 = add i32 %x, 1
  %dst = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
  store i32 %x1, ptr %dst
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

