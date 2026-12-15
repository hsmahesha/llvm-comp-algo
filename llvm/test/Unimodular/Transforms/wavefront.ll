; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=wavefront -S %s | FileCheck %s

; The new outer loop, %y0, is the time t = i + j (+ k).
; Wavefront.h, section 1: the stencil, vectors (1, 0) and (0, 1). Time
; t = i + j outside; the inner loop is marked parallel.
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
; CHECK-NEXT:    br label %i.header, !llvm.loop !0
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

; Depth 3: pi = (1, 1, 1), T = [[1, 1, 1], [1, 0, 0], [0, 1, 0]]; both inner
; loops are parallel.
; CHECK-LABEL: @stencil_3d(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %y0.header
; CHECK-EMPTY:
; CHECK-NEXT:  y0.header:
; CHECK-NEXT:    %y0 = phi i64 [ 3, %entry ], [ %y0.next, %y0.latch ]
; CHECK-NEXT:    %y0.done = icmp sgt i64 %y0, 27
; CHECK-NEXT:    br i1 %y0.done, label %exit, label %i.pre
; CHECK-EMPTY:
; CHECK-NEXT:  i.pre:
; CHECK-NEXT:    %0 = add i64 %y0, -18
; CHECK-NEXT:    %i.lb = call i64 @llvm.smax.i64(i64 1, i64 %0)
; CHECK-NEXT:    %1 = add i64 %y0, -2
; CHECK-NEXT:    %i.ub = call i64 @llvm.smin.i64(i64 9, i64 %1)
; CHECK-NEXT:    br label %i.header
; CHECK-EMPTY:
; CHECK-NEXT:  i.header:
; CHECK-NEXT:    %i = phi i64 [ %i.lb, %i.pre ], [ %i.next, %i.latch ]
; CHECK-NEXT:    %i.done = icmp sgt i64 %i, %i.ub
; CHECK-NEXT:    br i1 %i.done, label %y0.latch, label %j.pre
; CHECK-EMPTY:
; CHECK-NEXT:  j.pre:
; CHECK-NEXT:    %2 = sub i64 %y0, %i
; CHECK-NEXT:    %3 = add i64 %2, -9
; CHECK-NEXT:    %j.lb = call i64 @llvm.smax.i64(i64 1, i64 %3)
; CHECK-NEXT:    %4 = sub i64 %y0, %i
; CHECK-NEXT:    %5 = add i64 %4, -1
; CHECK-NEXT:    %j.ub = call i64 @llvm.smin.i64(i64 9, i64 %5)
; CHECK-NEXT:    br label %j.header
; CHECK-EMPTY:
; CHECK-NEXT:  j.header:
; CHECK-NEXT:    %j = phi i64 [ %j.lb, %j.pre ], [ %j.next, %j.latch ]
; CHECK-NEXT:    %j.done = icmp sgt i64 %j, %j.ub
; CHECK-NEXT:    br i1 %j.done, label %i.latch, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %6 = sub i64 %y0, %i
; CHECK-NEXT:    %k = sub i64 %6, %j
; CHECK-NEXT:    %im1 = add nsw i64 %i, -1
; CHECK-NEXT:    %jm1 = add nsw i64 %j, -1
; CHECK-NEXT:    %km1 = add nsw i64 %k, -1
; CHECK-NEXT:    %a = getelementptr inbounds [10 x [10 x [10 x i32]]], ptr %A, i64 0, i64 %im1, i64 %j, i64 %k
; CHECK-NEXT:    %x = load i32, ptr %a, align 4
; CHECK-NEXT:    %b = getelementptr inbounds [10 x [10 x [10 x i32]]], ptr %A, i64 0, i64 %i, i64 %jm1, i64 %k
; CHECK-NEXT:    %y = load i32, ptr %b, align 4
; CHECK-NEXT:    %c = getelementptr inbounds [10 x [10 x [10 x i32]]], ptr %A, i64 0, i64 %i, i64 %j, i64 %km1
; CHECK-NEXT:    %z = load i32, ptr %c, align 4
; CHECK-NEXT:    %xy = add i32 %x, %y
; CHECK-NEXT:    %xyz = add i32 %xy, %z
; CHECK-NEXT:    %p = getelementptr inbounds [10 x [10 x [10 x i32]]], ptr %A, i64 0, i64 %i, i64 %j, i64 %k
; CHECK-NEXT:    store i32 %xyz, ptr %p, align 4
; CHECK-NEXT:    br label %j.latch
; CHECK-EMPTY:
; CHECK-NEXT:  j.latch:
; CHECK-NEXT:    %j.next = add i64 %j, 1
; CHECK-NEXT:    br label %j.header, !llvm.loop !2
; CHECK-EMPTY:
; CHECK-NEXT:  i.latch:
; CHECK-NEXT:    %i.next = add i64 %i, 1
; CHECK-NEXT:    br label %i.header, !llvm.loop !3
; CHECK-EMPTY:
; CHECK-NEXT:  y0.latch:
; CHECK-NEXT:    %y0.next = add i64 %y0, 1
; CHECK-NEXT:    br label %y0.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @stencil_3d(ptr noalias %A) {
entry:
  br label %i.header
i.header:
  %i = phi i64 [ 1, %entry ], [ %i.next, %i.latch ]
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
  %k = phi i64 [ 1, %j.body ], [ %k.next, %k.latch ]
  %k.done = icmp sge i64 %k, 10
  br i1 %k.done, label %j.latch, label %k.body
k.body:
  br label %body
body:
  %im1 = add nsw i64 %i, -1
  %jm1 = add nsw i64 %j, -1
  %km1 = add nsw i64 %k, -1
  %a = getelementptr inbounds [10 x [10 x [10 x i32]]], ptr %A, i64 0, i64 %im1, i64 %j, i64 %k
  %x = load i32, ptr %a
  %b = getelementptr inbounds [10 x [10 x [10 x i32]]], ptr %A, i64 0, i64 %i, i64 %jm1, i64 %k
  %y = load i32, ptr %b
  %c = getelementptr inbounds [10 x [10 x [10 x i32]]], ptr %A, i64 0, i64 %i, i64 %j, i64 %km1
  %z = load i32, ptr %c
  %xy = add i32 %x, %y
  %xyz = add i32 %xy, %z
  %p = getelementptr inbounds [10 x [10 x [10 x i32]]], ptr %A, i64 0, i64 %i, i64 %j, i64 %k
  store i32 %xyz, ptr %p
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

; Section 4: (1, -1) is carried by the outer loop; the inner loop is
; already parallel: unchanged.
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

; Section 4: no dependences: unchanged.
; CHECK-LABEL: @triangle(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %i.header
; CHECK-EMPTY:
; CHECK-NEXT:  i.header:
; CHECK-NEXT:    %i = phi i64 [ 0, %entry ], [ %i.next, %i.latch ]
; CHECK-NEXT:    %i.done = icmp sge i64 %i, %n
; CHECK-NEXT:    br i1 %i.done, label %exit, label %i.body
; CHECK-EMPTY:
; CHECK-NEXT:  i.body:
; CHECK-NEXT:    %i1 = add nsw i64 %i, 1
; CHECK-NEXT:    br label %j.header
; CHECK-EMPTY:
; CHECK-NEXT:  j.header:
; CHECK-NEXT:    %j = phi i64 [ 0, %i.body ], [ %j.next, %j.latch ]
; CHECK-NEXT:    %j.done = icmp sge i64 %j, %i1
; CHECK-NEXT:    br i1 %j.done, label %i.latch, label %j.body
; CHECK-EMPTY:
; CHECK-NEXT:  j.body:
; CHECK-NEXT:    br label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %p = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
; CHECK-NEXT:    %v = trunc i64 %i to i32
; CHECK-NEXT:    %w = trunc i64 %j to i32
; CHECK-NEXT:    %vw = mul i32 %v, %w
; CHECK-NEXT:    store i32 %vw, ptr %p, align 4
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

; Section 2: (0, 1) and (1, -1): pi = (1, 1) gives pi . (1, -1) = 0, two
; points of one diagonal would depend on each other: unchanged.
; CHECK-LABEL: @no_time_vector(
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
; CHECK-NEXT:    %j = phi i64 [ 1, %i.body ], [ %j.next, %j.latch ]
; CHECK-NEXT:    %j.done = icmp sge i64 %j, 98
; CHECK-NEXT:    br i1 %j.done, label %i.latch, label %j.body
; CHECK-EMPTY:
; CHECK-NEXT:  j.body:
; CHECK-NEXT:    br label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %im1 = add nsw i64 %i, -1
; CHECK-NEXT:    %jm1 = add nsw i64 %j, -1
; CHECK-NEXT:    %jp1 = add nsw i64 %j, 1
; CHECK-NEXT:    %l = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %jm1
; CHECK-NEXT:    %x = load i32, ptr %l, align 4
; CHECK-NEXT:    %u = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %im1, i64 %jp1
; CHECK-NEXT:    %y = load i32, ptr %u, align 4
; CHECK-NEXT:    %s = add i32 %x, %y
; CHECK-NEXT:    %p = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
; CHECK-NEXT:    store i32 %s, ptr %p, align 4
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
define void @no_time_vector(ptr noalias %A) {
entry:
  br label %i.header
i.header:
  %i = phi i64 [ 1, %entry ], [ %i.next, %i.latch ]
  %i.done = icmp sge i64 %i, 99
  br i1 %i.done, label %exit, label %i.body
i.body:
  br label %j.header
j.header:
  %j = phi i64 [ 1, %i.body ], [ %j.next, %j.latch ]
  %j.done = icmp sge i64 %j, 98
  br i1 %j.done, label %i.latch, label %j.body
j.body:
  br label %body
body:
  %im1 = add nsw i64 %i, -1
  %jm1 = add nsw i64 %j, -1
  %jp1 = add nsw i64 %j, 1
  %l = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %jm1
  %x = load i32, ptr %l
  %u = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %im1, i64 %jp1
  %y = load i32, ptr %u
  %s = add i32 %x, %y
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


