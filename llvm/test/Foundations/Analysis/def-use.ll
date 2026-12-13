; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<def-use>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; Each def (arguments, then value-producing instructions in program order) is
; followed by its uses in program order. A use names its operand slot, or
; for a phi, the incoming block where the use happens.

; The worked example from DefUse.h. The phis read %s.next and %i.next before
; they are defined in block order (back edge), so the chains need two walks.
; CHECK-LABEL: Def-use chains for function 'loop_sum':
; CHECK-NEXT:    def: i32 %n (argument)
; CHECK-NEXT:      use: %c = icmp slt i32 %i, %n [operand 1]
; CHECK-NEXT:    def: %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
; CHECK-NEXT:      use: %c = icmp slt i32 %i, %n [operand 0]
; CHECK-NEXT:      use: %s.next = add i32 %s, %i [operand 1]
; CHECK-NEXT:      use: %i.next = add i32 %i, 1 [operand 0]
; CHECK-NEXT:    def: %s = phi i32 [ 0, %entry ], [ %s.next, %body ]
; CHECK-NEXT:      use: %s.next = add i32 %s, %i [operand 0]
; CHECK-NEXT:      use: ret i32 %s [operand 0]
; CHECK-NEXT:    def: %c = icmp slt i32 %i, %n
; CHECK-NEXT:      use: br i1 %c, label %body, label %exit [operand 0]
; CHECK-NEXT:    def: %s.next = add i32 %s, %i
; CHECK-NEXT:      use: %s = phi i32 [ 0, %entry ], [ %s.next, %body ] [incoming from %body]
; CHECK-NEXT:    def: %i.next = add i32 %i, 1
; CHECK-NEXT:      use: %i = phi i32 [ 0, %entry ], [ %i.next, %body ] [incoming from %body]
; CHECK-NOT:     def:
define i32 @loop_sum(i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
  %s = phi i32 [ 0, %entry ], [ %s.next, %body ]
  %c = icmp slt i32 %i, %n
  br i1 %c, label %body, label %exit
body:
  %s.next = add i32 %s, %i
  %i.next = add i32 %i, 1
  br label %header
exit:
  ret i32 %s
}

; A user that reads a value twice has two uses, one per operand slot.
; CHECK-LABEL: Def-use chains for function 'same_value_twice':
; CHECK-NEXT:    def: i32 %x (argument)
; CHECK-NEXT:      use: %sq = mul i32 %x, %x [operand 0]
; CHECK-NEXT:      use: %sq = mul i32 %x, %x [operand 1]
; CHECK-NEXT:    def: %sq = mul i32 %x, %x
; CHECK-NEXT:      use: ret i32 %sq [operand 0]
; CHECK-NOT:     def:
define i32 @same_value_twice(i32 %x) {
  %sq = mul i32 %x, %x
  ret i32 %sq
}

; %dead has no uses: a candidate for dead code elimination. The store and
; the call return nothing, so they are not defs, only users. An unused
; argument is still a def. The pointer %p is used by the store as its
; address (operand 1), and the constant 7 is not a def.
; CHECK-LABEL: Def-use chains for function 'no_uses':
; CHECK-NEXT:    def: ptr %p (argument)
; CHECK-NEXT:      use: store i32 %v, ptr %p, align 4 [operand 1]
; CHECK-NEXT:    def: i32 %unused (argument)
; CHECK-NEXT:      (no uses)
; CHECK-NEXT:    def: %v = add i32 7, 1
; CHECK-NEXT:      use: %dead = mul i32 %v, 2 [operand 0]
; CHECK-NEXT:      use: store i32 %v, ptr %p, align 4 [operand 0]
; CHECK-NEXT:      use: call void @sink(i32 %v) [operand 0]
; CHECK-NEXT:    def: %dead = mul i32 %v, 2
; CHECK-NEXT:      (no uses)
; CHECK-NOT:     def:
declare void @sink(i32)
define void @no_uses(ptr %p, i32 %unused) {
  %v = add i32 7, 1
  %dead = mul i32 %v, 2
  store i32 %v, ptr %p
  call void @sink(i32 %v)
  ret void
}

; A diamond: the phi has one use of each incoming value, each placed at the
; end of its own predecessor. The use in unreachable code is still a use:
; LLVM's use lists include it, and so do our chains.
; CHECK-LABEL: Def-use chains for function 'diamond':
; CHECK-NEXT:    def: i1 %c (argument)
; CHECK-NEXT:      use: br i1 %c, label %then, label %else [operand 0]
; CHECK-NEXT:    def: i32 %a (argument)
; CHECK-NEXT:      use: %x1 = add i32 %a, 1 [operand 0]
; CHECK-NEXT:      use: %x2 = sub i32 %a, 1 [operand 0]
; CHECK-NEXT:      use: %u = add i32 %a, %a [operand 0]
; CHECK-NEXT:      use: %u = add i32 %a, %a [operand 1]
; CHECK-NEXT:    def: %x1 = add i32 %a, 1
; CHECK-NEXT:      use: %x3 = phi i32 [ %x1, %then ], [ %x2, %else ] [incoming from %then]
; CHECK-NEXT:    def: %x2 = sub i32 %a, 1
; CHECK-NEXT:      use: %x3 = phi i32 [ %x1, %then ], [ %x2, %else ] [incoming from %else]
; CHECK-NEXT:    def: %x3 = phi i32 [ %x1, %then ], [ %x2, %else ]
; CHECK-NEXT:      use: ret i32 %x3 [operand 0]
; CHECK-NEXT:    def: %u = add i32 %a, %a
; CHECK-NEXT:      use: ret i32 %u [operand 0]
; CHECK-NOT:     def:
define i32 @diamond(i1 %c, i32 %a) {
entry:
  br i1 %c, label %then, label %else
then:
  %x1 = add i32 %a, 1
  br label %join
else:
  %x2 = sub i32 %a, 1
  br label %join
join:
  %x3 = phi i32 [ %x1, %then ], [ %x2, %else ]
  ret i32 %x3
unreachable:
  %u = add i32 %a, %a
  ret i32 %u
}
