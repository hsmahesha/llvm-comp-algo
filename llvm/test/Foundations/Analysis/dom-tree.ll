; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<dom-tree>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; Each tree node is printed with its level (depth) and DFS interval
; [DFSIn, DFSOut], indented under its idom; children are in reverse
; postorder. A dominates B exactly when B's interval nests inside A's. The
; CHECK-NOT after each function makes sure no extra node is printed.

; The worked example from DomTree.h:
;   do { if (p) b(); else c(); } while (q);
; [7, 8] (exit) nests in [1, 10] (a): a dominates exit. It does not nest in
; [4, 5] (b): b does not dominate exit.
; CHECK-LABEL: Dominator tree for function 'worked_example':
; CHECK-NEXT:    %entry  level 0  [0, 11]
; CHECK-NEXT:      %a  level 1  [1, 10]
; CHECK-NEXT:        %c  level 2  [2, 3]
; CHECK-NEXT:        %b  level 2  [4, 5]
; CHECK-NEXT:        %d  level 2  [6, 9]
; CHECK-NEXT:          %exit  level 3  [7, 8]
; CHECK-NOT:     level
define void @worked_example(i1 %p, i1 %q) {
entry:
  br label %a
a:
  br i1 %p, label %b, label %c
b:
  br label %d
c:
  br label %d
d:
  br i1 %q, label %a, label %exit
exit:
  ret void
}

; join is a child of entry, not of then or else: the dominator tree is not
; a subgraph of the CFG.
; CHECK-LABEL: Dominator tree for function 'diamond':
; CHECK-NEXT:    %entry  level 0  [0, 7]
; CHECK-NEXT:      %else  level 1  [1, 2]
; CHECK-NEXT:      %then  level 1  [3, 4]
; CHECK-NEXT:      %join  level 1  [5, 6]
; CHECK-NOT:     level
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

; Straight-line code: a chain, each interval nested in the one above.
; CHECK-LABEL: Dominator tree for function 'linear':
; CHECK-NEXT:    %entry  level 0  [0, 5]
; CHECK-NEXT:      %a  level 1  [1, 4]
; CHECK-NEXT:        %exit  level 2  [2, 3]
; CHECK-NOT:     level
define void @linear() {
entry:
  br label %a
a:
  br label %exit
exit:
  ret void
}

; A while loop: the header is the parent of both the body and the exit.
; CHECK-LABEL: Dominator tree for function 'while_loop':
; CHECK-NEXT:    %entry  level 0  [0, 7]
; CHECK-NEXT:      %header  level 1  [1, 6]
; CHECK-NEXT:        %exit  level 2  [2, 3]
; CHECK-NEXT:        %body  level 2  [4, 5]
; CHECK-NOT:     level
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

; Nested loops: every block dominates the next, so the tree is a chain
; five levels deep.
; CHECK-LABEL: Dominator tree for function 'nested_loops':
; CHECK-NEXT:    %entry  level 0  [0, 9]
; CHECK-NEXT:      %outer  level 1  [1, 8]
; CHECK-NEXT:        %inner  level 2  [2, 7]
; CHECK-NEXT:          %outer.latch  level 3  [3, 6]
; CHECK-NEXT:            %exit  level 4  [4, 5]
; CHECK-NOT:     level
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

; Irreducible: neither a nor b dominates the other, so both are children of
; entry, as is exit.
; CHECK-LABEL: Dominator tree for function 'irreducible':
; CHECK-NEXT:    %entry  level 0  [0, 7]
; CHECK-NEXT:      %a  level 1  [1, 2]
; CHECK-NEXT:      %b  level 1  [3, 4]
; CHECK-NEXT:      %exit  level 1  [5, 6]
; CHECK-NOT:     level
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

; Unreachable blocks are not in the tree.
; CHECK-LABEL: Dominator tree for function 'unreachable':
; CHECK-NEXT:    %entry  level 0  [0, 5]
; CHECK-NEXT:      %a  level 1  [1, 4]
; CHECK-NEXT:        %exit  level 2  [2, 3]
; CHECK-NOT:     level
define void @unreachable() {
entry:
  br label %a
a:
  br label %exit
dead:
  br label %exit
exit:
  ret void
}

; Declarations have no CFG and are skipped.
; CHECK-NOT: Dominator tree for function 'decl'
declare void @decl()
