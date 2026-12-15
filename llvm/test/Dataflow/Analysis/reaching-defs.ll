; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<reaching-defs>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; The variables are promotable allocas, as clang -O0 emits them: written by
; stores (definitions) and read by loads (uses). Each variable also has an
; entry definition, "uninitialized". The output lists the numbered
; definitions, then for each load the definitions reaching it (use-def),
; then for each definition the loads it reaches (def-use). In builds with
; assertions enabled, the analysis also checks each use-def chain against a
; backward walk from the load.

; The worked example from ReachingDefs.h, a while loop:
;   int s = 0, i = 0; while (i < n) { s = s + i; i = i + 1; } return s;
; Every load of %i is reached by the store before the loop and the one in
; the loop, around the back edge: SSA construction puts a phi for i in
; %header. The uninitialized definitions reach nothing.
; CHECK-LABEL: Reaching definitions for function 'worked_example':
; CHECK-NEXT:    definitions:
; CHECK-NEXT:      d0: %s uninitialized
; CHECK-NEXT:      d1: %i uninitialized
; CHECK-NEXT:      d2: %s = 0 in %entry
; CHECK-NEXT:      d3: %i = 0 in %entry
; CHECK-NEXT:      d4: %s = %add in %body
; CHECK-NEXT:      d5: %i = %inc in %body
; CHECK-NEXT:    use-def:
; CHECK-NEXT:      %i0 = load %i in %header: d3 d5
; CHECK-NEXT:      %s1 = load %s in %body: d2 d4
; CHECK-NEXT:      %i1 = load %i in %body: d3 d5
; CHECK-NEXT:      %i2 = load %i in %body: d3 d5
; CHECK-NEXT:      %s2 = load %s in %exit: d2 d4
; CHECK-NEXT:    def-use:
; CHECK-NEXT:      d0: none
; CHECK-NEXT:      d1: none
; CHECK-NEXT:      d2: %s1 %s2
; CHECK-NEXT:      d3: %i0 %i1 %i2
; CHECK-NEXT:      d4: %s1 %s2
; CHECK-NEXT:      d5: %i0 %i1 %i2
define i32 @worked_example(i32 %n) {
entry:
  %s = alloca i32
  %i = alloca i32
  store i32 0, ptr %s
  store i32 0, ptr %i
  br label %header
header:
  %i0 = load i32, ptr %i
  %cmp = icmp slt i32 %i0, %n
  br i1 %cmp, label %body, label %exit
body:
  %s1 = load i32, ptr %s
  %i1 = load i32, ptr %i
  %add = add i32 %s1, %i1
  store i32 %add, ptr %s
  %i2 = load i32, ptr %i
  %inc = add i32 %i2, 1
  store i32 %inc, ptr %i
  br label %header
exit:
  %s2 = load i32, ptr %s
  ret i32 %s2
}

; if/else: x = 1 or x = 2, then read x. Two definitions reach the load,
; exactly where SSA would put a phi.
; CHECK-LABEL: Reaching definitions for function 'if_else':
; CHECK-NEXT:    definitions:
; CHECK-NEXT:      d0: %x uninitialized
; CHECK-NEXT:      d1: %x = 1 in %then
; CHECK-NEXT:      d2: %x = 2 in %else
; CHECK-NEXT:    use-def:
; CHECK-NEXT:      %v = load %x in %join: d1 d2
; CHECK-NEXT:    def-use:
; CHECK-NEXT:      d0: none
; CHECK-NEXT:      d1: %v
; CHECK-NEXT:      d2: %v
define i32 @if_else(i1 %c) {
entry:
  %x = alloca i32
  br i1 %c, label %then, label %else
then:
  store i32 1, ptr %x
  br label %join
else:
  store i32 2, ptr %x
  br label %join
join:
  %v = load i32, ptr %x
  ret i32 %v
}

; x is assigned on one path only: the uninitialized definition reaches the
; load. This is what -Wsometimes-uninitialized warns about.
; CHECK-LABEL: Reaching definitions for function 'maybe_uninitialized':
; CHECK-NEXT:    definitions:
; CHECK-NEXT:      d0: %x uninitialized
; CHECK-NEXT:      d1: %x = 1 in %then
; CHECK-NEXT:    use-def:
; CHECK-NEXT:      %v = load %x in %join: d0 d1
; CHECK-NEXT:    def-use:
; CHECK-NEXT:      d0: %v
; CHECK-NEXT:      d1: %v
define i32 @maybe_uninitialized(i1 %c) {
entry:
  %x = alloca i32
  br i1 %c, label %then, label %join
then:
  store i32 1, ptr %x
  br label %join
join:
  %v = load i32, ptr %x
  ret i32 %v
}

; Order inside a block matters: %a is read before any store, and the
; second store kills the first before %b reads x, so d1 reaches nothing.
; CHECK-LABEL: Reaching definitions for function 'same_block':
; CHECK-NEXT:    definitions:
; CHECK-NEXT:      d0: %x uninitialized
; CHECK-NEXT:      d1: %x = 1 in %entry
; CHECK-NEXT:      d2: %x = 2 in %entry
; CHECK-NEXT:    use-def:
; CHECK-NEXT:      %a = load %x in %entry: d0
; CHECK-NEXT:      %b = load %x in %entry: d2
; CHECK-NEXT:    def-use:
; CHECK-NEXT:      d0: %a
; CHECK-NEXT:      d1: none
; CHECK-NEXT:      d2: %b
define i32 @same_block() {
entry:
  %x = alloca i32
  %a = load i32, ptr %x
  store i32 1, ptr %x
  store i32 2, ptr %x
  %b = load i32, ptr %x
  %r = add i32 %a, %b
  ret i32 %r
}

; %p's address is passed to a call, which might write it: %p is not a
; variable, and its store and load are not listed.
; CHECK-LABEL: Reaching definitions for function 'escaping':
; CHECK-NEXT:    definitions:
; CHECK-NEXT:      d0: %x uninitialized
; CHECK-NEXT:      d1: %x = 1 in %entry
; CHECK-NEXT:    use-def:
; CHECK-NEXT:      %a = load %x in %entry: d1
; CHECK-NEXT:    def-use:
; CHECK-NEXT:      d0: none
; CHECK-NEXT:      d1: %a
; CHECK-NOT:     %p
declare void @use(ptr)
define i32 @escaping() {
entry:
  %x = alloca i32
  %p = alloca i32
  store i32 1, ptr %x
  store i32 1, ptr %p
  call void @use(ptr %p)
  %a = load i32, ptr %x
  %b = load i32, ptr %p
  ret i32 %a
}

; A block with no predecessors is reached by nothing, not even the
; uninitialized definition.
; CHECK-LABEL: Reaching definitions for function 'unreachable':
; CHECK-NEXT:    definitions:
; CHECK-NEXT:      d0: %x uninitialized
; CHECK-NEXT:      d1: %x = 1 in %entry
; CHECK-NEXT:    use-def:
; CHECK-NEXT:      %a = load %x in %entry: d1
; CHECK-NEXT:      %b = load %x in %dead: none
; CHECK-NEXT:    def-use:
; CHECK-NEXT:      d0: none
; CHECK-NEXT:      d1: %a
define i32 @unreachable() {
entry:
  %x = alloca i32
  store i32 1, ptr %x
  %a = load i32, ptr %x
  ret i32 %a
dead:
  %b = load i32, ptr %x
  ret i32 %b
}

; Already in SSA form: nothing to track.
; CHECK-LABEL: Reaching definitions for function 'no_variables':
; CHECK-NEXT:    no variables
define i32 @no_variables(i32 %a) {
entry:
  ret i32 %a
}
