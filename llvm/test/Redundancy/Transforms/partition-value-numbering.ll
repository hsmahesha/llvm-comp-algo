; RUN: opt -load-pass-plugin=%compalgo_plugin \
; RUN:   -passes=partition-value-numbering -S %s | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT. In builds with
; assertions enabled, the pass checks that the final partition is
; consistent, and verifies the IR it produces.

declare i32 @g()

; PartitionValueNumbering.h, section 2: dom-value-numbering.ll's
; loop_counters, which DVN leaves alone. Assumed equal, %i and %j are never
; proved different, so %j and %j.next go. The sub is not folded to 0:
; partitioning knows no identities (section 5).
; CHECK-LABEL: define i32 @loop_counters(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    %r = sub i32 %i.next, %i.next
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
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

; Section 2: the adds split (1 vs 2), then the phis (different back-edge
; inputs). Nothing is merged.
; CHECK-LABEL: define i32 @different_steps(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %j = phi i32 [ 0, %entry ], [ %j.next, %loop ]
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %j.next = add i32 %j, 2
; CHECK-NEXT:    %done = icmp eq i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    %r = sub i32 %i.next, %j.next
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @different_steps(i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %j = phi i32 [ 0, %entry ], [ %j.next, %loop ]
  %i.next = add i32 %i, 1
  %j.next = add i32 %j, 2
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  %r = sub i32 %i.next, %j.next
  ret i32 %r
}

; Section 2a: %p and %q have the same inputs, but merge different paths
; (%c vs %d), so a phi's block is part of its class.
; CHECK-LABEL: define i32 @phis_in_different_blocks(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %l1, label %r1
; CHECK-EMPTY:
; CHECK-NEXT:  l1:
; CHECK-NEXT:    br label %m1
; CHECK-EMPTY:
; CHECK-NEXT:  r1:
; CHECK-NEXT:    br label %m1
; CHECK-EMPTY:
; CHECK-NEXT:  m1:
; CHECK-NEXT:    %p = phi i32 [ %a, %l1 ], [ %b, %r1 ]
; CHECK-NEXT:    br i1 %d, label %l2, label %r2
; CHECK-EMPTY:
; CHECK-NEXT:  l2:
; CHECK-NEXT:    br label %m2
; CHECK-EMPTY:
; CHECK-NEXT:  r2:
; CHECK-NEXT:    br label %m2
; CHECK-EMPTY:
; CHECK-NEXT:  m2:
; CHECK-NEXT:    %q = phi i32 [ %a, %l2 ], [ %b, %r2 ]
; CHECK-NEXT:    %r = sub i32 %p, %q
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @phis_in_different_blocks(i32 %a, i32 %b, i1 %c, i1 %d) {
entry:
  br i1 %c, label %l1, label %r1
l1:
  br label %m1
r1:
  br label %m1
m1:
  %p = phi i32 [ %a, %l1 ], [ %b, %r1 ]
  br i1 %d, label %l2, label %r2
l2:
  br label %m2
r2:
  br label %m2
m2:
  %q = phi i32 [ %a, %l2 ], [ %b, %r2 ]
  %r = sub i32 %p, %q
  ret i32 %r
}

; dom-value-numbering.ll's worked example, roughly: the arms' adds join
; %t1's class (commutative operands sorted) and %t1 loses nsw, because %t2
; had none (section 3). But phi [%t1, %t1] stays: "all inputs equal" is
; not structural. DVN removes it; neither algorithm is stronger.
; CHECK-LABEL: define i32 @diamond(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %t1 = add i32 %a, %b
; CHECK-NEXT:    br i1 %c, label %then, label %else
; CHECK-EMPTY:
; CHECK-NEXT:  then:
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  else:
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    %p = phi i32 [ %t1, %then ], [ %t1, %else ]
; CHECK-NEXT:    %r = mul i32 %p, %t1
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @diamond(i32 %a, i32 %b, i1 %c) {
entry:
  %t1 = add nsw i32 %a, %b
  br i1 %c, label %then, label %else
then:
  %t2 = add i32 %b, %a
  br label %join
else:
  %t3 = add nsw i32 %a, %b
  br label %join
join:
  %p = phi i32 [ %t2, %then ], [ %t3, %else ]
  %r = mul i32 %p, %t1
  ret i32 %r
}

; Section 5: no folding (add 2, 3 is not 5, so %m and %n differ) and no
; identities (add %x, 0 stays). local-value-numbering.ll's folding test
; reduces all of this.
; CHECK-LABEL: define i32 @no_folding(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %k = add i32 2, 3
; CHECK-NEXT:    %m = mul i32 %x, %k
; CHECK-NEXT:    %n = mul i32 %x, 5
; CHECK-NEXT:    %z = add i32 %x, 0
; CHECK-NEXT:    %r = sub i32 %m, %n
; CHECK-NEXT:    %s = add i32 %r, %z
; CHECK-NEXT:    ret i32 %s
; CHECK-NEXT:  }
define i32 @no_folding(i32 %x) {
entry:
  %k = add i32 2, 3
  %m = mul i32 %x, %k
  %n = mul i32 %x, 5
  %z = add i32 %x, 0
  %r = sub i32 %m, %n
  %s = add i32 %r, %z
  ret i32 %s
}

; Section 6: loads and calls are never congruent.
; CHECK-LABEL: define i32 @memory(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %l1 = load i32, ptr %p, align 4
; CHECK-NEXT:    %l2 = load i32, ptr %p, align 4
; CHECK-NEXT:    %c1 = call i32 @g()
; CHECK-NEXT:    %c2 = call i32 @g()
; CHECK-NEXT:    %s1 = add i32 %l1, %l2
; CHECK-NEXT:    %s2 = add i32 %c1, %c2
; CHECK-NEXT:    %r = add i32 %s1, %s2
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @memory(ptr %p) {
entry:
  %l1 = load i32, ptr %p
  %l2 = load i32, ptr %p
  %c1 = call i32 @g()
  %c2 = call i32 @g()
  %s1 = add i32 %l1, %l2
  %s2 = add i32 %c1, %c2
  %r = add i32 %s1, %s2
  ret i32 %r
}
