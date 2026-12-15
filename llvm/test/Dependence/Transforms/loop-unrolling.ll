; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=unroll-loops \
; RUN:   -S %s | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT. In builds with
; assertions enabled, the pass verifies the IR it produces.

; Unrolling.h, sections 1 and 3: A[i] = B[i] + 1, 100 iterations. 4
; divides 100: only the first header tests for the exit, and the four
; bodies form one block.
; CHECK-LABEL: define void @divisible(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next.4, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, 100
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
; CHECK-NEXT:    %x = load i32, ptr %b.i, align 4
; CHECK-NEXT:    %x1 = add i32 %x, 1
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    store i32 %x1, ptr %a.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    %b.i.2 = getelementptr inbounds i32, ptr %B, i64 %l.i.next
; CHECK-NEXT:    %x.2 = load i32, ptr %b.i.2, align 4
; CHECK-NEXT:    %x1.2 = add i32 %x.2, 1
; CHECK-NEXT:    %a.i.2 = getelementptr inbounds i32, ptr %A, i64 %l.i.next
; CHECK-NEXT:    store i32 %x1.2, ptr %a.i.2, align 4
; CHECK-NEXT:    %l.i.next.2 = add nuw nsw i64 %l.i.next, 1
; CHECK-NEXT:    %b.i.3 = getelementptr inbounds i32, ptr %B, i64 %l.i.next.2
; CHECK-NEXT:    %x.3 = load i32, ptr %b.i.3, align 4
; CHECK-NEXT:    %x1.3 = add i32 %x.3, 1
; CHECK-NEXT:    %a.i.3 = getelementptr inbounds i32, ptr %A, i64 %l.i.next.2
; CHECK-NEXT:    store i32 %x1.3, ptr %a.i.3, align 4
; CHECK-NEXT:    %l.i.next.3 = add nuw nsw i64 %l.i.next.2, 1
; CHECK-NEXT:    %b.i.4 = getelementptr inbounds i32, ptr %B, i64 %l.i.next.3
; CHECK-NEXT:    %x.4 = load i32, ptr %b.i.4, align 4
; CHECK-NEXT:    %x1.4 = add i32 %x.4, 1
; CHECK-NEXT:    %a.i.4 = getelementptr inbounds i32, ptr %A, i64 %l.i.next.3
; CHECK-NEXT:    store i32 %x1.4, ptr %a.i.4, align 4
; CHECK-NEXT:    %l.i.next.4 = add nuw nsw i64 %l.i.next.3, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @divisible(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, 100
  br i1 %l.done, label %exit, label %l.body
l.body:
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  %x = load i32, ptr %b.i
  %x1 = add i32 %x, 1
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 %x1, ptr %a.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 2: 10 iterations, not a multiple of 4. Every copy keeps its exit
; test (LLVM would use a remainder loop instead).
; CHECK-LABEL: define void @not_divisible(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next.4, %l.body.4 ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, 10
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
; CHECK-NEXT:    %x = load i32, ptr %b.i, align 4
; CHECK-NEXT:    %x1 = add i32 %x, 1
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    store i32 %x1, ptr %a.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    %l.done.2 = icmp eq i64 %l.i.next, 10
; CHECK-NEXT:    br i1 %l.done.2, label %exit, label %l.body.2
; CHECK-EMPTY:
; CHECK-NEXT:  l.body.2:
; CHECK-NEXT:    %b.i.2 = getelementptr inbounds i32, ptr %B, i64 %l.i.next
; CHECK-NEXT:    %x.2 = load i32, ptr %b.i.2, align 4
; CHECK-NEXT:    %x1.2 = add i32 %x.2, 1
; CHECK-NEXT:    %a.i.2 = getelementptr inbounds i32, ptr %A, i64 %l.i.next
; CHECK-NEXT:    store i32 %x1.2, ptr %a.i.2, align 4
; CHECK-NEXT:    %l.i.next.2 = add nuw nsw i64 %l.i.next, 1
; CHECK-NEXT:    %l.done.3 = icmp eq i64 %l.i.next.2, 10
; CHECK-NEXT:    br i1 %l.done.3, label %exit, label %l.body.3
; CHECK-EMPTY:
; CHECK-NEXT:  l.body.3:
; CHECK-NEXT:    %b.i.3 = getelementptr inbounds i32, ptr %B, i64 %l.i.next.2
; CHECK-NEXT:    %x.3 = load i32, ptr %b.i.3, align 4
; CHECK-NEXT:    %x1.3 = add i32 %x.3, 1
; CHECK-NEXT:    %a.i.3 = getelementptr inbounds i32, ptr %A, i64 %l.i.next.2
; CHECK-NEXT:    store i32 %x1.3, ptr %a.i.3, align 4
; CHECK-NEXT:    %l.i.next.3 = add nuw nsw i64 %l.i.next.2, 1
; CHECK-NEXT:    %l.done.4 = icmp eq i64 %l.i.next.3, 10
; CHECK-NEXT:    br i1 %l.done.4, label %exit, label %l.body.4
; CHECK-EMPTY:
; CHECK-NEXT:  l.body.4:
; CHECK-NEXT:    %b.i.4 = getelementptr inbounds i32, ptr %B, i64 %l.i.next.3
; CHECK-NEXT:    %x.4 = load i32, ptr %b.i.4, align 4
; CHECK-NEXT:    %x1.4 = add i32 %x.4, 1
; CHECK-NEXT:    %a.i.4 = getelementptr inbounds i32, ptr %A, i64 %l.i.next.3
; CHECK-NEXT:    store i32 %x1.4, ptr %a.i.4, align 4
; CHECK-NEXT:    %l.i.next.4 = add nuw nsw i64 %l.i.next.3, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @not_divisible(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, 10
  br i1 %l.done, label %exit, label %l.body
l.body:
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  %x = load i32, ptr %b.i
  %x1 = add i32 %x, 1
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 %x1, ptr %a.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 2: the trip count %n is known only at run time: every test stays.
; CHECK-LABEL: define void @symbolic_count(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %n32 = load i32, ptr %C, align 4
; CHECK-NEXT:    %n = zext i32 %n32 to i64
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next.4, %l.body.4 ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, %n
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
; CHECK-NEXT:    %x = load i32, ptr %b.i, align 4
; CHECK-NEXT:    %x1 = add i32 %x, 1
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    store i32 %x1, ptr %a.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    %l.done.2 = icmp eq i64 %l.i.next, %n
; CHECK-NEXT:    br i1 %l.done.2, label %exit, label %l.body.2
; CHECK-EMPTY:
; CHECK-NEXT:  l.body.2:
; CHECK-NEXT:    %b.i.2 = getelementptr inbounds i32, ptr %B, i64 %l.i.next
; CHECK-NEXT:    %x.2 = load i32, ptr %b.i.2, align 4
; CHECK-NEXT:    %x1.2 = add i32 %x.2, 1
; CHECK-NEXT:    %a.i.2 = getelementptr inbounds i32, ptr %A, i64 %l.i.next
; CHECK-NEXT:    store i32 %x1.2, ptr %a.i.2, align 4
; CHECK-NEXT:    %l.i.next.2 = add nuw nsw i64 %l.i.next, 1
; CHECK-NEXT:    %l.done.3 = icmp eq i64 %l.i.next.2, %n
; CHECK-NEXT:    br i1 %l.done.3, label %exit, label %l.body.3
; CHECK-EMPTY:
; CHECK-NEXT:  l.body.3:
; CHECK-NEXT:    %b.i.3 = getelementptr inbounds i32, ptr %B, i64 %l.i.next.2
; CHECK-NEXT:    %x.3 = load i32, ptr %b.i.3, align 4
; CHECK-NEXT:    %x1.3 = add i32 %x.3, 1
; CHECK-NEXT:    %a.i.3 = getelementptr inbounds i32, ptr %A, i64 %l.i.next.2
; CHECK-NEXT:    store i32 %x1.3, ptr %a.i.3, align 4
; CHECK-NEXT:    %l.i.next.3 = add nuw nsw i64 %l.i.next.2, 1
; CHECK-NEXT:    %l.done.4 = icmp eq i64 %l.i.next.3, %n
; CHECK-NEXT:    br i1 %l.done.4, label %exit, label %l.body.4
; CHECK-EMPTY:
; CHECK-NEXT:  l.body.4:
; CHECK-NEXT:    %b.i.4 = getelementptr inbounds i32, ptr %B, i64 %l.i.next.3
; CHECK-NEXT:    %x.4 = load i32, ptr %b.i.4, align 4
; CHECK-NEXT:    %x1.4 = add i32 %x.4, 1
; CHECK-NEXT:    %a.i.4 = getelementptr inbounds i32, ptr %A, i64 %l.i.next.3
; CHECK-NEXT:    store i32 %x1.4, ptr %a.i.4, align 4
; CHECK-NEXT:    %l.i.next.4 = add nuw nsw i64 %l.i.next.3, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @symbolic_count(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  %n32 = load i32, ptr %C
  %n = zext i32 %n32 to i64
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
  %x1 = add i32 %x, 1
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 %x1, ptr %a.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 3, full unrolling: A[i] = i * i for 4 iterations. The loop is
; gone; the IV's values fold to constants.
; CHECK-LABEL: define void @full(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 0
; CHECK-NEXT:    store i32 0, ptr %a.i, align 4
; CHECK-NEXT:    %a.i.2 = getelementptr inbounds i32, ptr %A, i64 1
; CHECK-NEXT:    store i32 1, ptr %a.i.2, align 4
; CHECK-NEXT:    %a.i.3 = getelementptr inbounds i32, ptr %A, i64 2
; CHECK-NEXT:    store i32 4, ptr %a.i.3, align 4
; CHECK-NEXT:    %a.i.4 = getelementptr inbounds i32, ptr %A, i64 3
; CHECK-NEXT:    store i32 9, ptr %a.i.4, align 4
; CHECK-NEXT:    br label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @full(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, 4
  br i1 %l.done, label %exit, label %l.body
l.body:
  %sq = mul nuw nsw i64 %l.i, %l.i
  %v = trunc i64 %sq to i32
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 %v, ptr %a.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}

; Section 2: A[i] = B[0] + ... + B[i]. A second header phi, %s, is
; chained through the copies like the IV.
; CHECK-LABEL: define void @prefix_sum(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  l.header:
; CHECK-NEXT:    %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next.4, %l.body ]
; CHECK-NEXT:    %s = phi i32 [ 0, %l.ph ], [ %s.next.4, %l.body ]
; CHECK-NEXT:    %l.done = icmp eq i64 %l.i, 64
; CHECK-NEXT:    br i1 %l.done, label %exit, label %l.body
; CHECK-EMPTY:
; CHECK-NEXT:  l.body:
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
; CHECK-NEXT:    %x = load i32, ptr %b.i, align 4
; CHECK-NEXT:    %s.next = add i32 %s, %x
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
; CHECK-NEXT:    store i32 %s.next, ptr %a.i, align 4
; CHECK-NEXT:    %l.i.next = add nuw nsw i64 %l.i, 1
; CHECK-NEXT:    %b.i.2 = getelementptr inbounds i32, ptr %B, i64 %l.i.next
; CHECK-NEXT:    %x.2 = load i32, ptr %b.i.2, align 4
; CHECK-NEXT:    %s.next.2 = add i32 %s.next, %x.2
; CHECK-NEXT:    %a.i.2 = getelementptr inbounds i32, ptr %A, i64 %l.i.next
; CHECK-NEXT:    store i32 %s.next.2, ptr %a.i.2, align 4
; CHECK-NEXT:    %l.i.next.2 = add nuw nsw i64 %l.i.next, 1
; CHECK-NEXT:    %b.i.3 = getelementptr inbounds i32, ptr %B, i64 %l.i.next.2
; CHECK-NEXT:    %x.3 = load i32, ptr %b.i.3, align 4
; CHECK-NEXT:    %s.next.3 = add i32 %s.next.2, %x.3
; CHECK-NEXT:    %a.i.3 = getelementptr inbounds i32, ptr %A, i64 %l.i.next.2
; CHECK-NEXT:    store i32 %s.next.3, ptr %a.i.3, align 4
; CHECK-NEXT:    %l.i.next.3 = add nuw nsw i64 %l.i.next.2, 1
; CHECK-NEXT:    %b.i.4 = getelementptr inbounds i32, ptr %B, i64 %l.i.next.3
; CHECK-NEXT:    %x.4 = load i32, ptr %b.i.4, align 4
; CHECK-NEXT:    %s.next.4 = add i32 %s.next.3, %x.4
; CHECK-NEXT:    %a.i.4 = getelementptr inbounds i32, ptr %A, i64 %l.i.next.3
; CHECK-NEXT:    store i32 %s.next.4, ptr %a.i.4, align 4
; CHECK-NEXT:    %l.i.next.4 = add nuw nsw i64 %l.i.next.3, 1
; CHECK-NEXT:    br label %l.header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @prefix_sum(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %s = phi i32 [ 0, %l.ph ], [ %s.next, %l.body ]
  %l.done = icmp eq i64 %l.i, 64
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
