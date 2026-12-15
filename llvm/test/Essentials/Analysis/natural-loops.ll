; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<natural-loops>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; Loops are printed outer first (headers in reverse postorder), with blocks
; and exits in reverse postorder. Latches are in the order DFS found their
; back edges.

; The worked example from NaturalLoops.h: the inner loop is a self-loop, and
; has no preheader because %outer also jumps to %exit.
; CHECK-LABEL: Natural loops for function 'worked_example':
; CHECK-NEXT:    loop %outer: depth 1
; CHECK-NEXT:      latches: %latch
; CHECK-NEXT:      blocks: %outer %inner %latch
; CHECK-NEXT:      exits: %exit
; CHECK-NEXT:      preheader: %entry
; CHECK-NEXT:    loop %inner: depth 2, inside loop %outer
; CHECK-NEXT:      latches: %inner
; CHECK-NEXT:      blocks: %inner
; CHECK-NEXT:      exits: %latch
; CHECK-NEXT:      preheader: none
; CHECK-NOT:     loop
define void @worked_example(i1 %c1, i1 %c2) {
entry:
  br label %outer
outer:
  br i1 %c1, label %inner, label %exit
inner:
  br i1 %c2, label %inner, label %latch
latch:
  br label %outer
exit:
  ret void
}

; while (c) { if (d) continue; ... }: two back edges to the same header
; make one loop with two latches.
; CHECK-LABEL: Natural loops for function 'while_continue':
; CHECK-NEXT:    loop %header: depth 1
; CHECK-NEXT:      latches: %body %rest
; CHECK-NEXT:      blocks: %header %body %rest
; CHECK-NEXT:      exits: %exit
; CHECK-NEXT:      preheader: %entry
; CHECK-NOT:     loop
define void @while_continue(i1 %c, i1 %d) {
entry:
  br label %header
header:
  br i1 %c, label %body, label %exit
body:
  br i1 %d, label %header, label %rest
rest:
  br label %header
exit:
  ret void
}

; Two loops one after the other: both at depth 1. The second loop has two
; exits, and the first loop's exit is the second loop's preheader.
; CHECK-LABEL: Natural loops for function 'siblings':
; CHECK-NEXT:    loop %l1: depth 1
; CHECK-NEXT:      latches: %l1
; CHECK-NEXT:      blocks: %l1
; CHECK-NEXT:      exits: %mid
; CHECK-NEXT:      preheader: %entry
; CHECK-NEXT:    loop %l2: depth 1
; CHECK-NEXT:      latches: %l2.latch
; CHECK-NEXT:      blocks: %l2 %l2.latch
; CHECK-NEXT:      exits: %early %exit
; CHECK-NEXT:      preheader: %mid
; CHECK-NOT:     loop
define void @siblings(i1 %c) {
entry:
  br label %l1
l1:
  br i1 %c, label %l1, label %mid
mid:
  br label %l2
l2:
  br i1 %c, label %l2.latch, label %early
l2.latch:
  br i1 %c, label %l2, label %exit
early:
  ret void
exit:
  ret void
}

; The header is entered from two blocks outside the loop: no preheader.
; CHECK-LABEL: Natural loops for function 'two_entries_to_header':
; CHECK-NEXT:    loop %header: depth 1
; CHECK-NEXT:      latches: %header
; CHECK-NEXT:      blocks: %header
; CHECK-NEXT:      exits: %exit
; CHECK-NEXT:      preheader: none
; CHECK-NOT:     loop
define void @two_entries_to_header(i1 %c) {
entry:
  br i1 %c, label %a, label %b
a:
  br label %header
b:
  br label %header
header:
  br i1 %c, label %header, label %exit
exit:
  ret void
}

; The irreducible example from section 4: a cycle entered at %a and at %b.
; b -> a is retreating, but %a does not dominate %b, so it is no loop.
; CHECK-LABEL: Natural loops for function 'irreducible':
; CHECK-NEXT:    no loops
; CHECK-NEXT:    irreducible: %b -> %a closes a cycle, but %a does not dominate %b
; CHECK-NOT:     loop
define void @irreducible(i1 %c) {
entry:
  br i1 %c, label %a, label %b
a:
  br i1 %c, label %b, label %exit
b:
  br label %a
exit:
  ret void
}

; Straight-line code and a diamond: no cycles at all.
; CHECK-LABEL: Natural loops for function 'no_loops':
; CHECK-NEXT:    no loops
; CHECK-NOT:     irreducible
define void @no_loops(i1 %c) {
entry:
  br i1 %c, label %a, label %b
a:
  br label %join
b:
  br label %join
join:
  ret void
}
