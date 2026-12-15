; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='unimodular-transform<0 0 1;1 0 0;0 1 0>' \
; RUN:   -S %s | FileCheck %s

; Depth 3: the loops rotated, k outermost: T = [[0, 0, 1], [1, 0, 0], [0, 1, 0]].
; CHECK-LABEL: @depth_three_rotate(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %k.header
; CHECK-EMPTY:
; CHECK-NEXT:  k.header:
; CHECK-NEXT:    %k = phi i64 [ 0, %entry ], [ %k.next, %k.latch ]
; CHECK-NEXT:    %k.done = icmp sgt i64 %k, 9
; CHECK-NEXT:    br i1 %k.done, label %exit, label %i.pre
; CHECK-EMPTY:
; CHECK-NEXT:  i.pre:
; CHECK-NEXT:    br label %i.header
; CHECK-EMPTY:
; CHECK-NEXT:  i.header:
; CHECK-NEXT:    %i = phi i64 [ 0, %i.pre ], [ %i.next, %i.latch ]
; CHECK-NEXT:    %i.done = icmp sgt i64 %i, 9
; CHECK-NEXT:    br i1 %i.done, label %k.latch, label %j.pre
; CHECK-EMPTY:
; CHECK-NEXT:  j.pre:
; CHECK-NEXT:    br label %j.header
; CHECK-EMPTY:
; CHECK-NEXT:  j.header:
; CHECK-NEXT:    %j = phi i64 [ 0, %j.pre ], [ %j.next, %j.latch ]
; CHECK-NEXT:    %j.done = icmp sgt i64 %j, 9
; CHECK-NEXT:    br i1 %j.done, label %i.latch, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %p = getelementptr inbounds [10 x [10 x [10 x i32]]], ptr %A, i64 0, i64 %i, i64 %j, i64 %k
; CHECK-NEXT:    %x = load i32, ptr %p, align 4
; CHECK-NEXT:    %t = trunc i64 %k to i32
; CHECK-NEXT:    %y = add i32 %x, %t
; CHECK-NEXT:    store i32 %y, ptr %p, align 4
; CHECK-NEXT:    br label %j.latch
; CHECK-EMPTY:
; CHECK-NEXT:  j.latch:
; CHECK-NEXT:    %j.next = add i64 %j, 1
; CHECK-NEXT:    br label %j.header
; CHECK-EMPTY:
; CHECK-NEXT:  i.latch:
; CHECK-NEXT:    %i.next = add i64 %i, 1
; CHECK-NEXT:    br label %i.header
; CHECK-EMPTY:
; CHECK-NEXT:  k.latch:
; CHECK-NEXT:    %k.next = add i64 %k, 1
; CHECK-NEXT:    br label %k.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @depth_three_rotate(ptr noalias %A) {
entry:
  br label %i.header
i.header:
  %i = phi i64 [ 0, %entry ], [ %i.next, %i.latch ]
  %i.done = icmp sge i64 %i, 10
  br i1 %i.done, label %exit, label %i.body
i.body:
  br label %j.header
j.header:
  %j = phi i64 [ 0, %i.body ], [ %j.next, %j.latch ]
  %j.done = icmp sge i64 %j, 10
  br i1 %j.done, label %i.latch, label %j.body
j.body:
  br label %k.header
k.header:
  %k = phi i64 [ 0, %j.body ], [ %k.next, %k.latch ]
  %k.done = icmp sge i64 %k, 10
  br i1 %k.done, label %j.latch, label %k.body
k.body:
  br label %body
body:
  %p = getelementptr inbounds [10 x [10 x [10 x i32]]], ptr %A, i64 0, i64 %i, i64 %j, i64 %k
  %x = load i32, ptr %p
  %t = trunc i64 %k to i32
  %y = add i32 %x, %t
  store i32 %y, ptr %p
  br label %k.latch
k.latch:
  %k.next = add nsw i64 %k, 1
  br label %k.header
j.latch:
  %j.next = add nsw i64 %j, 1
  br label %j.header
i.latch:
  %i.next = add nsw i64 %i, 1
  br label %i.header
exit:
  ret void
}

