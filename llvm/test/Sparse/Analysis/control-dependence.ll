; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<control-dependence>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; For each block, in function order: the blocks whose branch decides whether
; it runs. "none" means it runs whenever the function runs. In builds with
; assertions enabled, the reverse dominance frontier is checked against the
; edge walk of Ferrante et al.

; The worked example from ControlDependence.h: nested ifs. %inner depends on
; the inner branch only: control dependence is not transitive.
; CHECK-LABEL: Control dependence for function 'worked_example':
; CHECK-NEXT:    %entry: none
; CHECK-NEXT:    %then: %entry
; CHECK-NEXT:    %inner: %then
; CHECK-NEXT:    %else: %entry
; CHECK-NEXT:    %join: none
define void @worked_example(i1 %c, i1 %d) {
entry:
  br i1 %c, label %then, label %else
then:
  br i1 %d, label %inner, label %join
inner:
  br label %join
else:
  br label %join
join:
  ret void
}

; An if without an else: only the then block depends on the branch.
; CHECK-LABEL: Control dependence for function 'if_then':
; CHECK-NEXT:    %entry: none
; CHECK-NEXT:    %then: %entry
; CHECK-NEXT:    %join: none
define void @if_then(i1 %c) {
entry:
  br i1 %c, label %then, label %join
then:
  br label %join
join:
  ret void
}

; A while loop: the header's branch decides whether the body runs, and
; whether the header itself runs again.
; CHECK-LABEL: Control dependence for function 'while_loop':
; CHECK-NEXT:    %entry: none
; CHECK-NEXT:    %header: %header
; CHECK-NEXT:    %body: %header
; CHECK-NEXT:    %exit: none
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

; An early return: everything after it depends on its branch.
; CHECK-LABEL: Control dependence for function 'early_return':
; CHECK-NEXT:    %entry: none
; CHECK-NEXT:    %early: %entry
; CHECK-NEXT:    %rest: %entry
; CHECK-NEXT:    %tail: %entry
define void @early_return(i1 %c) {
entry:
  br i1 %c, label %early, label %rest
early:
  ret void
rest:
  br label %tail
tail:
  ret void
}

; A switch is one branch with many outcomes. Two cases going to %a make two
; edges, but %a depends on %entry once.
; CHECK-LABEL: Control dependence for function 'switch':
; CHECK-NEXT:    %entry: none
; CHECK-NEXT:    %a: %entry
; CHECK-NEXT:    %b: %entry
; CHECK-NEXT:    %join: none
define void @switch(i32 %v) {
entry:
  switch i32 %v, label %join [
    i32 0, label %a
    i32 1, label %a
    i32 2, label %b
  ]
a:
  br label %join
b:
  br label %join
join:
  ret void
}

; A self-loop: the block's own branch decides whether it runs again, so it
; is control dependent on itself.
; CHECK-LABEL: Control dependence for function 'self_loop':
; CHECK-NEXT:    %entry: none
; CHECK-NEXT:    %loop: %loop
; CHECK-NEXT:    %exit: none
define void @self_loop(i1 %c) {
entry:
  br label %loop
loop:
  br i1 %c, label %loop, label %exit
exit:
  ret void
}

; A loop with a break: the header's condition decides whether the break
; test runs; the break test decides whether the latch runs, and so whether
; the header runs again. Neither block depends on itself any more: going
; round needs both branches.
; CHECK-LABEL: Control dependence for function 'loop_with_break':
; CHECK-NEXT:    %entry: none
; CHECK-NEXT:    %header: %test
; CHECK-NEXT:    %test: %header
; CHECK-NEXT:    %latch: %test
; CHECK-NEXT:    %exit: none
define void @loop_with_break(i1 %c, i1 %d) {
entry:
  br label %header
header:
  br i1 %c, label %test, label %exit
test:
  br i1 %d, label %exit, label %latch
latch:
  br label %header
exit:
  ret void
}

; A branch into an infinite loop (ControlDependence.h, section 7): %spin has
; no answer, and %exit counts as running always, since every path that
; exits goes through it.
; CHECK-LABEL: Control dependence for function 'infinite_loop':
; CHECK-NEXT:    %entry: none
; CHECK-NEXT:    %spin: never reaches an exit
; CHECK-NEXT:    %exit: none
define void @infinite_loop(i1 %c) {
entry:
  br i1 %c, label %spin, label %exit
spin:
  br label %spin
exit:
  ret void
}
