; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=vectorize-loops \
; RUN:   -S %s | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT. In builds with
; assertions enabled, the pass verifies the IR it produces; run with
; -debug-only=vectorize-loops to see why a loop is not vectorized.

; LoopVectorizer.h, sections 1, 3 and 5: A[i] = B[i] + 1 for i < n. The
; vector loop runs while lane 3 (i + 3) is still below n; the original
; loop finishes the rest, starting at the vector IV.
; CHECK-LABEL: @add_one(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %vector.header
; CHECK-EMPTY:
; CHECK-NEXT:  vector.header:
; CHECK-NEXT:    %l.i.vec.iv = phi i64 [ 0, %l.ph ], [ %l.i.vec.iv.next, %vector.body ]
; CHECK-NEXT:    %l.i.last = add i64 %l.i.vec.iv, 3
; CHECK-NEXT:    %vec.done = icmp uge i64 %l.i.last, %n
; CHECK-NEXT:    br i1 %vec.done, label %middle, label %vector.body
; CHECK-EMPTY:
; CHECK-NEXT:  vector.body:
; CHECK-NEXT:    %b.i1 = getelementptr inbounds i32, ptr %B, i64 %l.i.vec.iv
; CHECK-NEXT:    %x.vec = load <4 x i32>, ptr %b.i1, align 4
; CHECK-NEXT:    %x1.vec = add nsw <4 x i32> %x.vec, splat (i32 1)
; CHECK-NEXT:    %a.i2 = getelementptr inbounds i32, ptr %A, i64 %l.i.vec.iv
; CHECK-NEXT:    store <4 x i32> %x1.vec, ptr %a.i2, align 4
; CHECK-NEXT:    %l.i.vec.iv.next = add i64 %l.i.vec.iv, 4
; CHECK-NEXT:    br label %vector.header
; CHECK-EMPTY:
; CHECK-NEXT:  middle:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ %l.i.vec.iv, %middle ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, %n
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
; CHECK-NEXT:    %x = load i32, ptr %b.i, align 4
; CHECK-NEXT:    %x1 = add nsw i32 %x, 1
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    store i32 %x1, ptr %a.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @add_one(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, %n
  br i1 %l.done, label %exit, label %l.body
l.body:
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  %x = load i32, ptr %b.i
  %x1 = add nsw i32 %x, 1
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 %x1, ptr %a.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 3: the IV as a value: A[i] = 3 * i becomes <i, i+1, i+2, i+3>,
; truncated and multiplied lane by lane.
; CHECK-LABEL: @iv_value(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %vector.header
; CHECK-EMPTY:
; CHECK-NEXT:  vector.header:
; CHECK-NEXT:    %l.i.vec.iv = phi i64 [ 0, %l.ph ], [ %l.i.vec.iv.next, %vector.body ]
; CHECK-NEXT:    %l.i.last = add i64 %l.i.vec.iv, 3
; CHECK-NEXT:    %vec.done = icmp uge i64 %l.i.last, %n
; CHECK-NEXT:    br i1 %vec.done, label %middle, label %vector.body
; CHECK-EMPTY:
; CHECK-NEXT:  vector.body:
; CHECK-NEXT:    %.splatinsert = insertelement <4 x i64> poison, i64 %l.i.vec.iv, i64 0
; CHECK-NEXT:    %.splat = shufflevector <4 x i64> %.splatinsert, <4 x i64> poison, <4 x i32> zeroinitializer
; CHECK-NEXT:    %l.i.vec = add <4 x i64> %.splat, <i64 0, i64 1, i64 2, i64 3>
; CHECK-NEXT:    %t.vec = trunc <4 x i64> %l.i.vec to <4 x i32>
; CHECK-NEXT:    %v.vec = mul <4 x i32> %t.vec, splat (i32 3)
; CHECK-NEXT:    %a.i1 = getelementptr inbounds i32, ptr %A, i64 %l.i.vec.iv
; CHECK-NEXT:    store <4 x i32> %v.vec, ptr %a.i1, align 4
; CHECK-NEXT:    %l.i.vec.iv.next = add i64 %l.i.vec.iv, 4
; CHECK-NEXT:    br label %vector.header
; CHECK-EMPTY:
; CHECK-NEXT:  middle:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ %l.i.vec.iv, %middle ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, %n
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %t = trunc i64 %l.i to i32
; CHECK-NEXT:    %v = mul i32 %t, 3
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    store i32 %v, ptr %a.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @iv_value(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, %n
  br i1 %l.done, label %exit, label %l.body
l.body:
  %t = trunc i64 %l.i to i32
  %v = mul i32 %t, 3
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 %v, ptr %a.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 3: A[i] = B[i] * C[0]. C[0] is uniform: one scalar load,
; splat.
; CHECK-LABEL: @uniform_load(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %vector.header
; CHECK-EMPTY:
; CHECK-NEXT:  vector.header:
; CHECK-NEXT:    %l.i.vec.iv = phi i64 [ 0, %l.ph ], [ %l.i.vec.iv.next, %vector.body ]
; CHECK-NEXT:    %l.i.last = add i64 %l.i.vec.iv, 3
; CHECK-NEXT:    %vec.done = icmp uge i64 %l.i.last, %n
; CHECK-NEXT:    br i1 %vec.done, label %middle, label %vector.body
; CHECK-EMPTY:
; CHECK-NEXT:  vector.body:
; CHECK-NEXT:    %c1 = load i32, ptr %C, align 4
; CHECK-NEXT:    %b.i2 = getelementptr inbounds i32, ptr %B, i64 %l.i.vec.iv
; CHECK-NEXT:    %x.vec = load <4 x i32>, ptr %b.i2, align 4
; CHECK-NEXT:    %.splatinsert = insertelement <4 x i32> poison, i32 %c1, i64 0
; CHECK-NEXT:    %.splat = shufflevector <4 x i32> %.splatinsert, <4 x i32> poison, <4 x i32> zeroinitializer
; CHECK-NEXT:    %m.vec = mul <4 x i32> %x.vec, %.splat
; CHECK-NEXT:    %a.i3 = getelementptr inbounds i32, ptr %A, i64 %l.i.vec.iv
; CHECK-NEXT:    store <4 x i32> %m.vec, ptr %a.i3, align 4
; CHECK-NEXT:    %l.i.vec.iv.next = add i64 %l.i.vec.iv, 4
; CHECK-NEXT:    br label %vector.header
; CHECK-EMPTY:
; CHECK-NEXT:  middle:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ %l.i.vec.iv, %middle ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, %n
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %c = load i32, ptr %C, align 4
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
; CHECK-NEXT:    %x = load i32, ptr %b.i, align 4
; CHECK-NEXT:    %m = mul i32 %x, %c
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    store i32 %m, ptr %a.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @uniform_load(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, %n
  br i1 %l.done, label %exit, label %l.body
l.body:
  %c = load i32, ptr %C
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  %x = load i32, ptr %b.i
  %m = mul i32 %x, %c
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 %m, ptr %a.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 2: A[i + 4] = A[i] + 1. Backward (the load comes first), but
; the distance is 4: lanes never meet within one vector iteration.
; CHECK-LABEL: @distance_four(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %vector.header
; CHECK-EMPTY:
; CHECK-NEXT:  vector.header:
; CHECK-NEXT:    %l.i.vec.iv = phi i64 [ 0, %l.ph ], [ %l.i.vec.iv.next, %vector.body ]
; CHECK-NEXT:    %l.i.last = add i64 %l.i.vec.iv, 3
; CHECK-NEXT:    %vec.done = icmp uge i64 %l.i.last, %n
; CHECK-NEXT:    br i1 %vec.done, label %middle, label %vector.body
; CHECK-EMPTY:
; CHECK-NEXT:  vector.body:
; CHECK-NEXT:    %a.i1 = getelementptr inbounds i32, ptr %A, i64 %l.i.vec.iv
; CHECK-NEXT:    %x.vec = load <4 x i32>, ptr %a.i1, align 4
; CHECK-NEXT:    %x1.vec = add <4 x i32> %x.vec, splat (i32 1)
; CHECK-NEXT:    %i42 = add nuw nsw i64 %l.i.vec.iv, 4
; CHECK-NEXT:    %a.i43 = getelementptr inbounds i32, ptr %A, i64 %i42
; CHECK-NEXT:    store <4 x i32> %x1.vec, ptr %a.i43, align 4
; CHECK-NEXT:    %l.i.vec.iv.next = add i64 %l.i.vec.iv, 4
; CHECK-NEXT:    br label %vector.header
; CHECK-EMPTY:
; CHECK-NEXT:  middle:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ %l.i.vec.iv, %middle ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, %n
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    %x = load i32, ptr %a.i, align 4
; CHECK-NEXT:    %x1 = add i32 %x, 1
; CHECK-NEXT:    %i4 = add nuw nsw i64 %l.i, 4
; CHECK-NEXT:    %a.i4 = getelementptr inbounds i32, ptr %A, i64 %i4
; CHECK-NEXT:    store i32 %x1, ptr %a.i4, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @distance_four(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, %n
  br i1 %l.done, label %exit, label %l.body
l.body:
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  %x = load i32, ptr %a.i
  %x1 = add i32 %x, 1
  %i4 = add nuw nsw i64 %l.i, 4
  %a.i4 = getelementptr inbounds i32, ptr %A, i64 %i4
  store i32 %x1, ptr %a.i4
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 2, lexically forward: A[i + 1] = B[i]; C[i] = A[i]. Distance 1,
; but the store comes first in the body: legal.
; CHECK-LABEL: @lexically_forward(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %vector.header
; CHECK-EMPTY:
; CHECK-NEXT:  vector.header:
; CHECK-NEXT:    %l.i.vec.iv = phi i64 [ 0, %l.ph ], [ %l.i.vec.iv.next, %vector.body ]
; CHECK-NEXT:    %l.i.last = add i64 %l.i.vec.iv, 3
; CHECK-NEXT:    %vec.done = icmp uge i64 %l.i.last, %n
; CHECK-NEXT:    br i1 %vec.done, label %middle, label %vector.body
; CHECK-EMPTY:
; CHECK-NEXT:  vector.body:
; CHECK-NEXT:    %b.i1 = getelementptr inbounds i32, ptr %B, i64 %l.i.vec.iv
; CHECK-NEXT:    %x.vec = load <4 x i32>, ptr %b.i1, align 4
; CHECK-NEXT:    %i12 = add nuw nsw i64 %l.i.vec.iv, 1
; CHECK-NEXT:    %a.i13 = getelementptr inbounds i32, ptr %A, i64 %i12
; CHECK-NEXT:    store <4 x i32> %x.vec, ptr %a.i13, align 4
; CHECK-NEXT:    %a.i4 = getelementptr inbounds i32, ptr %A, i64 %l.i.vec.iv
; CHECK-NEXT:    %y.vec = load <4 x i32>, ptr %a.i4, align 4
; CHECK-NEXT:    %c.i5 = getelementptr inbounds i32, ptr %C, i64 %l.i.vec.iv
; CHECK-NEXT:    store <4 x i32> %y.vec, ptr %c.i5, align 4
; CHECK-NEXT:    %l.i.vec.iv.next = add i64 %l.i.vec.iv, 4
; CHECK-NEXT:    br label %vector.header
; CHECK-EMPTY:
; CHECK-NEXT:  middle:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ %l.i.vec.iv, %middle ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, %n
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
; CHECK-NEXT:    %x = load i32, ptr %b.i, align 4
; CHECK-NEXT:    %i1 = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    %a.i1 = getelementptr inbounds i32, ptr %A, i64 %i1
; CHECK-NEXT:    store i32 %x, ptr %a.i1, align 4
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    %y = load i32, ptr %a.i, align 4
; CHECK-NEXT:    %c.i = getelementptr inbounds i32, ptr %C, i64 %l.i
; CHECK-NEXT:    store i32 %y, ptr %c.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @lexically_forward(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, %n
  br i1 %l.done, label %exit, label %l.body
l.body:
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  %x = load i32, ptr %b.i
  %i1 = add nuw nsw i64 %l.i, 1
  %a.i1 = getelementptr inbounds i32, ptr %A, i64 %i1
  store i32 %x, ptr %a.i1
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  %y = load i32, ptr %a.i
  %c.i = getelementptr inbounds i32, ptr %C, i64 %l.i
  store i32 %y, ptr %c.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 2: A[i + 1] = A[i] + 1. Backward with distance 1: lane 1
; would read A[i + 1] before lane 0 writes it. Not vectorized.
; CHECK-LABEL: @backward(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, %n
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    %x = load i32, ptr %a.i, align 4
; CHECK-NEXT:    %x1 = add i32 %x, 1
; CHECK-NEXT:    %i1 = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    %a.i1 = getelementptr inbounds i32, ptr %A, i64 %i1
; CHECK-NEXT:    store i32 %x1, ptr %a.i1, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @backward(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, %n
  br i1 %l.done, label %exit, label %l.body
l.body:
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  %x = load i32, ptr %a.i
  %x1 = add i32 %x, 1
  %i1 = add nuw nsw i64 %l.i, 1
  %a.i1 = getelementptr inbounds i32, ptr %A, i64 %i1
  store i32 %x1, ptr %a.i1
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 4: s = sum of B[i] for i < n (signed), returned. A vector of
; partial sums starts at <s0, 0, 0, 0>, is added up after the vector loop,
; and starts the scalar loop's s.
; CHECK-LABEL: @sum(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %vector.header
; CHECK-EMPTY:
; CHECK-NEXT:  vector.header:
; CHECK-NEXT:    %l.i.vec.iv = phi i64 [ 0, %l.ph ], [ %l.i.vec.iv.next, %vector.body ]
; CHECK-NEXT:    %s.vec = phi <4 x i32> [ <i32 7, i32 0, i32 0, i32 0>, %l.ph ], [ %s.next.vec, %vector.body ]
; CHECK-NEXT:    %l.i.last = add i64 %l.i.vec.iv, 3
; CHECK-NEXT:    %vec.done = icmp sge i64 %l.i.last, %n
; CHECK-NEXT:    br i1 %vec.done, label %middle, label %vector.body
; CHECK-EMPTY:
; CHECK-NEXT:  vector.body:
; CHECK-NEXT:    %b.i1 = getelementptr inbounds i32, ptr %B, i64 %l.i.vec.iv
; CHECK-NEXT:    %x.vec = load <4 x i32>, ptr %b.i1, align 4
; CHECK-NEXT:    %s.next.vec = add <4 x i32> %s.vec, %x.vec
; CHECK-NEXT:    %l.i.vec.iv.next = add i64 %l.i.vec.iv, 4
; CHECK-NEXT:    br label %vector.header
; CHECK-EMPTY:
; CHECK-NEXT:  middle:
; CHECK-NEXT:    %s.sum = call i32 @llvm.vector.reduce.add.v4i32(<4 x i32> %s.vec)
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ %l.i.vec.iv, %middle ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %s = phi i32 [ %s.sum, %middle ], [ %s.next, %l.body ]
; CHECK-NEXT:    %l.more = icmp slt i64 %l.i, %n
; CHECK-NEXT:    br i1 %l.more, label %l.body, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
; CHECK-NEXT:    %x = load i32, ptr %b.i, align 4
; CHECK-NEXT:    %s.next = add i32 %s, %x
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %s
; CHECK-NEXT:  }
define i32 @sum(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %s = phi i32 [ 7, %l.ph ], [ %s.next, %l.body ]
  %l.more = icmp slt i64 %l.i, %n
  br i1 %l.more, label %l.body, label %exit
l.body:
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  %x = load i32, ptr %b.i
  %s.next = add i32 %s, %x
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret i32 %s
}

; Section 4: a prefix sum stores every partial sum: a scan, not a
; reduction. Not vectorized.
; CHECK-LABEL: @prefix_sum(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %s = phi i32 [ 0, %l.ph ], [ %s.next, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, %n
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
; CHECK-NEXT:    %x = load i32, ptr %b.i, align 4
; CHECK-NEXT:    %s.next = add i32 %s, %x
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    store i32 %s.next, ptr %a.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @prefix_sum(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %s = phi i32 [ 0, %l.ph ], [ %s.next, %l.body ]
  %l.done = icmp eq i64 %l.i, %n
  br i1 %l.done, label %exit, label %l.body
l.body:
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  %x = load i32, ptr %b.i
  %s.next = add i32 %s, %x
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 %s.next, ptr %a.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 2: %A and %B may overlap: a confused dependence. Not vectorized
; (LLVM would check the ranges at run time).
; CHECK-LABEL: @aliasing(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, %n
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
; CHECK-NEXT:    %x = load i32, ptr %b.i, align 4
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    store i32 %x, ptr %a.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @aliasing(ptr %A, ptr %B, ptr noalias %C, i64 %n) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, %n
  br i1 %l.done, label %exit, label %l.body
l.body:
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  %x = load i32, ptr %b.i
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 %x, ptr %a.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}
