; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<scc>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; SCCs are printed sinks first (reverse topological order of the
; condensation), each with its nodes in DFS discovery order (root first).
; The CHECK-NOT after each function makes sure no extra SCC is printed.

; The worked example from SCC.h: a loop with two latches, guarded by an if.
; b -> a is a cross edge into a still-pending node (it must count), and
; s -> exit is an edge into a finished SCC (it must be ignored).
; CHECK-LABEL: SCCs for function 'worked_example' (sinks first):
; CHECK-NEXT:    SCC 0: %exit
; CHECK-NEXT:    SCC 1: %h %a %b (cycle)
; CHECK-NEXT:    SCC 2: %s
; CHECK-NEXT:    SCC 3: %entry
; CHECK-NOT:     SCC
define void @worked_example(i1 %p, i1 %q) {
entry:
  br i1 %p, label %h, label %s
h:
  br i1 %q, label %a, label %b
a:
  br label %h
b:
  br i1 %q, label %a, label %exit
s:
  br label %exit
exit:
  ret void
}

; The example from section 1 of SCC.h: the loop is one SCC.
; CHECK-LABEL: SCCs for function 'while_loop' (sinks first):
; CHECK-NEXT:    SCC 0: %exit
; CHECK-NEXT:    SCC 1: %header %body (cycle)
; CHECK-NEXT:    SCC 2: %entry
; CHECK-NOT:     SCC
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

; No cycles: every block is a trivial SCC of its own.
; CHECK-LABEL: SCCs for function 'linear' (sinks first):
; CHECK-NEXT:    SCC 0: %exit
; CHECK-NEXT:    SCC 1: %a
; CHECK-NEXT:    SCC 2: %entry
; CHECK-NOT:     SCC
define void @linear() {
entry:
  br label %a
a:
  br label %exit
exit:
  ret void
}

; else -> join is an edge into the finished SCC {join}: ignored, so else is
; correctly found to be a root of its own.
; CHECK-LABEL: SCCs for function 'diamond' (sinks first):
; CHECK-NEXT:    SCC 0: %join
; CHECK-NEXT:    SCC 1: %then
; CHECK-NEXT:    SCC 2: %else
; CHECK-NEXT:    SCC 3: %entry
; CHECK-NOT:     SCC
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

; A single block with an edge to itself is a trivial SCC that is a cycle.
; CHECK-LABEL: SCCs for function 'self_loop' (sinks first):
; CHECK-NEXT:    SCC 0: %exit
; CHECK-NEXT:    SCC 1: %loop (cycle)
; CHECK-NEXT:    SCC 2: %entry
; CHECK-NOT:     SCC
define void @self_loop(i1 %c) {
entry:
  br label %loop
loop:
  br i1 %c, label %loop, label %exit
exit:
  ret void
}

; Nested loops form ONE SCC: the inner loop's blocks can reach the outer
; loop's blocks and back.
; CHECK-LABEL: SCCs for function 'nested_loops' (sinks first):
; CHECK-NEXT:    SCC 0: %exit
; CHECK-NEXT:    SCC 1: %outer %inner %outer.latch (cycle)
; CHECK-NEXT:    SCC 2: %entry
; CHECK-NOT:     SCC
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

; Two loops one after the other are two SCCs; sinks first means the second
; loop is printed before the first.
; CHECK-LABEL: SCCs for function 'sequential_loops' (sinks first):
; CHECK-NEXT:    SCC 0: %exit
; CHECK-NEXT:    SCC 1: %loop2 (cycle)
; CHECK-NEXT:    SCC 2: %mid
; CHECK-NEXT:    SCC 3: %loop1 (cycle)
; CHECK-NEXT:    SCC 4: %entry
; CHECK-NOT:     SCC
define void @sequential_loops(i1 %c) {
entry:
  br label %loop1
loop1:
  br i1 %c, label %loop1, label %mid
mid:
  br label %loop2
loop2:
  br i1 %c, label %loop2, label %exit
exit:
  ret void
}

; Irreducible: the a <-> b cycle has two entry points, so it is not a
; natural loop, but it is still one SCC.
; CHECK-LABEL: SCCs for function 'irreducible' (sinks first):
; CHECK-NEXT:    SCC 0: %exit
; CHECK-NEXT:    SCC 1: %a %b (cycle)
; CHECK-NEXT:    SCC 2: %entry
; CHECK-NOT:     SCC
define void @irreducible(i1 %c) {
entry:
  br i1 %c, label %a, label %b
a:
  br i1 %c, label %b, label %exit
b:
  br i1 %c, label %a, label %exit
exit:
  ret void
}

; Blocks unreachable from the entry are in no SCC, even if they loop.
; CHECK-LABEL: SCCs for function 'unreachable' (sinks first):
; CHECK-NEXT:    SCC 0: %exit
; CHECK-NEXT:    SCC 1: %entry
; CHECK-NOT:     SCC
define void @unreachable(i1 %c) {
entry:
  br label %exit
dead:
  br i1 %c, label %dead, label %exit
exit:
  ret void
}

; Declarations have no CFG and are skipped.
; CHECK-NOT: SCCs for function 'decl'
declare void @decl()
