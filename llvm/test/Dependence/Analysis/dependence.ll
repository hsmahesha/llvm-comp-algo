; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<dependence>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; In builds with assertions enabled, every distance is also checked against
; LLVM's DependenceAnalysis when that finds a constant distance too.

; Dependences.h, section 2: A[i + 1] = A[i]. The store on iteration k
; writes what the load reads on iteration k + 1: a flow dependence with
; distance 1, carried by the loop.
; CHECK-LABEL: Dependences for function 'flow':
; CHECK-NEXT:  flow: store %a.i1 -> load %a.i  (1)  carried by %loop
define void @flow(ptr %A) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %done = icmp eq i64 %i, 100
  br i1 %done, label %exit, label %body
body:
  %a.i = getelementptr inbounds i32, ptr %A, i64 %i
  %x = load i32, ptr %a.i
  %i1 = add nuw nsw i64 %i, 1
  %a.i1 = getelementptr inbounds i32, ptr %A, i64 %i1
  store i32 %x, ptr %a.i1
  %i.next = add nuw nsw i64 %i, 1
  br label %loop
exit:
  ret void
}

; Section 1: A[i] = A[i + 1]. The load reads A[k + 1] before iteration
; k + 1 overwrites it: an anti dependence, distance 1.
; CHECK-LABEL: Dependences for function 'anti':
; CHECK-NEXT:  anti: load %a.i1 -> store %a.i  (1)  carried by %loop
define void @anti(ptr %A) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %done = icmp eq i64 %i, 100
  br i1 %done, label %exit, label %body
body:
  %i1 = add nuw nsw i64 %i, 1
  %a.i1 = getelementptr inbounds i32, ptr %A, i64 %i1
  %x = load i32, ptr %a.i1
  %a.i = getelementptr inbounds i32, ptr %A, i64 %i
  store i32 %x, ptr %a.i
  %i.next = add nuw nsw i64 %i, 1
  br label %loop
exit:
  ret void
}

; Section 2: A[i] = A[i] + 1 depends only within one iteration: loop
; independent. (The store paired with itself has distance 0: the same
; instance, not a dependence.)
; CHECK-LABEL: Dependences for function 'loop_independent':
; CHECK-NEXT:  anti: load %a.i -> store %a.i  (0)  loop independent
define void @loop_independent(ptr %A) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %done = icmp eq i64 %i, 100
  br i1 %done, label %exit, label %body
body:
  %a.i = getelementptr inbounds i32, ptr %A, i64 %i
  %x = load i32, ptr %a.i
  %y = add i32 %x, 1
  store i32 %y, ptr %a.i
  %i.next = add nuw nsw i64 %i, 1
  br label %loop
exit:
  ret void
}

; Section 4, ZIV: A[0] = A[1]. The constants differ: independent. The
; store to A[0] on every iteration is an output dependence with itself,
; in any later iteration: direction '<'.
; CHECK-LABEL: Dependences for function 'ziv':
; CHECK-NEXT:  output: store %a.0 -> store %a.0  (<)  carried by %loop
; CHECK-NEXT:  independent: load %a.1, store %a.0  (ZIV test)
define void @ziv(ptr %A) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %done = icmp eq i64 %i, 100
  br i1 %done, label %exit, label %body
body:
  %a.1 = getelementptr inbounds i32, ptr %A, i64 1
  %x = load i32, ptr %a.1
  %a.0 = getelementptr inbounds i32, ptr %A, i64 0
  store i32 %x, ptr %a.0
  %i.next = add nuw nsw i64 %i, 1
  br label %loop
exit:
  ret void
}

; Section 4, strong SIV: A[2i + 1] = A[2i]. 2k = 2k' + 1 has no integer
; solution: even and odd elements never meet. (`or disjoint` is
; InstCombine's spelling of + 1 here.)
; CHECK-LABEL: Dependences for function 'strong_siv_no_integer':
; CHECK-NEXT:  independent: load %a.2i, store %a.2i1  (strong SIV test)
define void @strong_siv_no_integer(ptr %A) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %done = icmp eq i64 %i, 100
  br i1 %done, label %exit, label %body
body:
  %i2 = shl nuw nsw i64 %i, 1
  %a.2i = getelementptr inbounds i32, ptr %A, i64 %i2
  %x = load i32, ptr %a.2i
  %i2p1 = or disjoint i64 %i2, 1
  %a.2i1 = getelementptr inbounds i32, ptr %A, i64 %i2p1
  store i32 %x, ptr %a.2i1
  %i.next = add nuw nsw i64 %i, 1
  br label %loop
exit:
  ret void
}

; Section 4, strong SIV: A[i] = A[i + 20] in a loop of 10 iterations.
; The distance, 20, is beyond the trip count: independent.
; CHECK-LABEL: Dependences for function 'strong_siv_too_far':
; CHECK-NEXT:  independent: load %a.i20, store %a.i  (strong SIV test (distance beyond trip count))
define void @strong_siv_too_far(ptr %A) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %done = icmp eq i64 %i, 10
  br i1 %done, label %exit, label %body
body:
  %i20 = add nuw nsw i64 %i, 20
  %a.i20 = getelementptr inbounds i32, ptr %A, i64 %i20
  %x = load i32, ptr %a.i20
  %a.i = getelementptr inbounds i32, ptr %A, i64 %i
  store i32 %x, ptr %a.i
  %i.next = add nuw nsw i64 %i, 1
  br label %loop
exit:
  ret void
}

; Section 4, weak-zero SIV, and section 5: A[i] = A[5] + A[200]. Only
; iteration 5 writes A[5], but in which order relative to the reads is
; '*'; it is split: the load before the store (anti, later iteration or
; the same one), and the store before the load (flow). A[200] is never
; written by a loop of 100 iterations: independent.
; CHECK-LABEL: Dependences for function 'weak_zero_siv':
; CHECK-NEXT:  anti: load %a.5 -> store %a.i  (<)  carried by %loop
; CHECK-NEXT:  anti: load %a.5 -> store %a.i  (0)  loop independent
; CHECK-NEXT:  flow: store %a.i -> load %a.5  (<)  carried by %loop
; CHECK-NEXT:  independent: load %a.200, store %a.i  (weak-zero SIV test)
define void @weak_zero_siv(ptr %A) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %done = icmp eq i64 %i, 100
  br i1 %done, label %exit, label %body
body:
  %a.5 = getelementptr inbounds i32, ptr %A, i64 5
  %x = load i32, ptr %a.5
  %a.200 = getelementptr inbounds i32, ptr %A, i64 200
  %y = load i32, ptr %a.200
  %s = add i32 %x, %y
  %a.i = getelementptr inbounds i32, ptr %A, i64 %i
  store i32 %s, ptr %a.i
  %i.next = add nuw nsw i64 %i, 1
  br label %loop
exit:
  ret void
}

; Section 2 and 3: A[i][j] = A[i - 1][j + 1], i and j from 1. Distance
; (1, -1): carried by the outer loop, and the inner one runs backward.
; Interchanging the loops would give (-1, 1): illegal.
; CHECK-LABEL: Dependences for function 'two_dimensions':
; CHECK-NEXT:  flow: store %dst -> load %src  (1, -1)  carried by %outer
define void @two_dimensions(ptr %A) {
entry:
  br label %outer
outer:
  %i = phi i64 [ 1, %entry ], [ %i.next, %outer.latch ]
  %i.done = icmp eq i64 %i, 100
  br i1 %i.done, label %exit, label %inner.ph
inner.ph:
  br label %inner
inner:
  %j = phi i64 [ 1, %inner.ph ], [ %j.next, %body ]
  %j.done = icmp eq i64 %j, 99
  br i1 %j.done, label %outer.latch, label %body
body:
  %im1 = add nsw i64 %i, -1
  %jp1 = add nuw nsw i64 %j, 1
  %src = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %im1, i64 %jp1
  %x = load i32, ptr %src
  %dst = getelementptr inbounds [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
  store i32 %x, ptr %dst
  %j.next = add nuw nsw i64 %j, 1
  br label %inner
outer.latch:
  %i.next = add nuw nsw i64 %i, 1
  br label %outer
exit:
  ret void
}

; Section 4, GCD test: A[2(i + j)] = A[2(i + j) + 1]. Two loops in one
; subscript (MIV); gcd(2, 2) does not divide 1: independent. The store
; with itself: 2k + 2m = 2k' + 2m' has solutions, so all directions are
; possible, split as in section 5.
; CHECK-LABEL: Dependences for function 'gcd':
; CHECK-NEXT:  output: store %a.e -> store %a.e  (<, *)  carried by %outer
; CHECK-NEXT:  output: store %a.e -> store %a.e  (0, <)  carried by %inner
; CHECK-NEXT:  independent: load %a.o, store %a.e  (GCD test)
define void @gcd(ptr %A) {
entry:
  br label %outer
outer:
  %i = phi i64 [ 0, %entry ], [ %i.next, %outer.latch ]
  %i.done = icmp eq i64 %i, 100
  br i1 %i.done, label %exit, label %inner.ph
inner.ph:
  br label %inner
inner:
  %j = phi i64 [ 0, %inner.ph ], [ %j.next, %body ]
  %j.done = icmp eq i64 %j, 99
  br i1 %j.done, label %outer.latch, label %body
body:
  %ij = add nuw nsw i64 %i, %j
  %e = shl nuw nsw i64 %ij, 1
  %o = add nuw nsw i64 %e, 1
  %a.o = getelementptr inbounds i32, ptr %A, i64 %o
  %x = load i32, ptr %a.o
  %a.e = getelementptr inbounds i32, ptr %A, i64 %e
  store i32 %x, ptr %a.e
  %j.next = add nuw nsw i64 %j, 1
  br label %inner
outer.latch:
  %i.next = add nuw nsw i64 %i, 1
  br label %outer
exit:
  ret void
}

; Section 6: noalias %A and %B never overlap. %C may overlap either:
; confused, every direction.
; CHECK-LABEL: Dependences for function 'aliasing':
; CHECK-NEXT:  anti: load %a.i -> store %c.i  (<)  carried by %loop  confused
; CHECK-NEXT:  anti: load %a.i -> store %c.i  (0)  loop independent  confused
; CHECK-NEXT:  flow: store %c.i -> load %a.i  (<)  carried by %loop  confused
; CHECK-NEXT:  output: store %b.i -> store %c.i  (<)  carried by %loop  confused
; CHECK-NEXT:  output: store %b.i -> store %c.i  (0)  loop independent  confused
; CHECK-NEXT:  output: store %c.i -> store %b.i  (<)  carried by %loop  confused
; CHECK-NEXT:  independent: load %a.i, store %b.i  (different objects)
define void @aliasing(ptr noalias %A, ptr noalias %B, ptr %C) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %done = icmp eq i64 %i, 100
  br i1 %done, label %exit, label %body
body:
  %a.i = getelementptr inbounds i32, ptr %A, i64 %i
  %x = load i32, ptr %a.i
  %b.i = getelementptr inbounds i32, ptr %B, i64 %i
  store i32 %x, ptr %b.i
  %c.i = getelementptr inbounds i32, ptr %C, i64 %i
  store i32 %x, ptr %c.i
  %i.next = add nuw nsw i64 %i, 1
  br label %loop
exit:
  ret void
}

; Section 3: A[i] = A[i + n]. The symbol %n does not cancel out: this
; analysis cannot tell (symbolic tests are not done here), so '*'.
; CHECK-LABEL: Dependences for function 'symbolic':
; CHECK-NEXT:  anti: load %a.in -> store %a.i  (<)  carried by %loop
; CHECK-NEXT:  anti: load %a.in -> store %a.i  (0)  loop independent
; CHECK-NEXT:  flow: store %a.i -> load %a.in  (<)  carried by %loop
define void @symbolic(ptr %A, i64 %n) {
entry:
  br label %loop
loop:
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %done = icmp eq i64 %i, 100
  br i1 %done, label %exit, label %body
body:
  %in = add nsw i64 %i, %n
  %a.in = getelementptr inbounds i32, ptr %A, i64 %in
  %x = load i32, ptr %a.in
  %a.i = getelementptr inbounds i32, ptr %A, i64 %i
  store i32 %x, ptr %a.i
  %i.next = add nuw nsw i64 %i, 1
  br label %loop
exit:
  ret void
}
