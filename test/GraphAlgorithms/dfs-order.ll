; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<dfs-order>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; Successors are explored in terminator order, as in a recursive DFS.

; CHECK-LABEL: DFS orderings for function 'linear':
; CHECK-NEXT:    preorder: %entry %a %b
; CHECK-NEXT:    postorder: %b %a %entry
; CHECK-NEXT:    rpo: %entry %a %b
define void @linear() {
entry:
  br label %a
a:
  br label %b
b:
  ret void
}

; CHECK-LABEL: DFS orderings for function 'diamond':
; CHECK-NEXT:    preorder: %entry %then %join %else
; CHECK-NEXT:    postorder: %join %then %else %entry
; CHECK-NEXT:    rpo: %entry %else %then %join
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

; The back edge latch->header does not revisit header; RPO is still a
; topological order of the forward edges.
; CHECK-LABEL: DFS orderings for function 'loop':
; CHECK-NEXT:    preorder: %entry %header %body %latch %exit
; CHECK-NEXT:    postorder: %exit %latch %body %header %entry
; CHECK-NEXT:    rpo: %entry %header %body %latch %exit
define void @loop(i1 %c1, i1 %c2) {
entry:
  br label %header
header:
  br i1 %c1, label %body, label %exit
body:
  br label %latch
latch:
  br i1 %c2, label %header, label %exit
exit:
  ret void
}

; CHECK-LABEL: DFS orderings for function 'self_loop':
; CHECK-NEXT:    preorder: %entry %loop %exit
; CHECK-NEXT:    postorder: %exit %loop %entry
; CHECK-NEXT:    rpo: %entry %loop %exit
define void @self_loop(i1 %c) {
entry:
  br label %loop
loop:
  br i1 %c, label %loop, label %exit
exit:
  ret void
}

; switch successor order: default first, then the cases.
; CHECK-LABEL: DFS orderings for function 'switch':
; CHECK-NEXT:    preorder: %entry %default %a %b
; CHECK-NEXT:    postorder: %default %b %a %entry
; CHECK-NEXT:    rpo: %entry %a %b %default
define void @switch(i32 %x) {
entry:
  switch i32 %x, label %default [
    i32 0, label %a
    i32 1, label %b
  ]
a:
  br label %b
b:
  br label %default
default:
  ret void
}

; Irreducible: the a<->b cycle has two entries.
; CHECK-LABEL: DFS orderings for function 'irreducible':
; CHECK-NEXT:    preorder: %entry %a %b %exit
; CHECK-NEXT:    postorder: %exit %b %a %entry
; CHECK-NEXT:    rpo: %entry %a %b %exit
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

; Blocks not reachable from entry are not part of any ordering.
; CHECK-LABEL: DFS orderings for function 'unreachable':
; CHECK-NEXT:    preorder: %entry %exit
; CHECK-NEXT:    postorder: %exit %entry
; CHECK-NEXT:    rpo: %entry %exit
; CHECK-NEXT:    unreachable: %dead
define void @unreachable() {
entry:
  br label %exit
dead:
  br label %exit
exit:
  ret void
}

; Unnamed blocks are printed by their slot number.
; CHECK-LABEL: DFS orderings for function 'unnamed':
; CHECK-NEXT:    preorder: %0 %1
; CHECK-NEXT:    postorder: %1 %0
; CHECK-NEXT:    rpo: %0 %1
define void @unnamed() {
  br label %1
1:
  ret void
}

; Declarations have no CFG and are skipped.
; CHECK-NOT: DFS orderings for function 'decl'
declare void @decl()
