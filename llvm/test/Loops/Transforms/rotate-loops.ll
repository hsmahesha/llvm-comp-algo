; RUN: opt -load-pass-plugin=%compalgo_plugin \
; RUN:   -passes=canonicalize-loops,rotate-loops -S %s | FileCheck %s

; LoopRotation.h, section 3: a counting loop with the test at the top.
; The guard tests 0 < n once; the loop tests at the bottom; %s, used after
; the loop, gets a phi in the exit joining the guard's and the loop's.
; CHECK-LABEL: @sum(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %done.guard = icmp sge i32 0, %n
; CHECK-NEXT:    br i1 %done.guard, label %exit, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %done = icmp sge i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %s = phi i32 [ 0, %entry ], [ %s.next, %header ]
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %header ]
; CHECK-NEXT:    %s.next = add i32 %s, %i
; CHECK-NEXT:    br label %latch
; CHECK-EMPTY:
; CHECK-NEXT:  latch:
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    %s.exit = phi i32 [ 0, %entry ], [ %s.next, %header ]
; CHECK-NEXT:    ret i32 %s.exit
; CHECK-NEXT:  }
define i32 @sum(i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %latch ]
  %s = phi i32 [ 0, %entry ], [ %s.next, %latch ]
  %done = icmp sge i32 %i, %n
  br i1 %done, label %exit, label %body
body:
  %s.next = add i32 %s, %i
  br label %latch
latch:
  %i.next = add i32 %i, 1
  br label %header
exit:
  ret i32 %s
}

; The header computes a value that the body uses: it is copied into the
; guard, and the body sees a phi of the copy and the original.
; CHECK-LABEL: @header_value(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %sq.guard = mul i32 0, 0
; CHECK-NEXT:    %done.guard = icmp sge i32 %sq.guard, %n
; CHECK-NEXT:    br i1 %done.guard, label %exit, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %sq = mul i32 %i.next, %i.next
; CHECK-NEXT:    %done = icmp sge i32 %sq, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %sq.body = phi i32 [ %sq.guard, %entry ], [ %sq, %header ]
; CHECK-NEXT:    %acc = phi i32 [ 0, %entry ], [ %acc.next, %header ]
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %header ]
; CHECK-NEXT:    %acc.next = add i32 %acc, %sq.body
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    %sq.exit = phi i32 [ %sq.guard, %entry ], [ %sq, %header ]
; CHECK-NEXT:    %acc.exit = phi i32 [ 0, %entry ], [ %acc.next, %header ]
; CHECK-NEXT:    %r = add i32 %acc.exit, %sq.exit
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @header_value(i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
  %acc = phi i32 [ 0, %entry ], [ %acc.next, %body ]
  %sq = mul i32 %i, %i
  %done = icmp sge i32 %sq, %n
  br i1 %done, label %exit, label %body
body:
  %acc.next = add i32 %acc, %sq
  %i.next = add i32 %i, 1
  br label %header
exit:
  %r = add i32 %acc, %sq
  ret i32 %r
}

; Already bottom-tested: unchanged.
; CHECK-LABEL: @do_while(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %header ]
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp sge i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %i.next
; CHECK-NEXT:  }
define i32 @do_while(i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %header ]
  %i.next = add i32 %i, 1
  %done = icmp sge i32 %i.next, %n
  br i1 %done, label %exit, label %header
exit:
  ret i32 %i.next
}
