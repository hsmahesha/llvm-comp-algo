; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=fuse-loops \
; RUN:   -S %s | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT. In builds with
; assertions enabled, the pass verifies the IR it produces; run with
; -debug-only=distribution-fusion to see its decisions.

; DistributionFusion.h, section 5: A[i] = B[i] + 1, then C[i] = A[i] * 2.
; The dependence goes from the first body to the second, distance 0:
; fused. The second loop's IV is replaced by the first's.
; CHECK-LABEL: define void @producer_consumer(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l1.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l1.ph:
; CHECK-NEXT:    br label %l1.header
; CHECK-EMPTY:
; CHECK-NEXT:  l1.header:
; CHECK-NEXT:    %l1.i = phi i64 [ 0, %l1.ph ], [ %l1.i.next, %l1.body ]
; CHECK-NEXT:    %l1.done = icmp eq i64 %l1.i, 100
; CHECK-NEXT:    br i1 %l1.done, label %exit, label %l1.body
; CHECK-EMPTY:
; CHECK-NEXT:  l1.body:
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l1.i
; CHECK-NEXT:    %x = load i32, ptr %b.i, align 4
; CHECK-NEXT:    %x1 = add i32 %x, 1
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l1.i
; CHECK-NEXT:    store i32 %x1, ptr %a.i, align 4
; CHECK-NEXT:    %a.j = getelementptr inbounds i32, ptr %A, i64 %l1.i
; CHECK-NEXT:    %y = load i32, ptr %a.j, align 4
; CHECK-NEXT:    %y2 = mul i32 %y, 2
; CHECK-NEXT:    %c.j = getelementptr inbounds i32, ptr %C, i64 %l1.i
; CHECK-NEXT:    store i32 %y2, ptr %c.j, align 4
; CHECK-NEXT:    %l1.i.next = add nuw nsw i64 %l1.i, 1
; CHECK-NEXT:    br label %l1.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @producer_consumer(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l1.ph
l1.ph:
  br label %l1.header
l1.header:
  %l1.i = phi i64 [ 0, %l1.ph ], [ %l1.i.next, %l1.body ]
  %l1.done = icmp eq i64 %l1.i, 100
  br i1 %l1.done, label %l2.ph, label %l1.body
l1.body:
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l1.i
  %x = load i32, ptr %b.i
  %x1 = add i32 %x, 1
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l1.i
  store i32 %x1, ptr %a.i
  %l1.i.next = add nuw nsw i64 %l1.i, 1
  br label %l1.header
l2.ph:
  br label %l2.header
l2.header:
  %l2.i = phi i64 [ 0, %l2.ph ], [ %l2.i.next, %l2.body ]
  %l2.done = icmp eq i64 %l2.i, 100
  br i1 %l2.done, label %exit, label %l2.body
l2.body:
  %a.j = getelementptr inbounds i32, ptr %A, i64 %l2.i
  %y = load i32, ptr %a.j
  %y2 = mul i32 %y, 2
  %c.j = getelementptr inbounds i32, ptr %C, i64 %l2.i
  store i32 %y2, ptr %c.j
  %l2.i.next = add nuw nsw i64 %l2.i, 1
  br label %l2.header
exit:
  ret void
}

; Section 5: A[i] = B[i], then C[i] = A[i + 1]. Fused, iteration i would
; read A[i + 1] before iteration i + 1 writes it: a dependence from the
; second body back to the first. Not fused.
; CHECK-LABEL: define void @fusion_preventing(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l1.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l1.ph:
; CHECK-NEXT:    br label %l1.header
; CHECK-EMPTY:
; CHECK-NEXT:  l1.header:
; CHECK-NEXT:    %l1.i = phi i64 [ 0, %l1.ph ], [ %l1.i.next, %l1.body ]
; CHECK-NEXT:    %l1.done = icmp eq i64 %l1.i, 100
; CHECK-NEXT:    br i1 %l1.done, label %l2.ph, label %l1.body
; CHECK-EMPTY:
; CHECK-NEXT:  l1.body:
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l1.i
; CHECK-NEXT:    %x = load i32, ptr %b.i, align 4
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l1.i
; CHECK-NEXT:    store i32 %x, ptr %a.i, align 4
; CHECK-NEXT:    %l1.i.next = add nuw nsw i64 %l1.i, 1
; CHECK-NEXT:    br label %l1.header
; CHECK-EMPTY:
; CHECK-NEXT:  l2.ph:
; CHECK-NEXT:    br label %l2.header
; CHECK-EMPTY:
; CHECK-NEXT:  l2.header:
; CHECK-NEXT:    %l2.i = phi i64 [ 0, %l2.ph ], [ %l2.i.next, %l2.body ]
; CHECK-NEXT:    %l2.done = icmp eq i64 %l2.i, 100
; CHECK-NEXT:    br i1 %l2.done, label %exit, label %l2.body
; CHECK-EMPTY:
; CHECK-NEXT:  l2.body:
; CHECK-NEXT:    %ip1 = add nuw nsw i64 %l2.i, 1
; CHECK-NEXT:    %a.ip1 = getelementptr inbounds i32, ptr %A, i64 %ip1
; CHECK-NEXT:    %y = load i32, ptr %a.ip1, align 4
; CHECK-NEXT:    %c.j = getelementptr inbounds i32, ptr %C, i64 %l2.i
; CHECK-NEXT:    store i32 %y, ptr %c.j, align 4
; CHECK-NEXT:    %l2.i.next = add nuw nsw i64 %l2.i, 1
; CHECK-NEXT:    br label %l2.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @fusion_preventing(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l1.ph
l1.ph:
  br label %l1.header
l1.header:
  %l1.i = phi i64 [ 0, %l1.ph ], [ %l1.i.next, %l1.body ]
  %l1.done = icmp eq i64 %l1.i, 100
  br i1 %l1.done, label %l2.ph, label %l1.body
l1.body:
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l1.i
  %x = load i32, ptr %b.i
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l1.i
  store i32 %x, ptr %a.i
  %l1.i.next = add nuw nsw i64 %l1.i, 1
  br label %l1.header
l2.ph:
  br label %l2.header
l2.header:
  %l2.i = phi i64 [ 0, %l2.ph ], [ %l2.i.next, %l2.body ]
  %l2.done = icmp eq i64 %l2.i, 100
  br i1 %l2.done, label %exit, label %l2.body
l2.body:
  %ip1 = add nuw nsw i64 %l2.i, 1
  %a.ip1 = getelementptr inbounds i32, ptr %A, i64 %ip1
  %y = load i32, ptr %a.ip1
  %c.j = getelementptr inbounds i32, ptr %C, i64 %l2.i
  store i32 %y, ptr %c.j
  %l2.i.next = add nuw nsw i64 %l2.i, 1
  br label %l2.header
exit:
  ret void
}

; Section 5: 100 iterations, then 50. Not fused.
; CHECK-LABEL: define void @different_counts(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l1.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l1.ph:
; CHECK-NEXT:    br label %l1.header
; CHECK-EMPTY:
; CHECK-NEXT:  l1.header:
; CHECK-NEXT:    %l1.i = phi i64 [ 0, %l1.ph ], [ %l1.i.next, %l1.body ]
; CHECK-NEXT:    %l1.done = icmp eq i64 %l1.i, 100
; CHECK-NEXT:    br i1 %l1.done, label %l2.ph, label %l1.body
; CHECK-EMPTY:
; CHECK-NEXT:  l1.body:
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l1.i
; CHECK-NEXT:    store i32 0, ptr %a.i, align 4
; CHECK-NEXT:    %l1.i.next = add nuw nsw i64 %l1.i, 1
; CHECK-NEXT:    br label %l1.header
; CHECK-EMPTY:
; CHECK-NEXT:  l2.ph:
; CHECK-NEXT:    br label %l2.header
; CHECK-EMPTY:
; CHECK-NEXT:  l2.header:
; CHECK-NEXT:    %l2.i = phi i64 [ 0, %l2.ph ], [ %l2.i.next, %l2.body ]
; CHECK-NEXT:    %l2.done = icmp eq i64 %l2.i, 50
; CHECK-NEXT:    br i1 %l2.done, label %exit, label %l2.body
; CHECK-EMPTY:
; CHECK-NEXT:  l2.body:
; CHECK-NEXT:    %b.j = getelementptr inbounds i32, ptr %B, i64 %l2.i
; CHECK-NEXT:    store i32 1, ptr %b.j, align 4
; CHECK-NEXT:    %l2.i.next = add nuw nsw i64 %l2.i, 1
; CHECK-NEXT:    br label %l2.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @different_counts(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l1.ph
l1.ph:
  br label %l1.header
l1.header:
  %l1.i = phi i64 [ 0, %l1.ph ], [ %l1.i.next, %l1.body ]
  %l1.done = icmp eq i64 %l1.i, 100
  br i1 %l1.done, label %l2.ph, label %l1.body
l1.body:
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l1.i
  store i32 0, ptr %a.i
  %l1.i.next = add nuw nsw i64 %l1.i, 1
  br label %l1.header
l2.ph:
  br label %l2.header
l2.header:
  %l2.i = phi i64 [ 0, %l2.ph ], [ %l2.i.next, %l2.body ]
  %l2.done = icmp eq i64 %l2.i, 50
  br i1 %l2.done, label %exit, label %l2.body
l2.body:
  %b.j = getelementptr inbounds i32, ptr %B, i64 %l2.i
  store i32 1, ptr %b.j
  %l2.i.next = add nuw nsw i64 %l2.i, 1
  br label %l2.header
exit:
  ret void
}

; Section 7: three loops in a row become one; the fused loop is fused
; again with the next.
; CHECK-LABEL: define void @chain(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l1.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l1.ph:
; CHECK-NEXT:    br label %l1.header
; CHECK-EMPTY:
; CHECK-NEXT:  l1.header:
; CHECK-NEXT:    %l1.i = phi i64 [ 0, %l1.ph ], [ %l1.i.next, %l1.body ]
; CHECK-NEXT:    %l1.done = icmp eq i64 %l1.i, 100
; CHECK-NEXT:    br i1 %l1.done, label %exit, label %l1.body
; CHECK-EMPTY:
; CHECK-NEXT:  l1.body:
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l1.i
; CHECK-NEXT:    store i32 0, ptr %a.i, align 4
; CHECK-NEXT:    %b.j = getelementptr inbounds i32, ptr %B, i64 %l1.i
; CHECK-NEXT:    store i32 1, ptr %b.j, align 4
; CHECK-NEXT:    %c.k = getelementptr inbounds i32, ptr %C, i64 %l1.i
; CHECK-NEXT:    store i32 2, ptr %c.k, align 4
; CHECK-NEXT:    %l1.i.next = add nuw nsw i64 %l1.i, 1
; CHECK-NEXT:    br label %l1.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @chain(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l1.ph
l1.ph:
  br label %l1.header
l1.header:
  %l1.i = phi i64 [ 0, %l1.ph ], [ %l1.i.next, %l1.body ]
  %l1.done = icmp eq i64 %l1.i, 100
  br i1 %l1.done, label %l2.ph, label %l1.body
l1.body:
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l1.i
  store i32 0, ptr %a.i
  %l1.i.next = add nuw nsw i64 %l1.i, 1
  br label %l1.header
l2.ph:
  br label %l2.header
l2.header:
  %l2.i = phi i64 [ 0, %l2.ph ], [ %l2.i.next, %l2.body ]
  %l2.done = icmp eq i64 %l2.i, 100
  br i1 %l2.done, label %l3.ph, label %l2.body
l2.body:
  %b.j = getelementptr inbounds i32, ptr %B, i64 %l2.i
  store i32 1, ptr %b.j
  %l2.i.next = add nuw nsw i64 %l2.i, 1
  br label %l2.header
l3.ph:
  br label %l3.header
l3.header:
  %l3.i = phi i64 [ 0, %l3.ph ], [ %l3.i.next, %l3.body ]
  %l3.done = icmp eq i64 %l3.i, 100
  br i1 %l3.done, label %exit, label %l3.body
l3.body:
  %c.k = getelementptr inbounds i32, ptr %C, i64 %l3.i
  store i32 2, ptr %c.k
  %l3.i.next = add nuw nsw i64 %l3.i, 1
  br label %l3.header
exit:
  ret void
}
