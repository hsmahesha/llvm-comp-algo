; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='unimodular-transform<1 1;1 0>' \
; RUN:   -S %s | FileCheck %s

; Skew then interchange in one matrix, [[1, 1], [1, 0]]: T (1, -1) = (0, 1),
; legal although interchange alone is not. The new outer loop is the
; wavefront i + j.
; CHECK-LABEL: @interchange_blocker(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %y0.header
; CHECK-EMPTY:
; CHECK-NEXT:  y0.header:
; CHECK-NEXT:    %y0 = phi i64 [ 1, %entry ], [ %y0.next, %y0.latch ]
; CHECK-NEXT:    %y0.done = icmp sgt i64 %y0, 196
; CHECK-NEXT:    br i1 %y0.done, label %exit, label %i.pre
; CHECK-EMPTY:
; CHECK-NEXT:  i.pre:
; CHECK-NEXT:    %0 = add i64 %y0, -98
; CHECK-NEXT:    %i.lb = call i64 @llvm.smax.i64(i64 1, i64 %0)
; CHECK-NEXT:    %i.ub = call i64 @llvm.smin.i64(i64 98, i64 %y0)
; CHECK-NEXT:    br label %i.header
; CHECK-EMPTY:
; CHECK-NEXT:  i.header:
; CHECK-NEXT:    %i = phi i64 [ %i.lb, %i.pre ], [ %i.next, %i.latch ]
; CHECK-NEXT:    %i.done = icmp sgt i64 %i, %i.ub
; CHECK-NEXT:    br i1 %i.done, label %y0.latch, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %j = sub i64 %y0, %i
; CHECK-NEXT:    %im1 = add nsw i64 %i, -1
; CHECK-NEXT:    %jp1 = add nsw i64 %j, 1
; CHECK-NEXT:    %src = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %im1, i64 %jp1
; CHECK-NEXT:    %x = load i32, ptr %src, align 4
; CHECK-NEXT:    %x1 = add i32 %x, 1
; CHECK-NEXT:    %dst = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
; CHECK-NEXT:    store i32 %x1, ptr %dst, align 4
; CHECK-NEXT:    br label %i.latch
; CHECK-EMPTY:
; CHECK-NEXT:  i.latch:
; CHECK-NEXT:    %i.next = add i64 %i, 1
; CHECK-NEXT:    br label %i.header
; CHECK-EMPTY:
; CHECK-NEXT:  y0.latch:
; CHECK-NEXT:    %y0.next = add i64 %y0, 1
; CHECK-NEXT:    br label %y0.header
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

; The stencil (1, 0), (0, 1): T d = (1, 1) and (1, 0).
; CHECK-LABEL: @stencil(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %y0.header
; CHECK-EMPTY:
; CHECK-NEXT:  y0.header:
; CHECK-NEXT:    %y0 = phi i64 [ 2, %entry ], [ %y0.next, %y0.latch ]
; CHECK-NEXT:    %y0.done = icmp sgt i64 %y0, 198
; CHECK-NEXT:    br i1 %y0.done, label %exit, label %i.pre
; CHECK-EMPTY:
; CHECK-NEXT:  i.pre:
; CHECK-NEXT:    %0 = add i64 %y0, -99
; CHECK-NEXT:    %i.lb = call i64 @llvm.smax.i64(i64 1, i64 %0)
; CHECK-NEXT:    %1 = add i64 %y0, -1
; CHECK-NEXT:    %i.ub = call i64 @llvm.smin.i64(i64 99, i64 %1)
; CHECK-NEXT:    br label %i.header
; CHECK-EMPTY:
; CHECK-NEXT:  i.header:
; CHECK-NEXT:    %i = phi i64 [ %i.lb, %i.pre ], [ %i.next, %i.latch ]
; CHECK-NEXT:    %i.done = icmp sgt i64 %i, %i.ub
; CHECK-NEXT:    br i1 %i.done, label %y0.latch, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %j = sub i64 %y0, %i
; CHECK-NEXT:    %im1 = add nsw i64 %i, -1
; CHECK-NEXT:    %jm1 = add nsw i64 %j, -1
; CHECK-NEXT:    %up = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %im1, i64 %j
; CHECK-NEXT:    %u = load i32, ptr %up, align 4
; CHECK-NEXT:    %left = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %jm1
; CHECK-NEXT:    %l = load i32, ptr %left, align 4
; CHECK-NEXT:    %s = add i32 %u, %l
; CHECK-NEXT:    %p = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
; CHECK-NEXT:    store i32 %s, ptr %p, align 4
; CHECK-NEXT:    br label %i.latch
; CHECK-EMPTY:
; CHECK-NEXT:  i.latch:
; CHECK-NEXT:    %i.next = add i64 %i, 1
; CHECK-NEXT:    br label %i.header
; CHECK-EMPTY:
; CHECK-NEXT:  y0.latch:
; CHECK-NEXT:    %y0.next = add i64 %y0, 1
; CHECK-NEXT:    br label %y0.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @stencil(ptr noalias %A) {
entry:
  br label %i.header
i.header:
  %i = phi i64 [ 1, %entry ], [ %i.next, %i.latch ]
  %i.done = icmp sge i64 %i, 100
  br i1 %i.done, label %exit, label %i.body
i.body:
  br label %j.header
j.header:
  %j = phi i64 [ 1, %i.body ], [ %j.next, %j.latch ]
  %j.done = icmp sge i64 %j, 100
  br i1 %j.done, label %i.latch, label %j.body
j.body:
  br label %body
body:
  %im1 = add nsw i64 %i, -1
  %jm1 = add nsw i64 %j, -1
  %up = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %im1, i64 %j
  %u = load i32, ptr %up
  %left = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %jm1
  %l = load i32, ptr %left
  %s = add i32 %u, %l
  %p = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
  store i32 %s, ptr %p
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

