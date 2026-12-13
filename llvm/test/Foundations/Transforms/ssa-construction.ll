; Both flavors run on the same input. Where they agree the lines use the
; CHECK prefix; PRUNED and MINIMAL lines show where they differ (dead phis).
;
; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=ssa-construction \
; RUN:   -S %s | FileCheck %s --check-prefixes=CHECK,PRUNED
; RUN: opt -load-pass-plugin=%compalgo_plugin \
; RUN:   -passes=ssa-construction-minimal -S %s \
; RUN:   | FileCheck %s --check-prefixes=CHECK,MINIMAL

; The worked example from SSAConstruction.h:
;   int sum(int n) { int s = 0; for (int i = 0; i < n; ++i) s += i;
;                    return s; }
; Both variables are written in entry and body, so both get a phi in the
; loop header (DF+ of {entry, body} is {header}).
define i32 @worked_example(i32 %n) {
; CHECK-LABEL: define i32 @worked_example(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %header
; CHECK:       header:
; CHECK-NEXT:    %s.0 = phi i32 [ 0, %entry ], [ %add, %body ]
; CHECK-NEXT:    %i.0 = phi i32 [ 0, %entry ], [ %inc, %body ]
; CHECK-NEXT:    %c = icmp slt i32 %i.0, %n
; CHECK-NEXT:    br i1 %c, label %body, label %exit
; CHECK:       body:
; CHECK-NEXT:    %add = add i32 %s.0, %i.0
; CHECK-NEXT:    %inc = add i32 %i.0, 1
; CHECK-NEXT:    br label %header
; CHECK:       exit:
; CHECK-NEXT:    ret i32 %s.0
;
entry:
  %s = alloca i32
  %i = alloca i32
  store i32 0, ptr %s
  store i32 0, ptr %i
  br label %header
header:
  %i1 = load i32, ptr %i
  %c = icmp slt i32 %i1, %n
  br i1 %c, label %body, label %exit
body:
  %s1 = load i32, ptr %s
  %i2 = load i32, ptr %i
  %add = add i32 %s1, %i2
  store i32 %add, ptr %s
  %i3 = load i32, ptr %i
  %inc = add i32 %i3, 1
  store i32 %inc, ptr %i
  br label %header
exit:
  %s2 = load i32, ptr %s
  ret i32 %s2
}

; Why DF must be iterated (section 3): x is written in entry and in then,
; inside a loop. DF(then) = {join} gives a phi in join; that phi is a new
; definition, and DF(join) = {header}, so header needs a phi too. Placing
; phis at DF of the stores only would miss %x.0.
;   int x = 0; for (...) { if (c) x = 1; } return x;
define i32 @iterated_frontier(i1 %c, i1 %more) {
; CHECK-LABEL: define i32 @iterated_frontier(
; CHECK:       header:
; CHECK-NEXT:    %x.0 = phi i32 [ 0, %entry ], [ %x.1, %join ]
; CHECK-NEXT:    br i1 %c, label %then, label %join
; CHECK:       then:
; CHECK-NEXT:    br label %join
; CHECK:       join:
; CHECK-NEXT:    %x.1 = phi i32 [ %x.0, %header ], [ 1, %then ]
; CHECK-NEXT:    br i1 %more, label %header, label %exit
; CHECK:       exit:
; CHECK-NEXT:    ret i32 %x.1
;
entry:
  %x = alloca i32
  store i32 0, ptr %x
  br label %header
header:
  br i1 %c, label %then, label %join
then:
  store i32 1, ptr %x
  br label %join
join:
  br i1 %more, label %header, label %exit
exit:
  %v = load i32, ptr %x
  ret i32 %v
}

; Why the stacks are popped when leaving a block (section 5): left and
; right are siblings in the dominator tree, and left is visited first. Its
; store must not leak into right, which must still see entry's value.
define i32 @sibling_blocks(i1 %c, i32 %a) {
; CHECK-LABEL: define i32 @sibling_blocks(
; CHECK:       left:
; CHECK-NEXT:    %v = add i32 %a, 1
; CHECK-NEXT:    ret i32 %v
; CHECK:       right:
; CHECK-NEXT:    ret i32 %a
;
entry:
  %x = alloca i32
  store i32 %a, ptr %x
  br i1 %c, label %right, label %left
left:
  %v = add i32 %a, 1
  store i32 %v, ptr %x
  %l = load i32, ptr %x
  ret i32 %l
right:
  %r = load i32, ptr %x
  ret i32 %r
}

; The if/else from section 1: m = a or m = b, merged by a phi in join. The
; operands are added in dominator tree order (else is visited before then).
define i32 @if_else(i1 %c, i32 %a, i32 %b) {
; CHECK-LABEL: define i32 @if_else(
; CHECK:       join:
; CHECK-NEXT:    %m.0 = phi i32 [ %b, %else ], [ %a, %then ]
; CHECK-NEXT:    ret i32 %m.0
;
entry:
  %m = alloca i32
  br i1 %c, label %then, label %else
then:
  store i32 %a, ptr %m
  br label %join
else:
  store i32 %b, ptr %m
  br label %join
join:
  %v = load i32, ptr %m
  ret i32 %v
}

; Minimal vs pruned (section 4): t is written and read in each branch but
; never read after the join. Minimal SSA still puts a (dead) phi there,
; after the phi already in join; pruned SSA does not, because t is not live
; at the start of join.
define i32 @dead_temporary(i1 %c, i32 %a, i32 %b) {
; CHECK-LABEL: define i32 @dead_temporary(
; CHECK:       then:
; CHECK-NEXT:    %x = mul i32 %a, %a
; CHECK:       else:
; CHECK-NEXT:    %y = mul i32 %b, %b
; CHECK:       join:
; MINIMAL-NEXT:  %r = phi i32 [ %x, %then ], [ %y, %else ]
; MINIMAL-NEXT:  %t.0 = phi i32 [ %b, %else ], [ %a, %then ]
; PRUNED-NEXT:   %r = phi i32 [ %x, %then ], [ %y, %else ]
; CHECK-NEXT:    ret i32 %r
;
entry:
  %t = alloca i32
  br i1 %c, label %then, label %else
then:
  store i32 %a, ptr %t
  %t1 = load i32, ptr %t
  %x = mul i32 %t1, %t1
  br label %join
else:
  store i32 %b, ptr %t
  %t2 = load i32, ptr %t
  %y = mul i32 %t2, %t2
  br label %join
join:
  %r = phi i32 [ %x, %then ], [ %y, %else ]
  ret i32 %r
}

; Read before any write on one path: the value from entry is undef (the
; bottom of the renaming stack).
define i32 @maybe_uninitialized(i1 %c) {
; CHECK-LABEL: define i32 @maybe_uninitialized(
; CHECK:       join:
; CHECK-NEXT:    %x.0 = phi i32 [ undef, %entry ], [ 5, %then ]
; CHECK-NEXT:    ret i32 %x.0
;
entry:
  %x = alloca i32
  br i1 %c, label %then, label %join
then:
  store i32 5, ptr %x
  br label %join
join:
  %v = load i32, ptr %x
  ret i32 %v
}

; Written once and read after: the store dominates every load, so no phi
; is needed at all; the load simply becomes the stored value.
define i32 @single_store(i32 %n, i1 %c) {
; CHECK-LABEL: define i32 @single_store(
; CHECK-NOT:     phi
; CHECK:       join:
; CHECK-NEXT:    ret i32 %n
;
entry:
  %n.addr = alloca i32
  store i32 %n, ptr %n.addr
  br i1 %c, label %then, label %join
then:
  br label %join
join:
  %v = load i32, ptr %n.addr
  ret i32 %v
}

; Two switch cases jump to the same block: the phi has one operand per
; edge, so two operands from entry.
define i32 @duplicate_edges(i32 %k) {
; CHECK-LABEL: define i32 @duplicate_edges(
; CHECK:       join:
; CHECK-NEXT:    %r.0 = phi i32 [ 0, %entry ], [ 0, %entry ], [ 1, %other ]
; CHECK-NEXT:    ret i32 %r.0
;
entry:
  %r = alloca i32
  store i32 0, ptr %r
  switch i32 %k, label %other [
    i32 0, label %join
    i32 1, label %join
  ]
other:
  store i32 1, ptr %r
  br label %join
join:
  %v = load i32, ptr %r
  ret i32 %v
}

; An unreachable predecessor still needs a phi operand: poison. Its own
; load becomes poison and its store disappears.
define i32 @unreachable_predecessor(i1 %c) {
; CHECK-LABEL: define i32 @unreachable_predecessor(
; CHECK:       dead:
; CHECK-NEXT:    %d = add i32 poison, 1
; CHECK-NEXT:    br label %join
; CHECK:       join:
; CHECK-NEXT:    %x.0 = phi i32 [ 1, %entry ], [ 2, %then ], [ poison, %dead ]
; CHECK-NEXT:    ret i32 %x.0
;
entry:
  %x = alloca i32
  store i32 1, ptr %x
  br i1 %c, label %then, label %join
then:
  store i32 2, ptr %x
  br label %join
dead:
  %v.dead = load i32, ptr %x
  %d = add i32 %v.dead, 1
  store i32 %d, ptr %x
  br label %join
join:
  %v = load i32, ptr %x
  ret i32 %v
}

declare void @sink(ptr)

; Section 2: an alloca whose address escapes (passed to a call) or that is
; accessed with a volatile load stays in memory, untouched.
define i32 @not_promotable(i32 %n) {
; CHECK-LABEL: define i32 @not_promotable(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %escapes = alloca i32
; CHECK-NEXT:    %volatile = alloca i32
; CHECK-NEXT:    store i32 %n, ptr %escapes
; CHECK-NEXT:    call void @sink(ptr %escapes)
; CHECK-NEXT:    store i32 %n, ptr %volatile
; CHECK-NEXT:    %v = load volatile i32, ptr %volatile
; CHECK-NEXT:    ret i32 %v
;
entry:
  %escapes = alloca i32
  %volatile = alloca i32
  store i32 %n, ptr %escapes
  call void @sink(ptr %escapes)
  store i32 %n, ptr %volatile
  %v = load volatile i32, ptr %volatile
  ret i32 %v
}
