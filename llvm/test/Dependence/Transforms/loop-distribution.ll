; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=distribute-loops \
; RUN:   -S %s | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT. In builds with
; assertions enabled, the pass verifies the IR it produces; run with
; -debug-only=distribution-fusion to see its decisions.

; DistributionFusion.h, section 1: A[i] = A[i - 1] + 1 is a recurrence,
; B[i] = C[i] * 2 is not. Two SCCs, two loops; the second can vectorize.
; CHECK-LABEL: define void @recurrence_split(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ 1, %l.ph ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, 100
; CHECK-NEXT:    br i1 %l.done, label %preheader.2, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %im1 = add nsw i64 %l.i, -1
; CHECK-NEXT:    %a.im1 = getelementptr inbounds i32, ptr %A, i64 %im1
; CHECK-NEXT:    %x = load i32, ptr %a.im1, align 4
; CHECK-NEXT:    %x1 = add i32 %x, 1
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    store i32 %x1, ptr %a.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  preheader.2:
; CHECK-NEXT:    br label %l.header.2
; CHECK-EMPTY:
; CHECK-NEXT:  l.header.2:
; CHECK-NEXT:    %l.i.2 = phi i64 [ 1, %preheader.2 ], [ %l.i.next.2, %l.body.2 ]
; CHECK-NEXT:    %l.done.2 = icmp eq i64 %l.i.2, 100
; CHECK-NEXT:    br i1 %l.done.2, label %exit, label %l.body.2
; CHECK-EMPTY:
; CHECK-NEXT:  l.body.2:
; CHECK-NEXT:    %c.i.2 = getelementptr inbounds i32, ptr %C, i64 %l.i.2
; CHECK-NEXT:    %y.2 = load i32, ptr %c.i.2, align 4
; CHECK-NEXT:    %y2.2 = mul i32 %y.2, 2
; CHECK-NEXT:    %b.i.2 = getelementptr inbounds i32, ptr %B, i64 %l.i.2
; CHECK-NEXT:    store i32 %y2.2, ptr %b.i.2, align 4
; CHECK-NEXT:    %l.i.next.2 = add nuw nsw i64 %l.i.2, 1
; CHECK-NEXT:    br label %l.header.2
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @recurrence_split(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 1, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, 100
  br i1 %l.done, label %exit, label %l.body
l.body:
  %im1 = add nsw i64 %l.i, -1
  %a.im1 = getelementptr inbounds i32, ptr %A, i64 %im1
  %x = load i32, ptr %a.im1
  %x1 = add i32 %x, 1
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 %x1, ptr %a.i
  %c.i = getelementptr inbounds i32, ptr %C, i64 %l.i
  %y = load i32, ptr %c.i
  %y2 = mul i32 %y, 2
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  store i32 %y2, ptr %b.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 2: A[i] = B[i - 1]; B[i] = A[i]. Each statement feeds the other
; (a carried flow one way, a loop-independent one back): one SCC, one
; loop. Nothing changes.
; CHECK-LABEL: define void @cycle(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ 1, %l.ph ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, 100
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %im1 = add nsw i64 %l.i, -1
; CHECK-NEXT:    %b.im1 = getelementptr inbounds i32, ptr %B, i64 %im1
; CHECK-NEXT:    %x = load i32, ptr %b.im1, align 4
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    store i32 %x, ptr %a.i, align 4
; CHECK-NEXT:    %y = load i32, ptr %a.i, align 4
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
; CHECK-NEXT:    store i32 %y, ptr %b.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @cycle(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 1, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, 100
  br i1 %l.done, label %exit, label %l.body
l.body:
  %im1 = add nsw i64 %l.i, -1
  %b.im1 = getelementptr inbounds i32, ptr %B, i64 %im1
  %x = load i32, ptr %b.im1
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 %x, ptr %a.i
  %y = load i32, ptr %a.i
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  store i32 %y, ptr %b.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 2: C[i] = A[i - 1]; A[i] = B[i]. The second statement writes
; what the first reads one iteration later, and nothing goes back: the
; topological order puts A[i] = B[i] in the first loop, against program
; order.
; CHECK-LABEL: define void @reordered(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ 1, %l.ph ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, 100
; CHECK-NEXT:    br i1 %l.done, label %preheader.2, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
; CHECK-NEXT:    %y = load i32, ptr %b.i, align 4
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    store i32 %y, ptr %a.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  preheader.2:
; CHECK-NEXT:    br label %l.header.2
; CHECK-EMPTY:
; CHECK-NEXT:  l.header.2:
; CHECK-NEXT:    %l.i.2 = phi i64 [ 1, %preheader.2 ], [ %l.i.next.2, %l.body.2 ]
; CHECK-NEXT:    %l.done.2 = icmp eq i64 %l.i.2, 100
; CHECK-NEXT:    br i1 %l.done.2, label %exit, label %l.body.2
; CHECK-EMPTY:
; CHECK-NEXT:  l.body.2:
; CHECK-NEXT:    %im1.2 = add nsw i64 %l.i.2, -1
; CHECK-NEXT:    %a.im1.2 = getelementptr inbounds i32, ptr %A, i64 %im1.2
; CHECK-NEXT:    %x.2 = load i32, ptr %a.im1.2, align 4
; CHECK-NEXT:    %c.i.2 = getelementptr inbounds i32, ptr %C, i64 %l.i.2
; CHECK-NEXT:    store i32 %x.2, ptr %c.i.2, align 4
; CHECK-NEXT:    %l.i.next.2 = add nuw nsw i64 %l.i.2, 1
; CHECK-NEXT:    br label %l.header.2
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @reordered(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 1, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, 100
  br i1 %l.done, label %exit, label %l.body
l.body:
  %im1 = add nsw i64 %l.i, -1
  %a.im1 = getelementptr inbounds i32, ptr %A, i64 %im1
  %x = load i32, ptr %a.im1
  %c.i = getelementptr inbounds i32, ptr %C, i64 %l.i
  store i32 %x, ptr %c.i
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  %y = load i32, ptr %b.i
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 %y, ptr %a.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 3: t = A[i]; B[i] = t; C[i] = t. Both stores use the loaded
; value: without scalar expansion they stay in one loop.
; CHECK-LABEL: define void @shared_value(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, 100
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    %t = load i32, ptr %a.i, align 4
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
; CHECK-NEXT:    store i32 %t, ptr %b.i, align 4
; CHECK-NEXT:    %c.i = getelementptr inbounds i32, ptr %C, i64 %l.i
; CHECK-NEXT:    store i32 %t, ptr %c.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @shared_value(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, 100
  br i1 %l.done, label %exit, label %l.body
l.body:
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  %t = load i32, ptr %a.i
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  store i32 %t, ptr %b.i
  %c.i = getelementptr inbounds i32, ptr %C, i64 %l.i
  store i32 %t, ptr %c.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 4: three independent stores, three loops, chained in order.
; CHECK-LABEL: define void @three_ways(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, 100
; CHECK-NEXT:    br i1 %l.done, label %preheader.2, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    store i32 0, ptr %a.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  preheader.2:
; CHECK-NEXT:    br label %l.header.2
; CHECK-EMPTY:
; CHECK-NEXT:  l.header.2:
; CHECK-NEXT:    %l.i.2 = phi i64 [ 0, %preheader.2 ], [ %l.i.next.2, %l.body.2 ]
; CHECK-NEXT:    %l.done.2 = icmp eq i64 %l.i.2, 100
; CHECK-NEXT:    br i1 %l.done.2, label %preheader.3, label %l.body.2
; CHECK-EMPTY:
; CHECK-NEXT:  l.body.2:
; CHECK-NEXT:    %b.i.2 = getelementptr inbounds i32, ptr %B, i64 %l.i.2
; CHECK-NEXT:    store i32 1, ptr %b.i.2, align 4
; CHECK-NEXT:    %l.i.next.2 = add nuw nsw i64 %l.i.2, 1
; CHECK-NEXT:    br label %l.header.2
; CHECK-EMPTY:
; CHECK-NEXT:  preheader.3:
; CHECK-NEXT:    br label %l.header.3
; CHECK-EMPTY:
; CHECK-NEXT:  l.header.3:
; CHECK-NEXT:    %l.i.3 = phi i64 [ 0, %preheader.3 ], [ %l.i.next.3, %l.body.3 ]
; CHECK-NEXT:    %l.done.3 = icmp eq i64 %l.i.3, 100
; CHECK-NEXT:    br i1 %l.done.3, label %exit, label %l.body.3
; CHECK-EMPTY:
; CHECK-NEXT:  l.body.3:
; CHECK-NEXT:    %c.i.3 = getelementptr inbounds i32, ptr %C, i64 %l.i.3
; CHECK-NEXT:    store i32 2, ptr %c.i.3, align 4
; CHECK-NEXT:    %l.i.next.3 = add nuw nsw i64 %l.i.3, 1
; CHECK-NEXT:    br label %l.header.3
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @three_ways(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, 100
  br i1 %l.done, label %exit, label %l.body
l.body:
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 0, ptr %a.i
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  store i32 1, ptr %b.i
  %c.i = getelementptr inbounds i32, ptr %C, i64 %l.i
  store i32 2, ptr %c.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}
