; Both dominator algorithms must give exactly the same output, so the same
; CHECK lines are run against each of them.
;
; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<dom-iterative>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s
; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<dom-chk>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; Each block's dominator set is listed from the entry down the dominator
; tree; tree children are listed in reverse postorder. "passes" counts the
; passes of the iteration, including the last one that changed nothing.

; The worked example from DominatorsIterative.h and DominatorsCHK.h:
;   do { if (p) b(); else c(); } while (q);
; d's idom is a, not b or c: d is reached through either branch.
; CHECK-LABEL: Dominators for function 'worked_example':
; CHECK-NEXT:    %entry: idom none, dom {%entry}
; CHECK-NEXT:    %a: idom %entry, dom {%entry %a}
; CHECK-NEXT:    %b: idom %a, dom {%entry %a %b}
; CHECK-NEXT:    %c: idom %a, dom {%entry %a %c}
; CHECK-NEXT:    %d: idom %a, dom {%entry %a %d}
; CHECK-NEXT:    %exit: idom %d, dom {%entry %a %d %exit}
; CHECK-NEXT:    dominator tree:
; CHECK-NEXT:      %entry
; CHECK-NEXT:        %a
; CHECK-NEXT:          %c
; CHECK-NEXT:          %b
; CHECK-NEXT:          %d
; CHECK-NEXT:            %exit
; CHECK-NEXT:    passes: 2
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

; The if/else from section 1 of DominatorsIterative.h: then reaches join
; but does not dominate it, so join's idom is entry.
; CHECK-LABEL: Dominators for function 'diamond':
; CHECK-NEXT:    %entry: idom none, dom {%entry}
; CHECK-NEXT:    %then: idom %entry, dom {%entry %then}
; CHECK-NEXT:    %else: idom %entry, dom {%entry %else}
; CHECK-NEXT:    %join: idom %entry, dom {%entry %join}
; CHECK-NEXT:    dominator tree:
; CHECK-NEXT:      %entry
; CHECK-NEXT:        %else
; CHECK-NEXT:        %then
; CHECK-NEXT:        %join
; CHECK-NEXT:    passes: 2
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

; Straight-line code: the dominator tree is the CFG itself.
; CHECK-LABEL: Dominators for function 'linear':
; CHECK-NEXT:    %entry: idom none, dom {%entry}
; CHECK-NEXT:    %a: idom %entry, dom {%entry %a}
; CHECK-NEXT:    %exit: idom %a, dom {%entry %a %exit}
; CHECK-NEXT:    dominator tree:
; CHECK-NEXT:      %entry
; CHECK-NEXT:        %a
; CHECK-NEXT:          %exit
; CHECK-NEXT:    passes: 2
define void @linear() {
entry:
  br label %a
a:
  br label %exit
exit:
  ret void
}

; A while loop: the header dominates the body and the exit; the back edge
; body -> header goes to a block that dominates its source (a natural
; loop).
; CHECK-LABEL: Dominators for function 'while_loop':
; CHECK-NEXT:    %entry: idom none, dom {%entry}
; CHECK-NEXT:    %header: idom %entry, dom {%entry %header}
; CHECK-NEXT:    %body: idom %header, dom {%entry %header %body}
; CHECK-NEXT:    %exit: idom %header, dom {%entry %header %exit}
; CHECK-NEXT:    dominator tree:
; CHECK-NEXT:      %entry
; CHECK-NEXT:        %header
; CHECK-NEXT:          %exit
; CHECK-NEXT:          %body
; CHECK-NEXT:    passes: 2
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

; Nested loops: each header dominates its loop; the self-loop on inner does
; not affect dominance.
; CHECK-LABEL: Dominators for function 'nested_loops':
; CHECK-NEXT:    %entry: idom none, dom {%entry}
; CHECK-NEXT:    %outer: idom %entry, dom {%entry %outer}
; CHECK-NEXT:    %inner: idom %outer, dom {%entry %outer %inner}
; CHECK-NEXT:    %outer.latch: idom %inner, dom {%entry %outer %inner %outer.latch}
; CHECK-NEXT:    %exit: idom %outer.latch, dom {%entry %outer %inner %outer.latch %exit}
; CHECK-NEXT:    dominator tree:
; CHECK-NEXT:      %entry
; CHECK-NEXT:        %outer
; CHECK-NEXT:          %inner
; CHECK-NEXT:            %outer.latch
; CHECK-NEXT:              %exit
; CHECK-NEXT:    passes: 2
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

; Irreducible: the a <-> b cycle is entered at both a and b, so neither
; dominates the other; both (and exit) are dominated only by entry.
; CHECK-LABEL: Dominators for function 'irreducible':
; CHECK-NEXT:    %entry: idom none, dom {%entry}
; CHECK-NEXT:    %a: idom %entry, dom {%entry %a}
; CHECK-NEXT:    %b: idom %entry, dom {%entry %b}
; CHECK-NEXT:    %exit: idom %entry, dom {%entry %exit}
; CHECK-NEXT:    dominator tree:
; CHECK-NEXT:      %entry
; CHECK-NEXT:        %a
; CHECK-NEXT:        %b
; CHECK-NEXT:        %exit
; CHECK-NEXT:    passes: 2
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

; Why iterate at all: an irreducible cycle n <-> p, entered at n from x and
; at p from q. RPO is entry q x n p exit, so in pass 1 n sees only x (p is not
; visited yet) and gets Dom(n) = {entry x n}, which is wrong: the path
; entry -> q -> p -> n avoids x. Pass 2 sees p and corrects Dom(n) to
; {entry n}; pass 3 confirms. Three passes instead of the usual two.
; CHECK-LABEL: Dominators for function 'irreducible_needs_third_pass':
; CHECK-NEXT:    %entry: idom none, dom {%entry}
; CHECK-NEXT:    %x: idom %entry, dom {%entry %x}
; CHECK-NEXT:    %q: idom %entry, dom {%entry %q}
; CHECK-NEXT:    %n: idom %entry, dom {%entry %n}
; CHECK-NEXT:    %p: idom %entry, dom {%entry %p}
; CHECK-NEXT:    %exit: idom %p, dom {%entry %p %exit}
; CHECK-NEXT:    dominator tree:
; CHECK-NEXT:      %entry
; CHECK-NEXT:        %q
; CHECK-NEXT:        %x
; CHECK-NEXT:        %n
; CHECK-NEXT:        %p
; CHECK-NEXT:          %exit
; CHECK-NEXT:    passes: 3
define void @irreducible_needs_third_pass(i1 %c) {
entry:
  br i1 %c, label %x, label %q
x:
  br label %n
q:
  br label %p
n:
  br label %p
p:
  br i1 %c, label %n, label %exit
exit:
  ret void
}

; Unreachable blocks have no dominators, and an unreachable predecessor
; (dead -> exit) does not affect exit's dominators.
; CHECK-LABEL: Dominators for function 'unreachable':
; CHECK-NEXT:    %entry: idom none, dom {%entry}
; CHECK-NEXT:    %a: idom %entry, dom {%entry %a}
; CHECK-NEXT:    %dead: unreachable
; CHECK-NEXT:    %exit: idom %a, dom {%entry %a %exit}
; CHECK-NEXT:    dominator tree:
; CHECK-NEXT:      %entry
; CHECK-NEXT:        %a
; CHECK-NEXT:          %exit
; CHECK-NEXT:    passes: 2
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
; CHECK-NOT: Dominators for function 'decl'
declare void @decl()
