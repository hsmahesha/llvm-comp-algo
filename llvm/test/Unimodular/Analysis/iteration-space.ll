; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<iteration-space>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; IterationSpace.h, sections 1 and 3: a rectangle with symbolic bounds.
; The bounds come back as written; what is left after eliminating both IVs
; says when the nest runs at all.
; CHECK-LABEL: Iteration spaces for function 'rectangle':
; CHECK-NEXT:  nest %i.header %j.header:
; CHECK-NEXT:  constraints:
; CHECK-NEXT:  %i >= 0
; CHECK-NEXT:  %i <= %n - 1
; CHECK-NEXT:  %j >= 0
; CHECK-NEXT:  %j <= %m - 1
; CHECK-NEXT:  bounds (Fourier-Motzkin):
; CHECK-NEXT:  %i from 0 to %n - 1
; CHECK-NEXT:  %j from 0 to %m - 1
; CHECK-NEXT:  runs only if %m >= 1
; CHECK-NEXT:  runs only if %n >= 1
; CHECK-NEXT:  dependence vectors: none
define void @rectangle(ptr noalias %A, i64 %n, i64 %m) {
entry:
  br label %i.header
i.header:
  %i = phi i64 [ 0, %entry ], [ %i.next, %i.latch ]
  %i.done = icmp sge i64 %i, %n
  br i1 %i.done, label %exit, label %i.body
i.body:
  br label %j.header
j.header:
  %j = phi i64 [ 0, %i.body ], [ %j.next, %j.latch ]
  %j.done = icmp sge i64 %j, %m
  br i1 %j.done, label %i.latch, label %j.body
j.body:
  br label %body
body:
  %p = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
  store i32 0, ptr %p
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

; Section 3: a triangle, j <= i. Eliminating j pairs j >= 0 with j <= i
; and gives i >= 0.
; CHECK-LABEL: Iteration spaces for function 'triangle':
; CHECK-NEXT:  nest %i.header %j.header:
; CHECK-NEXT:  constraints:
; CHECK-NEXT:  %i >= 0
; CHECK-NEXT:  %i <= %n - 1
; CHECK-NEXT:  %j >= 0
; CHECK-NEXT:  %j <= %i
; CHECK-NEXT:  bounds (Fourier-Motzkin):
; CHECK-NEXT:  %i from 0 to %n - 1
; CHECK-NEXT:  %j from 0 to %i
; CHECK-NEXT:  runs only if %n >= 1
; CHECK-NEXT:  dependence vectors: none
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
  store i32 0, ptr %p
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

; Section 2: j starts at i: an upper triangle, i <= j <= n - 1. (The
; vector (0, <) is layer 7 being imprecise: in iteration numbers j is
; k_i + k_j, a subscript in two loops that only the GCD test sees.)
; CHECK-LABEL: Iteration spaces for function 'upper_triangle':
; CHECK-NEXT:  nest %i.header %j.header:
; CHECK-NEXT:  constraints:
; CHECK-NEXT:  %i >= 0
; CHECK-NEXT:  %i <= %n - 1
; CHECK-NEXT:  %i <= %j
; CHECK-NEXT:  %j <= %n - 1
; CHECK-NEXT:  bounds (Fourier-Motzkin):
; CHECK-NEXT:  %i from 0 to %n - 1
; CHECK-NEXT:  %j from %i to %n - 1
; CHECK-NEXT:  runs only if %n >= 1
; CHECK-NEXT:  dependence vectors: (0, <)
define void @upper_triangle(ptr noalias %A, i64 %n) {
entry:
  br label %i.header
i.header:
  %i = phi i64 [ 0, %entry ], [ %i.next, %i.latch ]
  %i.done = icmp sge i64 %i, %n
  br i1 %i.done, label %exit, label %i.body
i.body:
  br label %j.header
j.header:
  %j = phi i64 [ %i, %i.body ], [ %j.next, %j.latch ]
  %j.done = icmp sge i64 %j, %n
  br i1 %j.done, label %i.latch, label %j.body
j.body:
  br label %body
body:
  %p = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
  store i32 0, ptr %p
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

; Section 4: A[i][j] = A[i - 1][j] + A[i][j - 1], from 1: the stencil with
; dependence vectors (1, 0) and (0, 1).
; CHECK-LABEL: Iteration spaces for function 'stencil':
; CHECK-NEXT:  nest %i.header %j.header:
; CHECK-NEXT:  constraints:
; CHECK-NEXT:  %i >= 1
; CHECK-NEXT:  %i <= 99
; CHECK-NEXT:  %j >= 1
; CHECK-NEXT:  %j <= 99
; CHECK-NEXT:  bounds (Fourier-Motzkin):
; CHECK-NEXT:  %i from 1 to 99
; CHECK-NEXT:  %j from 1 to 99
; CHECK-NEXT:  dependence vectors: (1, 0) (0, 1)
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

; Section 4: A[i][j] = A[i - 1][j + 1]: vector (1, -1), the one that
; blocked interchange in layer 7.
; CHECK-LABEL: Iteration spaces for function 'interchange_blocker':
; CHECK-NEXT:  nest %i.header %j.header:
; CHECK-NEXT:  constraints:
; CHECK-NEXT:  %i >= 1
; CHECK-NEXT:  %i <= 98
; CHECK-NEXT:  %j >= 0
; CHECK-NEXT:  %j <= 98
; CHECK-NEXT:  bounds (Fourier-Motzkin):
; CHECK-NEXT:  %i from 1 to 98
; CHECK-NEXT:  %j from 0 to 98
; CHECK-NEXT:  dependence vectors: (1, -1)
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
  %dst = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
  store i32 %x, ptr %dst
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

; Depth 3: A[i][j][k] = A[i][j - 1][k + 1], vector (0, 1, -1).
; CHECK-LABEL: Iteration spaces for function 'depth_three':
; CHECK-NEXT:  nest %i.header %j.header %k.header:
; CHECK-NEXT:  constraints:
; CHECK-NEXT:  %i >= 0
; CHECK-NEXT:  %i <= 9
; CHECK-NEXT:  %j >= 1
; CHECK-NEXT:  %j <= 9
; CHECK-NEXT:  %k >= 0
; CHECK-NEXT:  %k <= 8
; CHECK-NEXT:  bounds (Fourier-Motzkin):
; CHECK-NEXT:  %i from 0 to 9
; CHECK-NEXT:  %j from 1 to 9
; CHECK-NEXT:  %k from 0 to 8
; CHECK-NEXT:  dependence vectors: (0, 1, -1)
define void @depth_three(ptr noalias %A) {
entry:
  br label %i.header
i.header:
  %i = phi i64 [ 0, %entry ], [ %i.next, %i.latch ]
  %i.done = icmp sge i64 %i, 10
  br i1 %i.done, label %exit, label %i.body
i.body:
  br label %j.header
j.header:
  %j = phi i64 [ 1, %i.body ], [ %j.next, %j.latch ]
  %j.done = icmp sge i64 %j, 10
  br i1 %j.done, label %i.latch, label %j.body
j.body:
  br label %k.header
k.header:
  %k = phi i64 [ 0, %j.body ], [ %k.next, %k.latch ]
  %k.done = icmp sge i64 %k, 9
  br i1 %k.done, label %j.latch, label %k.body
k.body:
  br label %body
body:
  %jm1 = add nsw i64 %j, -1
  %kp1 = add nsw i64 %k, 1
  %src = getelementptr inbounds [10 x [10 x [10 x i32]]], ptr %A, i64 0, i64 %i, i64 %jm1, i64 %kp1
  %x = load i32, ptr %src
  %dst = getelementptr inbounds [10 x [10 x [10 x i32]]], ptr %A, i64 0, i64 %i, i64 %j, i64 %k
  store i32 %x, ptr %dst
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

; Section 5: an inner loop counting by 2 is not handled.
; CHECK-LABEL: Iteration spaces for function 'step_two':
; CHECK-NEXT:  loop %j.header: not an affine nest: %j.header: no trip count with the exit test in the header
define void @step_two(ptr noalias %A) {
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
  br label %body
body:
  %p = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
  store i32 0, ptr %p
  br label %j.latch
j.latch:
  %j.next = add nsw i64 %j, 2
  br label %j.header
i.latch:
  %i.next = add nsw i64 %i, 1
  br label %i.header
exit:
  ret void
}
