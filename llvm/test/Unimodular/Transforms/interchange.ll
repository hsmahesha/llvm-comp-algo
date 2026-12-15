; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='unimodular-transform<0 1;1 0>' \
; RUN:   -S %s | FileCheck %s
; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='unimodular-transform<2 0;0 1>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s --check-prefix=DET

; IntMatrix.h, section 2: det 2 would skip every other point.
; DET: unimodular-transform: the matrix is not unimodular (det 2)

; Interchange as a matrix, on a triangle: j <= i becomes, with j outside,
; i from j to n - 1 (Fourier-Motzkin on the swapped constraints).
; CHECK-LABEL: @triangle(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %j.ub = add i64 %n, -1
; CHECK-NEXT:    br label %j.header
; CHECK-EMPTY:
; CHECK-NEXT:  j.header:
; CHECK-NEXT:    %j = phi i64 [ 0, %entry ], [ %j.next, %j.latch ]
; CHECK-NEXT:    %j.done = icmp sgt i64 %j, %j.ub
; CHECK-NEXT:    br i1 %j.done, label %exit, label %i.pre
; CHECK-EMPTY:
; CHECK-NEXT:  i.pre:
; CHECK-NEXT:    %i.lb = call i64 @llvm.smax.i64(i64 0, i64 %j)
; CHECK-NEXT:    %i.ub = add i64 %n, -1
; CHECK-NEXT:    br label %i.header
; CHECK-EMPTY:
; CHECK-NEXT:  i.header:
; CHECK-NEXT:    %i = phi i64 [ %i.lb, %i.pre ], [ %i.next, %i.latch ]
; CHECK-NEXT:    %i.done = icmp sgt i64 %i, %i.ub
; CHECK-NEXT:    br i1 %i.done, label %j.latch, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %p = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
; CHECK-NEXT:    %v = trunc i64 %i to i32
; CHECK-NEXT:    %w = trunc i64 %j to i32
; CHECK-NEXT:    %vw = mul i32 %v, %w
; CHECK-NEXT:    store i32 %vw, ptr %p, align 4
; CHECK-NEXT:    br label %i.latch
; CHECK-EMPTY:
; CHECK-NEXT:  i.latch:
; CHECK-NEXT:    %i.next = add i64 %i, 1
; CHECK-NEXT:    br label %i.header
; CHECK-EMPTY:
; CHECK-NEXT:  j.latch:
; CHECK-NEXT:    %j.next = add i64 %j, 1
; CHECK-NEXT:    br label %j.header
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


; Plain interchange of (1, -1) would make it (-1, 1): refused, unchanged.
; CHECK-LABEL: @interchange_blocker(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %i.header
; CHECK-EMPTY:
; CHECK-NEXT:  i.header:
; CHECK-NEXT:    %i = phi i64 [ 1, %entry ], [ %i.next, %i.latch ]
; CHECK-NEXT:    %i.done = icmp sge i64 %i, 99
; CHECK-NEXT:    br i1 %i.done, label %exit, label %i.body
; CHECK-EMPTY:
; CHECK-NEXT:  i.body:
; CHECK-NEXT:    br label %j.header
; CHECK-EMPTY:
; CHECK-NEXT:  j.header:
; CHECK-NEXT:    %j = phi i64 [ 0, %i.body ], [ %j.next, %j.latch ]
; CHECK-NEXT:    %j.done = icmp sge i64 %j, 99
; CHECK-NEXT:    br i1 %j.done, label %i.latch, label %j.body
; CHECK-EMPTY:
; CHECK-NEXT:  j.body:
; CHECK-NEXT:    br label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %im1 = add nsw i64 %i, -1
; CHECK-NEXT:    %jp1 = add nsw i64 %j, 1
; CHECK-NEXT:    %src = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %im1, i64 %jp1
; CHECK-NEXT:    %x = load i32, ptr %src, align 4
; CHECK-NEXT:    %x1 = add i32 %x, 1
; CHECK-NEXT:    %dst = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
; CHECK-NEXT:    store i32 %x1, ptr %dst, align 4
; CHECK-NEXT:    br label %j.latch
; CHECK-EMPTY:
; CHECK-NEXT:  j.latch:
; CHECK-NEXT:    %j.next = add nsw i64 %j, 1
; CHECK-NEXT:    br label %j.header
; CHECK-EMPTY:
; CHECK-NEXT:  i.latch:
; CHECK-NEXT:    %i.next = add nsw i64 %i, 1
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

