; RUN: opt -load-pass-plugin=%compalgo_plugin \
; RUN:   -passes='print<edge-classification>' -disable-output %s 2>&1 \
; RUN:   | FileCheck %s

; Edges are printed in the order DFS looks at them; successors are explored
; in terminator order. The CHECK-NOT after each function makes sure no edge
; beyond the expected ones is printed for it.

; The worked example from EdgeClassification.h: all four kinds in one CFG,
;   if (p) { do { if (q) b(); } while (r); } else d();
; CHECK-LABEL: Edge classification for function 'worked_example':
; CHECK-NEXT:    %entry -> %a: tree
; CHECK-NEXT:    %a -> %b: tree
; CHECK-NEXT:    %b -> %c: tree
; CHECK-NEXT:    %c -> %a: back
; CHECK-NEXT:    %c -> %exit: tree
; CHECK-NEXT:    %a -> %c: forward
; CHECK-NEXT:    %entry -> %d: tree
; CHECK-NEXT:    %d -> %exit: cross
; CHECK-NOT:     ->
define void @worked_example(i1 %p, i1 %q, i1 %r) {
entry:
  br i1 %p, label %a, label %d
a:
  br i1 %q, label %b, label %c
b:
  br label %c
c:
  br i1 %r, label %a, label %exit
d:
  br label %exit
exit:
  ret void
}

; Same CFG with a's successors swapped: a -> c is now the tree edge, and
; b -> c turns into a cross edge. The back edge stays the same, since this
; CFG is reducible.
; CHECK-LABEL: Edge classification for function 'worked_example_swapped':
; CHECK-NEXT:    %entry -> %a: tree
; CHECK-NEXT:    %a -> %c: tree
; CHECK-NEXT:    %c -> %a: back
; CHECK-NEXT:    %c -> %exit: tree
; CHECK-NEXT:    %a -> %b: tree
; CHECK-NEXT:    %b -> %c: cross
; CHECK-NEXT:    %entry -> %d: tree
; CHECK-NEXT:    %d -> %exit: cross
; CHECK-NOT:     ->
define void @worked_example_swapped(i1 %p, i1 %q, i1 %r) {
entry:
  br i1 %p, label %a, label %d
a:
  br i1 %q, label %c, label %b
b:
  br label %c
c:
  br i1 %r, label %a, label %exit
d:
  br label %exit
exit:
  ret void
}

; Straight-line code: every edge is a tree edge.
; CHECK-LABEL: Edge classification for function 'linear':
; CHECK-NEXT:    %entry -> %a: tree
; CHECK-NEXT:    %a -> %exit: tree
; CHECK-NOT:     ->
define void @linear() {
entry:
  br label %a
a:
  br label %exit
exit:
  ret void
}

; if/else: the second edge into the join block is a cross edge, because
; join was finished while exploring the 'then' side.
; CHECK-LABEL: Edge classification for function 'diamond':
; CHECK-NEXT:    %entry -> %then: tree
; CHECK-NEXT:    %then -> %join: tree
; CHECK-NEXT:    %entry -> %else: tree
; CHECK-NEXT:    %else -> %join: cross
; CHECK-NOT:     ->
define void @diamond(i1 %c) {
entry:
  br i1 %c, label %then, label %else
then:
  br label %join
else:
  br label %join
join:
  ret void
}

; A while loop: the latch -> header edge is the back edge.
; CHECK-LABEL: Edge classification for function 'while_loop':
; CHECK-NEXT:    %entry -> %header: tree
; CHECK-NEXT:    %header -> %body: tree
; CHECK-NEXT:    %body -> %header: back
; CHECK-NEXT:    %header -> %exit: tree
; CHECK-NOT:     ->
define void @while_loop(i1 %c) {
entry:
  br label %header
header:
  br i1 %c, label %body, label %exit
body:
  br label %header
exit:
  ret void
}

; A self-loop is a back edge: its target is the active node itself.
; CHECK-LABEL: Edge classification for function 'self_loop':
; CHECK-NEXT:    %entry -> %loop: tree
; CHECK-NEXT:    %loop -> %loop: back
; CHECK-NEXT:    %loop -> %exit: tree
; CHECK-NOT:     ->
define void @self_loop(i1 %c) {
entry:
  br label %loop
loop:
  br i1 %c, label %loop, label %exit
exit:
  ret void
}

; Nested loops: one back edge per loop, each to its own header.
; CHECK-LABEL: Edge classification for function 'nested_loops':
; CHECK-NEXT:    %entry -> %outer: tree
; CHECK-NEXT:    %outer -> %inner: tree
; CHECK-NEXT:    %inner -> %inner: back
; CHECK-NEXT:    %inner -> %outer.latch: tree
; CHECK-NEXT:    %outer.latch -> %outer: back
; CHECK-NEXT:    %outer.latch -> %exit: tree
; CHECK-NOT:     ->
define void @nested_loops(i1 %c1, i1 %c2) {
entry:
  br label %outer
outer:
  br label %inner
inner:
  br i1 %c1, label %inner, label %outer.latch
outer.latch:
  br i1 %c2, label %outer, label %exit
exit:
  ret void
}

; Irreducible: the a <-> b cycle can be entered at a or at b. Which edge of
; the cycle is "back" depends on the order DFS explores entry's successors.
; CHECK-LABEL: Edge classification for function 'irreducible_a_first':
; CHECK-NEXT:    %entry -> %a: tree
; CHECK-NEXT:    %a -> %b: tree
; CHECK-NEXT:    %b -> %a: back
; CHECK-NEXT:    %b -> %exit: tree
; CHECK-NEXT:    %a -> %exit: forward
; CHECK-NEXT:    %entry -> %b: forward
; CHECK-NOT:     ->
define void @irreducible_a_first(i1 %c) {
entry:
  br i1 %c, label %a, label %b
a:
  br i1 %c, label %b, label %exit
b:
  br i1 %c, label %a, label %exit
exit:
  ret void
}

; CHECK-LABEL: Edge classification for function 'irreducible_b_first':
; CHECK-NEXT:    %entry -> %b: tree
; CHECK-NEXT:    %b -> %a: tree
; CHECK-NEXT:    %a -> %b: back
; CHECK-NEXT:    %a -> %exit: tree
; CHECK-NEXT:    %b -> %exit: forward
; CHECK-NEXT:    %entry -> %a: forward
; CHECK-NOT:     ->
define void @irreducible_b_first(i1 %c) {
entry:
  br i1 %c, label %b, label %a
a:
  br i1 %c, label %b, label %exit
b:
  br i1 %c, label %a, label %exit
exit:
  ret void
}

; Two edges between the same blocks (both switch cases jump to %a): the
; first discovers %a, so the second is a forward edge to a finished child.
; CHECK-LABEL: Edge classification for function 'duplicate_edges':
; CHECK-NEXT:    %entry -> %exit: tree
; CHECK-NEXT:    %entry -> %a: tree
; CHECK-NEXT:    %a -> %exit: cross
; CHECK-NEXT:    %entry -> %a: forward
; CHECK-NOT:     ->
define void @duplicate_edges(i32 %x) {
entry:
  switch i32 %x, label %exit [
    i32 0, label %a
    i32 1, label %a
  ]
a:
  br label %exit
exit:
  ret void
}

; Edges out of unreachable blocks are never looked at by DFS.
; CHECK-LABEL: Edge classification for function 'unreachable':
; CHECK-NEXT:    %entry -> %exit: tree
; CHECK-NOT:     ->
define void @unreachable() {
entry:
  br label %exit
dead:
  br label %exit
exit:
  ret void
}

; Declarations have no CFG and are skipped.
; CHECK-NOT: Edge classification for function 'decl'
declare void @decl()
