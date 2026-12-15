; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=lazy-code-motion \
; RUN:   -S %s | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT. A phi named
; %pre.tmp.0 is the temporary of section 5, promoted by SSA construction;
; %pre is an inserted copy. In builds with assertions enabled, the pass
; checks that every insertion is anticipated and every temporary is
; assigned before it is read, and verifies the IR.

declare void @g()

; LazyCodeMotion.h, section 1: %y is redundant only via %left. A copy is
; inserted in %right, and %y becomes a phi of the two. %x loses its nsw:
; %y had none (section 5).
; CHECK-LABEL: define i32 @diamond(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %left, label %right
; CHECK-EMPTY:
; CHECK-NEXT:  left:
; CHECK-NEXT:    %x = add i32 %a, %b
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  right:
; CHECK-NEXT:    %pre = add i32 %a, %b
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    %pre.tmp.0 = phi i32 [ %pre, %right ], [ %x, %left ]
; CHECK-NEXT:    ret i32 %pre.tmp.0
; CHECK-NEXT:  }
define i32 @diamond(i32 %a, i32 %b, i1 %c) {
entry:
  br i1 %c, label %left, label %right
left:
  %x = add nsw i32 %a, %b
  br label %join
right:
  br label %join
join:
  %y = add i32 %a, %b
  ret i32 %y
}

; dom-value-numbering.ll's lead-in: computed in both arms and at the join.
; No arm dominates the join, but the join's copy is fully redundant all
; the same: it becomes a phi, and nothing is inserted.
; CHECK-LABEL: define i32 @both_arms(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %then, label %else
; CHECK-EMPTY:
; CHECK-NEXT:  then:
; CHECK-NEXT:    %t1 = add i32 %a, %b
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  else:
; CHECK-NEXT:    %t2 = add i32 %a, %b
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    %pre.tmp.0 = phi i32 [ %t2, %else ], [ %t1, %then ]
; CHECK-NEXT:    ret i32 %pre.tmp.0
; CHECK-NEXT:  }
define i32 @both_arms(i32 %a, i32 %b, i1 %c) {
entry:
  br i1 %c, label %then, label %else
then:
  %t1 = add i32 %a, %b
  br label %join
else:
  %t2 = add i32 %a, %b
  br label %join
join:
  %t3 = add i32 %a, %b
  ret i32 %t3
}

; Section 2: %y is partially redundant (via %left), but the path through
; %join to %exit never divides. Inserting the division on edge entry ->
; join could trap when %b is 0, so nothing changes.
; CHECK-LABEL: define i32 @unsafe(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %left, label %join
; CHECK-EMPTY:
; CHECK-NEXT:  left:
; CHECK-NEXT:    %x = sdiv i32 %a, %b
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    br i1 %d, label %use, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  use:
; CHECK-NEXT:    %y = sdiv i32 %a, %b
; CHECK-NEXT:    ret i32 %y
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 0
; CHECK-NEXT:  }
define i32 @unsafe(i32 %a, i32 %b, i1 %c, i1 %d) {
entry:
  br i1 %c, label %left, label %join
left:
  %x = sdiv i32 %a, %b
  br label %join
join:
  br i1 %d, label %use, label %exit
use:
  %y = sdiv i32 %a, %b
  ret i32 %y
exit:
  ret i32 0
}

; Section 6: the copy belongs on entry -> join, a critical edge (entry has
; two successors, join two predecessors). The edge is split to hold it.
; CHECK-LABEL: define i32 @critical(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %left, label %entry.join_crit_edge
; CHECK-EMPTY:
; CHECK-NEXT:  entry.join_crit_edge:
; CHECK-NEXT:    %pre = add i32 %a, %b
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  left:
; CHECK-NEXT:    %x = add i32 %a, %b
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    %pre.tmp.0 = phi i32 [ %pre, %entry.join_crit_edge ], [ %x, %left ]
; CHECK-NEXT:    ret i32 %pre.tmp.0
; CHECK-NEXT:  }
define i32 @critical(i32 %a, i32 %b, i1 %c) {
entry:
  br i1 %c, label %left, label %join
left:
  %x = add i32 %a, %b
  br label %join
join:
  %y = add i32 %a, %b
  ret i32 %y
}

; Section 4: the earliest place for the copy is the start of the right arm
; (busy code motion). Lazy code motion delays it to the end of %middle,
; just before the join, so the value lives as briefly as possible.
; CHECK-LABEL: define i32 @lazy(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %left, label %right
; CHECK-EMPTY:
; CHECK-NEXT:  left:
; CHECK-NEXT:    %x = mul i32 %a, %b
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  right:
; CHECK-NEXT:    call void @g()
; CHECK-NEXT:    br label %middle
; CHECK-EMPTY:
; CHECK-NEXT:  middle:
; CHECK-NEXT:    call void @g()
; CHECK-NEXT:    %pre = mul i32 %a, %b
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    %pre.tmp.0 = phi i32 [ %pre, %middle ], [ %x, %left ]
; CHECK-NEXT:    ret i32 %pre.tmp.0
; CHECK-NEXT:  }
define i32 @lazy(i32 %a, i32 %b, i1 %c) {
entry:
  br i1 %c, label %left, label %right
left:
  %x = mul i32 %a, %b
  br label %join
right:
  call void @g()
  br label %middle
middle:
  call void @g()
  br label %join
join:
  %y = mul i32 %a, %b
  ret i32 %y
}

; Section 7: the body of a do-while loop runs at least once, so %t is
; anticipated before the loop and moves to the preheader (here, entry).
; CHECK-LABEL: define i32 @do_while(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %pre = mul i32 %a, %b
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %s = phi i32 [ 0, %entry ], [ %s.next, %loop ]
; CHECK-NEXT:    %s.next = add i32 %s, %pre
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %s.next
; CHECK-NEXT:  }
define i32 @do_while(i32 %a, i32 %b, i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %s = phi i32 [ 0, %entry ], [ %s.next, %loop ]
  %t = mul i32 %a, %b
  %s.next = add i32 %s, %t
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  ret i32 %s.next
}

; Section 7: on the path that leaves at once, the loop never multiplies,
; so %t is not anticipated before the loop: PRE is safe and leaves it.
; Hoisting it anyway is LICM's job (layer 5).
; CHECK-LABEL: define i32 @while_loop(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
; CHECK-NEXT:    %s = phi i32 [ 0, %entry ], [ %s.next, %body ]
; CHECK-NEXT:    %done = icmp eq i32 %i, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %t = mul i32 %a, %b
; CHECK-NEXT:    %s.next = add i32 %s, %t
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %s
; CHECK-NEXT:  }
define i32 @while_loop(i32 %a, i32 %b, i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
  %s = phi i32 [ 0, %entry ], [ %s.next, %body ]
  %done = icmp eq i32 %i, %n
  br i1 %done, label %exit, label %body
body:
  %t = mul i32 %a, %b
  %s.next = add i32 %s, %t
  %i.next = add i32 %i, 1
  br label %header
exit:
  ret i32 %s
}
