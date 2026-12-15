; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<post-dom>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; Each block is printed indented under its immediate post-dominator; the
; root is the virtual exit, and children are in reverse postorder of the
; reverse CFG. Blocks with no path to an exit are listed last. The CHECK-NOT
; after each function makes sure nothing extra is printed.

; The worked example from PostDominators.h: an if/else whose else side may
; return early. join post-dominates then, but not else or entry.
; CHECK-LABEL: Post-dominator tree for function 'worked_example':
; CHECK-NEXT:    <virtual exit>
; CHECK-NEXT:      %early
; CHECK-NEXT:      %join
; CHECK-NEXT:        %then
; CHECK-NEXT:      %else
; CHECK-NEXT:      %entry
; CHECK-NOT:     {{%|never}}
define void @worked_example(i1 %c, i1 %d) {
entry:
  br i1 %c, label %then, label %else
then:
  br label %join
else:
  br i1 %d, label %join, label %early
join:
  ret void
early:
  ret void
}

; A diamond with one return: the mirror of its dominator tree. join
; post-dominates everything; its only child under the virtual exit is the
; one return block.
; CHECK-LABEL: Post-dominator tree for function 'diamond':
; CHECK-NEXT:    <virtual exit>
; CHECK-NEXT:      %join
; CHECK-NEXT:        %else
; CHECK-NEXT:        %then
; CHECK-NEXT:        %entry
; CHECK-NOT:     {{%|never}}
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

; A while loop: the header post-dominates the body (the only way out is
; through the header), but the body does not post-dominate the header (the
; loop may run zero times).
; CHECK-LABEL: Post-dominator tree for function 'while_loop':
; CHECK-NEXT:    <virtual exit>
; CHECK-NEXT:      %exit
; CHECK-NEXT:        %header
; CHECK-NEXT:          %body
; CHECK-NEXT:          %entry
; CHECK-NOT:     {{%|never}}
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

; `unreachable` is an exit too (problem a): a failed check ends the path.
; cont post-dominates nothing but itself and is not post-dominated by entry.
; CHECK-LABEL: Post-dominator tree for function 'unreachable_exit':
; CHECK-NEXT:    <virtual exit>
; CHECK-NEXT:      %fail
; CHECK-NEXT:      %cont
; CHECK-NEXT:      %entry
; CHECK-NOT:     {{%|never}}
define void @unreachable_exit(i1 %ok) {
entry:
  br i1 %ok, label %cont, label %fail
cont:
  ret void
fail:
  unreachable
}

; A block the entry cannot reach is still in the tree, since it reaches the
; return (problem c).
; CHECK-LABEL: Post-dominator tree for function 'dead_block':
; CHECK-NEXT:    <virtual exit>
; CHECK-NEXT:      %exit
; CHECK-NEXT:        %dead
; CHECK-NEXT:        %entry
; CHECK-NOT:     {{%|never}}
define void @dead_block() {
entry:
  br label %exit
dead:
  br label %exit
exit:
  ret void
}

; An infinite loop never reaches an exit (problem b): it has no
; post-dominators here. entry gets exit as its ipdom, since the only path
; from entry that reaches an exit goes through exit. (LLVM adds a fake edge
; from the virtual exit to %loop, and gives entry the virtual exit
; instead.)
; CHECK-LABEL: Post-dominator tree for function 'infinite_loop':
; CHECK-NEXT:    <virtual exit>
; CHECK-NEXT:      %exit
; CHECK-NEXT:        %entry
; CHECK-NEXT:    never reach an exit: %loop
; CHECK-NOT:     {{%|never}}
define void @infinite_loop(i1 %c) {
entry:
  br i1 %c, label %loop, label %exit
loop:
  br label %loop
exit:
  ret void
}

; No exit at all: the tree is only the virtual exit.
; CHECK-LABEL: Post-dominator tree for function 'no_exit':
; CHECK-NEXT:    <virtual exit>
; CHECK-NEXT:    never reach an exit: %entry %loop
; CHECK-NOT:     {{%|never}}
define void @no_exit() {
entry:
  br label %loop
loop:
  br label %loop
}

; A switch with a repeated target and a shared default: the multi-edge
; changes nothing, and merge post-dominates all cases.
; CHECK-LABEL: Post-dominator tree for function 'switch_multi_edge':
; CHECK-NEXT:    <virtual exit>
; CHECK-NEXT:      %merge
; CHECK-NEXT:        %b
; CHECK-NEXT:        %a
; CHECK-NEXT:        %entry
; CHECK-NOT:     {{%|never}}
define void @switch_multi_edge(i32 %x) {
entry:
  switch i32 %x, label %merge [
    i32 0, label %a
    i32 1, label %a
    i32 2, label %b
  ]
a:
  br label %merge
b:
  br label %merge
merge:
  ret void
}

; A declaration has no body and prints nothing.
; CHECK-NOT: function 'external'
declare void @external()
