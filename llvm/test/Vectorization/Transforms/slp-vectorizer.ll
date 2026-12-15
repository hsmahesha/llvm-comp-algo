; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=vectorize-slp \
; RUN:   -S %s | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT. In builds with
; assertions enabled, the pass verifies the IR it produces; run with
; -debug-only=vectorize-slp to see each seed's saving.

; SLPVectorizer.h, section 1: A[k] = B[k] + C[k], k = 0..3. Store, add
; and both loads become vector nodes: saving 3 + 3 + 3 + 3 = 12.
; CHECK-LABEL: @add_arrays(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %b0 = getelementptr inbounds i32, ptr %B, i64 0
; CHECK-NEXT:    %c0 = getelementptr inbounds i32, ptr %C, i64 0
; CHECK-NEXT:    %a0 = getelementptr inbounds i32, ptr %A, i64 0
; CHECK-NEXT:    %x0.vec = load <4 x i32>, ptr %b0, align 4
; CHECK-NEXT:    %y0.vec = load <4 x i32>, ptr %c0, align 4
; CHECK-NEXT:    %s0.vec = add nsw <4 x i32> %x0.vec, %y0.vec
; CHECK-NEXT:    store <4 x i32> %s0.vec, ptr %a0, align 4
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @add_arrays(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  %b0 = getelementptr inbounds i32, ptr %B, i64 0
  %x0 = load i32, ptr %b0
  %c0 = getelementptr inbounds i32, ptr %C, i64 0
  %y0 = load i32, ptr %c0
  %s0 = add nsw i32 %x0, %y0
  %a0 = getelementptr inbounds i32, ptr %A, i64 0
  store i32 %s0, ptr %a0
  %b1 = getelementptr inbounds i32, ptr %B, i64 1
  %x1 = load i32, ptr %b1
  %c1 = getelementptr inbounds i32, ptr %C, i64 1
  %y1 = load i32, ptr %c1
  %s1 = add nsw i32 %x1, %y1
  %a1 = getelementptr inbounds i32, ptr %A, i64 1
  store i32 %s1, ptr %a1
  %b2 = getelementptr inbounds i32, ptr %B, i64 2
  %x2 = load i32, ptr %b2
  %c2 = getelementptr inbounds i32, ptr %C, i64 2
  %y2 = load i32, ptr %c2
  %s2 = add nsw i32 %x2, %y2
  %a2 = getelementptr inbounds i32, ptr %A, i64 2
  store i32 %s2, ptr %a2
  %b3 = getelementptr inbounds i32, ptr %B, i64 3
  %x3 = load i32, ptr %b3
  %c3 = getelementptr inbounds i32, ptr %C, i64 3
  %y3 = load i32, ptr %c3
  %s3 = add nsw i32 %x3, %y3
  %a3 = getelementptr inbounds i32, ptr %A, i64 3
  store i32 %s3, ptr %a3
  ret void
}

; Section 2: the addresses are %n + 0, ..., %n + 3: consecutive with a
; variable base.
; CHECK-LABEL: @variable_base(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %i0 = add nsw i64 %n, 0
; CHECK-NEXT:    %b0 = getelementptr inbounds i32, ptr %B, i64 %i0
; CHECK-NEXT:    %a0 = getelementptr inbounds i32, ptr %A, i64 %i0
; CHECK-NEXT:    %i1 = add nsw i64 %n, 1
; CHECK-NEXT:    %i2 = add nsw i64 %n, 2
; CHECK-NEXT:    %i3 = add nsw i64 %n, 3
; CHECK-NEXT:    %x0.vec = load <4 x i32>, ptr %b0, align 4
; CHECK-NEXT:    %m0.vec = shl <4 x i32> %x0.vec, splat (i32 1)
; CHECK-NEXT:    store <4 x i32> %m0.vec, ptr %a0, align 4
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @variable_base(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  %i0 = add nsw i64 %n, 0
  %b0 = getelementptr inbounds i32, ptr %B, i64 %i0
  %x0 = load i32, ptr %b0
  %m0 = shl i32 %x0, 1
  %a0 = getelementptr inbounds i32, ptr %A, i64 %i0
  store i32 %m0, ptr %a0
  %i1 = add nsw i64 %n, 1
  %b1 = getelementptr inbounds i32, ptr %B, i64 %i1
  %x1 = load i32, ptr %b1
  %m1 = shl i32 %x1, 1
  %a1 = getelementptr inbounds i32, ptr %A, i64 %i1
  store i32 %m1, ptr %a1
  %i2 = add nsw i64 %n, 2
  %b2 = getelementptr inbounds i32, ptr %B, i64 %i2
  %x2 = load i32, ptr %b2
  %m2 = shl i32 %x2, 1
  %a2 = getelementptr inbounds i32, ptr %A, i64 %i2
  store i32 %m2, ptr %a2
  %i3 = add nsw i64 %n, 3
  %b3 = getelementptr inbounds i32, ptr %B, i64 %i3
  %x3 = load i32, ptr %b3
  %m3 = shl i32 %x3, 1
  %a3 = getelementptr inbounds i32, ptr %A, i64 %i3
  store i32 %m3, ptr %a3
  ret void
}

; Section 3: A[k] = B[k] * c, the same %c in every lane: a splat.
; CHECK-LABEL: @splat(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %c = load i32, ptr %C, align 4
; CHECK-NEXT:    %b0 = getelementptr inbounds i32, ptr %B, i64 0
; CHECK-NEXT:    %a0 = getelementptr inbounds i32, ptr %A, i64 0
; CHECK-NEXT:    %x0.vec = load <4 x i32>, ptr %b0, align 4
; CHECK-NEXT:    %.splatinsert = insertelement <4 x i32> poison, i32 %c, i64 0
; CHECK-NEXT:    %.splat = shufflevector <4 x i32> %.splatinsert, <4 x i32> poison, <4 x i32> zeroinitializer
; CHECK-NEXT:    %m0.vec = mul <4 x i32> %x0.vec, %.splat
; CHECK-NEXT:    store <4 x i32> %m0.vec, ptr %a0, align 4
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @splat(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  %c = load i32, ptr %C
  %b0 = getelementptr inbounds i32, ptr %B, i64 0
  %x0 = load i32, ptr %b0
  %m0 = mul i32 %x0, %c
  %a0 = getelementptr inbounds i32, ptr %A, i64 0
  store i32 %m0, ptr %a0
  %b1 = getelementptr inbounds i32, ptr %B, i64 1
  %x1 = load i32, ptr %b1
  %m1 = mul i32 %x1, %c
  %a1 = getelementptr inbounds i32, ptr %A, i64 1
  store i32 %m1, ptr %a1
  %b2 = getelementptr inbounds i32, ptr %B, i64 2
  %x2 = load i32, ptr %b2
  %m2 = mul i32 %x2, %c
  %a2 = getelementptr inbounds i32, ptr %A, i64 2
  store i32 %m2, ptr %a2
  %b3 = getelementptr inbounds i32, ptr %B, i64 3
  %x3 = load i32, ptr %b3
  %m3 = mul i32 %x3, %c
  %a3 = getelementptr inbounds i32, ptr %A, i64 3
  store i32 %m3, ptr %a3
  ret void
}

; Sections 3 and 4: A[k] = B[2k] + 1. The loads are not consecutive: a
; gather (4 insertelements), but the store and the add still save 3 each:
; 3 + 3 - 4 = 2, vectorized.
; CHECK-LABEL: @gather_loads(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %b0 = getelementptr inbounds i32, ptr %B, i64 0
; CHECK-NEXT:    %x0 = load i32, ptr %b0, align 4
; CHECK-NEXT:    %a0 = getelementptr inbounds i32, ptr %A, i64 0
; CHECK-NEXT:    %b1 = getelementptr inbounds i32, ptr %B, i64 2
; CHECK-NEXT:    %x1 = load i32, ptr %b1, align 4
; CHECK-NEXT:    %b2 = getelementptr inbounds i32, ptr %B, i64 4
; CHECK-NEXT:    %x2 = load i32, ptr %b2, align 4
; CHECK-NEXT:    %b3 = getelementptr inbounds i32, ptr %B, i64 6
; CHECK-NEXT:    %x3 = load i32, ptr %b3, align 4
; CHECK-NEXT:    %0 = insertelement <4 x i32> poison, i32 %x0, i64 0
; CHECK-NEXT:    %1 = insertelement <4 x i32> %0, i32 %x1, i64 1
; CHECK-NEXT:    %2 = insertelement <4 x i32> %1, i32 %x2, i64 2
; CHECK-NEXT:    %3 = insertelement <4 x i32> %2, i32 %x3, i64 3
; CHECK-NEXT:    %s0.vec = add <4 x i32> %3, splat (i32 1)
; CHECK-NEXT:    store <4 x i32> %s0.vec, ptr %a0, align 4
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @gather_loads(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  %b0 = getelementptr inbounds i32, ptr %B, i64 0
  %x0 = load i32, ptr %b0
  %s0 = add i32 %x0, 1
  %a0 = getelementptr inbounds i32, ptr %A, i64 0
  store i32 %s0, ptr %a0
  %b1 = getelementptr inbounds i32, ptr %B, i64 2
  %x1 = load i32, ptr %b1
  %s1 = add i32 %x1, 1
  %a1 = getelementptr inbounds i32, ptr %A, i64 1
  store i32 %s1, ptr %a1
  %b2 = getelementptr inbounds i32, ptr %B, i64 4
  %x2 = load i32, ptr %b2
  %s2 = add i32 %x2, 1
  %a2 = getelementptr inbounds i32, ptr %A, i64 2
  store i32 %s2, ptr %a2
  %b3 = getelementptr inbounds i32, ptr %B, i64 6
  %x3 = load i32, ptr %b3
  %s3 = add i32 %x3, 1
  %a3 = getelementptr inbounds i32, ptr %A, i64 3
  store i32 %s3, ptr %a3
  ret void
}

; Section 4: add, sub, mul, add are not isomorphic. Only the stores would
; be vector: 3 - 4 (gather) < 0. Nothing changes.
; CHECK-LABEL: @not_isomorphic(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %b0 = getelementptr inbounds i32, ptr %B, i64 0
; CHECK-NEXT:    %x0 = load i32, ptr %b0, align 4
; CHECK-NEXT:    %c0 = getelementptr inbounds i32, ptr %C, i64 0
; CHECK-NEXT:    %y0 = load i32, ptr %c0, align 4
; CHECK-NEXT:    %s0 = add i32 %x0, %y0
; CHECK-NEXT:    %a0 = getelementptr inbounds i32, ptr %A, i64 0
; CHECK-NEXT:    store i32 %s0, ptr %a0, align 4
; CHECK-NEXT:    %b1 = getelementptr inbounds i32, ptr %B, i64 1
; CHECK-NEXT:    %x1 = load i32, ptr %b1, align 4
; CHECK-NEXT:    %c1 = getelementptr inbounds i32, ptr %C, i64 1
; CHECK-NEXT:    %y1 = load i32, ptr %c1, align 4
; CHECK-NEXT:    %s1 = sub i32 %x1, %y1
; CHECK-NEXT:    %a1 = getelementptr inbounds i32, ptr %A, i64 1
; CHECK-NEXT:    store i32 %s1, ptr %a1, align 4
; CHECK-NEXT:    %b2 = getelementptr inbounds i32, ptr %B, i64 2
; CHECK-NEXT:    %x2 = load i32, ptr %b2, align 4
; CHECK-NEXT:    %c2 = getelementptr inbounds i32, ptr %C, i64 2
; CHECK-NEXT:    %y2 = load i32, ptr %c2, align 4
; CHECK-NEXT:    %s2 = mul i32 %x2, %y2
; CHECK-NEXT:    %a2 = getelementptr inbounds i32, ptr %A, i64 2
; CHECK-NEXT:    store i32 %s2, ptr %a2, align 4
; CHECK-NEXT:    %b3 = getelementptr inbounds i32, ptr %B, i64 3
; CHECK-NEXT:    %x3 = load i32, ptr %b3, align 4
; CHECK-NEXT:    %c3 = getelementptr inbounds i32, ptr %C, i64 3
; CHECK-NEXT:    %y3 = load i32, ptr %c3, align 4
; CHECK-NEXT:    %s3 = add i32 %x3, %y3
; CHECK-NEXT:    %a3 = getelementptr inbounds i32, ptr %A, i64 3
; CHECK-NEXT:    store i32 %s3, ptr %a3, align 4
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @not_isomorphic(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  %b0 = getelementptr inbounds i32, ptr %B, i64 0
  %x0 = load i32, ptr %b0
  %c0 = getelementptr inbounds i32, ptr %C, i64 0
  %y0 = load i32, ptr %c0
  %s0 = add i32 %x0, %y0
  %a0 = getelementptr inbounds i32, ptr %A, i64 0
  store i32 %s0, ptr %a0
  %b1 = getelementptr inbounds i32, ptr %B, i64 1
  %x1 = load i32, ptr %b1
  %c1 = getelementptr inbounds i32, ptr %C, i64 1
  %y1 = load i32, ptr %c1
  %s1 = sub i32 %x1, %y1
  %a1 = getelementptr inbounds i32, ptr %A, i64 1
  store i32 %s1, ptr %a1
  %b2 = getelementptr inbounds i32, ptr %B, i64 2
  %x2 = load i32, ptr %b2
  %c2 = getelementptr inbounds i32, ptr %C, i64 2
  %y2 = load i32, ptr %c2
  %s2 = mul i32 %x2, %y2
  %a2 = getelementptr inbounds i32, ptr %A, i64 2
  store i32 %s2, ptr %a2
  %b3 = getelementptr inbounds i32, ptr %B, i64 3
  %x3 = load i32, ptr %b3
  %c3 = getelementptr inbounds i32, ptr %C, i64 3
  %y3 = load i32, ptr %c3
  %s3 = add i32 %x3, %y3
  %a3 = getelementptr inbounds i32, ptr %A, i64 3
  store i32 %s3, ptr %a3
  ret void
}

; Section 5: A[k + 1] = A[k] + 1. The load of A[1] comes after the store
; to A[1]: one vector load at the end would read old values. Nothing
; changes.
; CHECK-LABEL: @memory_order(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %p0 = getelementptr inbounds i32, ptr %A, i64 0
; CHECK-NEXT:    %x0 = load i32, ptr %p0, align 4
; CHECK-NEXT:    %s0 = add i32 %x0, 1
; CHECK-NEXT:    %q0 = getelementptr inbounds i32, ptr %A, i64 1
; CHECK-NEXT:    store i32 %s0, ptr %q0, align 4
; CHECK-NEXT:    %p1 = getelementptr inbounds i32, ptr %A, i64 1
; CHECK-NEXT:    %x1 = load i32, ptr %p1, align 4
; CHECK-NEXT:    %s1 = add i32 %x1, 1
; CHECK-NEXT:    %q1 = getelementptr inbounds i32, ptr %A, i64 2
; CHECK-NEXT:    store i32 %s1, ptr %q1, align 4
; CHECK-NEXT:    %p2 = getelementptr inbounds i32, ptr %A, i64 2
; CHECK-NEXT:    %x2 = load i32, ptr %p2, align 4
; CHECK-NEXT:    %s2 = add i32 %x2, 1
; CHECK-NEXT:    %q2 = getelementptr inbounds i32, ptr %A, i64 3
; CHECK-NEXT:    store i32 %s2, ptr %q2, align 4
; CHECK-NEXT:    %p3 = getelementptr inbounds i32, ptr %A, i64 3
; CHECK-NEXT:    %x3 = load i32, ptr %p3, align 4
; CHECK-NEXT:    %s3 = add i32 %x3, 1
; CHECK-NEXT:    %q3 = getelementptr inbounds i32, ptr %A, i64 4
; CHECK-NEXT:    store i32 %s3, ptr %q3, align 4
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @memory_order(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  %p0 = getelementptr inbounds i32, ptr %A, i64 0
  %x0 = load i32, ptr %p0
  %s0 = add i32 %x0, 1
  %q0 = getelementptr inbounds i32, ptr %A, i64 1
  store i32 %s0, ptr %q0
  %p1 = getelementptr inbounds i32, ptr %A, i64 1
  %x1 = load i32, ptr %p1
  %s1 = add i32 %x1, 1
  %q1 = getelementptr inbounds i32, ptr %A, i64 2
  store i32 %s1, ptr %q1
  %p2 = getelementptr inbounds i32, ptr %A, i64 2
  %x2 = load i32, ptr %p2
  %s2 = add i32 %x2, 1
  %q2 = getelementptr inbounds i32, ptr %A, i64 3
  store i32 %s2, ptr %q2
  %p3 = getelementptr inbounds i32, ptr %A, i64 3
  %x3 = load i32, ptr %p3
  %s3 = add i32 %x3, 1
  %q3 = getelementptr inbounds i32, ptr %A, i64 4
  store i32 %s3, ptr %q3
  ret void
}

; Section 2: eight stores to C[0..7]: two seeds, two vector stores.
; CHECK-LABEL: @eight_stores(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %c0 = getelementptr inbounds i32, ptr %C, i64 0
; CHECK-NEXT:    store <4 x i32> <i32 0, i32 10, i32 20, i32 30>, ptr %c0, align 4
; CHECK-NEXT:    %c4 = getelementptr inbounds i32, ptr %C, i64 4
; CHECK-NEXT:    store <4 x i32> <i32 40, i32 50, i32 60, i32 70>, ptr %c4, align 4
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @eight_stores(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  %c0 = getelementptr inbounds i32, ptr %C, i64 0
  store i32 0, ptr %c0
  %c1 = getelementptr inbounds i32, ptr %C, i64 1
  store i32 10, ptr %c1
  %c2 = getelementptr inbounds i32, ptr %C, i64 2
  store i32 20, ptr %c2
  %c3 = getelementptr inbounds i32, ptr %C, i64 3
  store i32 30, ptr %c3
  %c4 = getelementptr inbounds i32, ptr %C, i64 4
  store i32 40, ptr %c4
  %c5 = getelementptr inbounds i32, ptr %C, i64 5
  store i32 50, ptr %c5
  %c6 = getelementptr inbounds i32, ptr %C, i64 6
  store i32 60, ptr %c6
  %c7 = getelementptr inbounds i32, ptr %C, i64 7
  store i32 70, ptr %c7
  ret void
}

; Section 2: lanes are ordered by address, not by program order.
; CHECK-LABEL: @shuffled_stores(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %b0 = getelementptr inbounds i32, ptr %B, i64 0
; CHECK-NEXT:    %a0 = getelementptr inbounds i32, ptr %A, i64 0
; CHECK-NEXT:    %x0.vec = load <4 x i32>, ptr %b0, align 4
; CHECK-NEXT:    %s0.vec = xor <4 x i32> %x0.vec, splat (i32 5)
; CHECK-NEXT:    store <4 x i32> %s0.vec, ptr %a0, align 4
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @shuffled_stores(ptr noalias %A, ptr noalias %B, ptr noalias %C, i64 %n) {
entry:
  %b2 = getelementptr inbounds i32, ptr %B, i64 2
  %x2 = load i32, ptr %b2
  %s2 = xor i32 %x2, 5
  %a2 = getelementptr inbounds i32, ptr %A, i64 2
  store i32 %s2, ptr %a2
  %b0 = getelementptr inbounds i32, ptr %B, i64 0
  %x0 = load i32, ptr %b0
  %s0 = xor i32 %x0, 5
  %a0 = getelementptr inbounds i32, ptr %A, i64 0
  store i32 %s0, ptr %a0
  %b3 = getelementptr inbounds i32, ptr %B, i64 3
  %x3 = load i32, ptr %b3
  %s3 = xor i32 %x3, 5
  %a3 = getelementptr inbounds i32, ptr %A, i64 3
  store i32 %s3, ptr %a3
  %b1 = getelementptr inbounds i32, ptr %B, i64 1
  %x1 = load i32, ptr %b1
  %s1 = xor i32 %x1, 5
  %a1 = getelementptr inbounds i32, ptr %A, i64 1
  store i32 %s1, ptr %a1
  ret void
}
