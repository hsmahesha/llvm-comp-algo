; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=dom-value-numbering \
; RUN:   -S %s | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT. In builds with
; assertions enabled, the pass also checks that every leader dominates what
; it replaces, and verifies the IR it produces.

; local-value-numbering.ll's last test: %entry dominates %next, so %t2 is
; now replaced.
; CHECK-LABEL: define i32 @two_blocks(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %t1 = add i32 %a, %b
; CHECK-NEXT:    br label %next
; CHECK-EMPTY:
; CHECK-NEXT:  next:
; CHECK-NEXT:    %r = mul i32 %t1, %t1
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @two_blocks(i32 %a, i32 %b) {
entry:
  %t1 = add i32 %a, %b
  br label %next
next:
  %t2 = add i32 %a, %b
  %r = mul i32 %t1, %t2
  ret i32 %r
}

; The worked example of DominatorValueNumbering.h, section 5. Both arms reuse
; %entry's %t1; the phi of two equal values is meaningless; %else's mul was
; undone when its scope closed, so %join's %w stays.
; CHECK-LABEL: define i32 @worked_example(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %t1 = add i32 %a, %b
; CHECK-NEXT:    br i1 %c, label %then, label %else
; CHECK-EMPTY:
; CHECK-NEXT:  then:
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  else:
; CHECK-NEXT:    %u = mul i32 %t1, 2
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    %w = mul i32 %t1, 2
; CHECK-NEXT:    %r = add i32 %t1, %w
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @worked_example(i32 %a, i32 %b, i1 %c) {
entry:
  %t1 = add i32 %a, %b
  br i1 %c, label %then, label %else
then:
  %t2 = add i32 %b, %a
  br label %join
else:
  %t3 = add i32 %a, %b
  %u = mul i32 %t3, 2
  br label %join
join:
  %p = phi i32 [ %t2, %then ], [ %t3, %else ]
  %w = mul i32 %p, 2
  %r = add i32 %p, %w
  ret i32 %r
}

; Section 6: computed in both arms, not before. Neither arm dominates the
; join, so nothing is replaced: this is partial redundancy elimination's
; job (next lesson).
; CHECK-LABEL: define i32 @diamond_for_pre(
; CHECK:       join:
; CHECK-NEXT:    %t3 = add i32 %a, %b
; CHECK-NEXT:    ret i32 %t3
define i32 @diamond_for_pre(i32 %a, i32 %b, i1 %c) {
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

; Section 3: %q has the same inputs, edge by edge, as %p: redundant.
; CHECK-LABEL: define i32 @redundant_phis(
; CHECK:       join:
; CHECK-NEXT:    %p = phi i32 [ %a, %entry ], [ %b, %other ]
; CHECK-NEXT:    %r = add i32 %p, %p
; CHECK-NEXT:    ret i32 %r
define i32 @redundant_phis(i32 %a, i32 %b, i1 %c) {
entry:
  br i1 %c, label %join, label %other
other:
  br label %join
join:
  %p = phi i32 [ %a, %entry ], [ %b, %other ]
  %q = phi i32 [ %a, %entry ], [ %b, %other ]
  %r = add i32 %p, %q
  ret i32 %r
}

; Section 3: the back-edge inputs are not numbered when the header is
; visited, so %i and %j each get a number of their own (pessimistic), and
; nothing in the loop is merged. Optimistic GVN, at the end of the layer,
; proves them equal.
; CHECK-LABEL: define i32 @loop_counters(
; CHECK:       loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %j = phi i32 [ 0, %entry ], [ %j.next, %loop ]
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %j.next = add i32 %j, 1
define i32 @loop_counters(i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %j = phi i32 [ 0, %entry ], [ %j.next, %loop ]
  %i.next = add i32 %i, 1
  %j.next = add i32 %j, 1
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  %r = sub i32 %i.next, %j.next
  ret i32 %r
}

; Section 4: %next's single predecessor is its tree parent, so the load from
; %p is still known there. %join has two predecessors and %then stores
; through %q, which may alias %p: %join's load stays.
; CHECK-LABEL: define i32 @loads(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %l1 = load i32, ptr %p, align 4
; CHECK-NEXT:    br label %next
; CHECK-EMPTY:
; CHECK-NEXT:  next:
; CHECK-NEXT:    br i1 %c, label %then, label %join
; CHECK-EMPTY:
; CHECK-NEXT:  then:
; CHECK-NEXT:    store i32 0, ptr %q, align 4
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    %l3 = load i32, ptr %p, align 4
; CHECK-NEXT:    %r = add i32 %l1, %l3
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @loads(ptr %p, ptr %q, i1 %c) {
entry:
  %l1 = load i32, ptr %p
  br label %next
next:
  %l2 = load i32, ptr %p
  br i1 %c, label %then, label %join
then:
  store i32 0, ptr %q
  br label %join
join:
  %l3 = load i32, ptr %p
  %r = add i32 %l2, %l3
  ret i32 %r
}

; LocalValueNumbering.h, section 4, across blocks: the leader in %entry
; loses its nsw because the replaced add in %next had none.
; CHECK-LABEL: define i32 @flags(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %t1 = add i32 %a, %b
define i32 @flags(i32 %a, i32 %b) {
entry:
  %t1 = add nsw i32 %a, %b
  br label %next
next:
  %t2 = add i32 %a, %b
  %r = mul i32 %t1, %t2
  ret i32 %r
}
