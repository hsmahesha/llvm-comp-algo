; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=canonicalize-loops -S %s \
; RUN:   | FileCheck %s

; LoopSimplify.h, section 1: the header has two predecessors outside the
; loop. They get a preheader, and the header phi's two entries from
; outside move to a phi there.
; CHECK-LABEL: @no_preheader(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %left, label %right
; CHECK-EMPTY:
; CHECK-NEXT:  left:
; CHECK-NEXT:    br label %header.preheader
; CHECK-EMPTY:
; CHECK-NEXT:  right:
; CHECK-NEXT:    br label %header.preheader
; CHECK-EMPTY:
; CHECK-NEXT:  header.preheader:
; CHECK-NEXT:    %i.split = phi i32 [ 5, %right ], [ 0, %left ]
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i32 [ %i.next, %header ], [ %i.split, %header.preheader ]
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp sge i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %i.next
; CHECK-NEXT:  }
define i32 @no_preheader(i32 %n, i1 %c) {
entry:
  br i1 %c, label %left, label %right
left:
  br label %header
right:
  br label %header
header:
  %i = phi i32 [ 0, %left ], [ 5, %right ], [ %i.next, %header ]
  %i.next = add i32 %i, 1
  %done = icmp sge i32 %i.next, %n
  br i1 %done, label %exit, label %header
exit:
  ret i32 %i.next
}

; Two back edges (a `continue`): one latch block merges them.
; CHECK-LABEL: @two_latches(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.split, %header.latch ]
; CHECK-NEXT:    %s = phi i32 [ 0, %entry ], [ %s.split, %header.latch ]
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %bit = and i32 %i, 1
; CHECK-NEXT:    %is.odd = icmp ne i32 %bit, 0
; CHECK-NEXT:    br i1 %is.odd, label %odd, label %even
; CHECK-EMPTY:
; CHECK-NEXT:  even:
; CHECK-NEXT:    %s.even = add i32 %s, %i
; CHECK-NEXT:    %d1 = icmp sge i32 %i.next, %n
; CHECK-NEXT:    br i1 %d1, label %exit, label %header.latch
; CHECK-EMPTY:
; CHECK-NEXT:  header.latch:
; CHECK-NEXT:    %i.split = phi i32 [ %i.next, %odd ], [ %i.next, %even ]
; CHECK-NEXT:    %s.split = phi i32 [ %s, %odd ], [ %s.even, %even ]
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  odd:
; CHECK-NEXT:    %d2 = icmp sge i32 %i.next, %n
; CHECK-NEXT:    br i1 %d2, label %exit, label %header.latch
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    %r = phi i32 [ %s.even, %even ], [ %s, %odd ]
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @two_latches(i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %even ], [ %i.next, %odd ]
  %s = phi i32 [ 0, %entry ], [ %s.even, %even ], [ %s, %odd ]
  %i.next = add i32 %i, 1
  %bit = and i32 %i, 1
  %is.odd = icmp ne i32 %bit, 0
  br i1 %is.odd, label %odd, label %even
even:
  %s.even = add i32 %s, %i
  %d1 = icmp sge i32 %i.next, %n
  br i1 %d1, label %exit, label %header
odd:
  %d2 = icmp sge i32 %i.next, %n
  br i1 %d2, label %exit, label %header
exit:
  %r = phi i32 [ %s.even, %even ], [ %s, %odd ]
  ret i32 %r
}

; The exit is shared with the path that skips the loop: it gets a block
; of its own, entered only from the loop.
; CHECK-LABEL: @shared_exit(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %skip = icmp sle i32 %n, 0
; CHECK-NEXT:    br i1 %skip, label %exit, label %header.preheader
; CHECK-EMPTY:
; CHECK-NEXT:  header.preheader:
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i32 [ %i.next, %header ], [ 0, %header.preheader ]
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp sge i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit.loopexit, label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit.loopexit:
; CHECK-NEXT:    br label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    %r = phi i32 [ -1, %entry ], [ %i.next, %exit.loopexit ]
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @shared_exit(i32 %n) {
entry:
  %skip = icmp sle i32 %n, 0
  br i1 %skip, label %exit, label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %header ]
  %i.next = add i32 %i, 1
  %done = icmp sge i32 %i.next, %n
  br i1 %done, label %exit, label %header
exit:
  %r = phi i32 [ -1, %entry ], [ %i.next, %header ]
  ret i32 %r
}

; Already canonical: unchanged.
; CHECK-LABEL: @canonical(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %latch ]
; CHECK-NEXT:    %done = icmp sge i32 %i, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %latch
; CHECK-EMPTY:
; CHECK-NEXT:  latch:
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %i
; CHECK-NEXT:  }
define i32 @canonical(i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %latch ]
  %done = icmp sge i32 %i, %n
  br i1 %done, label %exit, label %latch
latch:
  %i.next = add i32 %i, 1
  br label %header
exit:
  ret i32 %i
}
