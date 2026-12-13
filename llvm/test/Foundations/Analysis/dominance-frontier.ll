; Both dominance frontier algorithms must give exactly the same output, so
; the same CHECK lines are run against each of them.
;
; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<df-cytron>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s
; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<df-chk>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; Blocks are listed in function order; each frontier is listed in reverse
; postorder. Read "DF(X) = {Y}" as: a variable assigned in X needs a phi in
; Y. The CHECK-NOT after each function makes sure no extra line is printed.

; The worked example from both headers:
;   do { if (p) b(); else c(); } while (q);
; Assignments in b or c meet in d; an assignment in d (or in the header a
; itself) comes around the back edge to the header a.
; CHECK-LABEL: Dominance frontiers for function 'worked_example':
; CHECK-NEXT:    DF(%entry) = {}
; CHECK-NEXT:    DF(%a) = {%a}
; CHECK-NEXT:    DF(%b) = {%d}
; CHECK-NEXT:    DF(%c) = {%d}
; CHECK-NEXT:    DF(%d) = {%a}
; CHECK-NEXT:    DF(%exit) = {}
; CHECK-NOT:     DF(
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

; The if/else from section 1 of DominanceFrontierCytron.h.
; CHECK-LABEL: Dominance frontiers for function 'diamond':
; CHECK-NEXT:    DF(%entry) = {}
; CHECK-NEXT:    DF(%then) = {%join}
; CHECK-NEXT:    DF(%else) = {%join}
; CHECK-NEXT:    DF(%join) = {}
; CHECK-NOT:     DF(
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

; An if without an else: join's predecessors are then and entry. Only then
; has join in its frontier; entry strictly dominates join.
; CHECK-LABEL: Dominance frontiers for function 'if_then':
; CHECK-NEXT:    DF(%entry) = {}
; CHECK-NEXT:    DF(%then) = {%join}
; CHECK-NEXT:    DF(%join) = {}
; CHECK-NOT:     DF(
define void @if_then(i1 %c) {
entry:
  br i1 %c, label %then, label %join
then:
  br label %join
join:
  ret void
}

; A while loop: the header is in its own frontier (it dominates the body,
; which jumps back to it), and so is it in the body's.
; CHECK-LABEL: Dominance frontiers for function 'while_loop':
; CHECK-NEXT:    DF(%entry) = {}
; CHECK-NEXT:    DF(%header) = {%header}
; CHECK-NEXT:    DF(%body) = {%header}
; CHECK-NEXT:    DF(%exit) = {}
; CHECK-NOT:     DF(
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

; A self-loop: the block is in its own frontier.
; CHECK-LABEL: Dominance frontiers for function 'self_loop':
; CHECK-NEXT:    DF(%entry) = {}
; CHECK-NEXT:    DF(%loop) = {%loop}
; CHECK-NEXT:    DF(%exit) = {}
; CHECK-NOT:     DF(
define void @self_loop(i1 %c) {
entry:
  br label %loop
loop:
  br i1 %c, label %loop, label %exit
exit:
  ret void
}

; Nested loops: the inner header's frontier holds both headers (an
; assignment in the inner loop flows around both back edges), and the
; outer.latch's frontier holds the outer header.
; CHECK-LABEL: Dominance frontiers for function 'nested_loops':
; CHECK-NEXT:    DF(%entry) = {}
; CHECK-NEXT:    DF(%outer) = {%outer}
; CHECK-NEXT:    DF(%inner) = {%outer %inner}
; CHECK-NEXT:    DF(%outer.latch) = {%outer}
; CHECK-NEXT:    DF(%exit) = {}
; CHECK-NOT:     DF(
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

; Irreducible: a and b are each in the other's frontier (each can be
; reached without the other), and both have exit in theirs.
; CHECK-LABEL: Dominance frontiers for function 'irreducible':
; CHECK-NEXT:    DF(%entry) = {}
; CHECK-NEXT:    DF(%a) = {%b %exit}
; CHECK-NEXT:    DF(%b) = {%a %exit}
; CHECK-NEXT:    DF(%exit) = {}
; CHECK-NOT:     DF(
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

; Two switch cases jump to a (a duplicate edge): a is still dominated by
; entry, and exit, reachable from entry and from a, is in DF(a) once.
; CHECK-LABEL: Dominance frontiers for function 'duplicate_edges':
; CHECK-NEXT:    DF(%entry) = {}
; CHECK-NEXT:    DF(%a) = {%exit}
; CHECK-NEXT:    DF(%exit) = {}
; CHECK-NOT:     DF(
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

; The unreachable predecessor dead does not make exit a join point: no
; frontier contains exit.
; CHECK-LABEL: Dominance frontiers for function 'unreachable':
; CHECK-NEXT:    DF(%entry) = {}
; CHECK-NEXT:    DF(%a) = {}
; CHECK-NEXT:    DF(%dead): unreachable
; CHECK-NEXT:    DF(%exit) = {}
; CHECK-NOT:     DF(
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
; CHECK-NOT: Dominance frontiers for function 'decl'
declare void @decl()
