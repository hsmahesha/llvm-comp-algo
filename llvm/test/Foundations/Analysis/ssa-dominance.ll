; Some functions below break the SSA dominance property on purpose. opt
; normally refuses such input (its verifier runs first), so -disable-verify
; lets it through to our check.
;
; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<ssa-dominance>' \
; RUN:   -disable-output -disable-verify %s 2>&1 | FileCheck %s

; Valid SSA with a loop: the phis use %i.next and %s.next at the end of
; %body (rule (b)), which their defs in %body dominate.
; CHECK-LABEL: SSA dominance check for function 'loop_sum': 9 uses checked, all dominated by their defs
; CHECK-NOT:   def:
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

; The worked example from SSADominance.h: %x is defined on one side of the
; diamond and used after the join without a phi.
; CHECK-LABEL: SSA dominance check for function 'use_without_phi': 4 uses checked, 1 violation
; CHECK-NEXT:    def: %x = add i32 %a, 1
; CHECK-NEXT:      does not dominate use: %y = add i32 %x, 2 [operand 0]
; CHECK-NOT:     def:
define i32 @use_without_phi(i1 %c, i32 %a) {
entry:
  br i1 %c, label %then, label %join
then:
  %x = add i32 %a, 1
  br label %join
join:
  %y = add i32 %x, 2
  ret i32 %y
}

; The fix: a phi. %x is now used at the end of %then, which %then dominates.
; CHECK-LABEL: SSA dominance check for function 'use_with_phi': 5 uses checked, all dominated by their defs
; CHECK-NOT:   def:
define i32 @use_with_phi(i1 %c, i32 %a) {
entry:
  br i1 %c, label %then, label %join
then:
  %x = add i32 %a, 1
  br label %join
join:
  %x2 = phi i32 [ %x, %then ], [ 0, %entry ]
  %y = add i32 %x2, 2
  ret i32 %y
}

; A phi entry naming the wrong incoming block: %x is defined in %then but
; used at the end of %else, which %then does not dominate.
; CHECK-LABEL: SSA dominance check for function 'phi_wrong_block': 4 uses checked, 1 violation
; CHECK-NEXT:    def: %x = add i32 %a, 1
; CHECK-NEXT:      does not dominate use: %r = phi i32 [ 0, %then ], [ %x, %else ] [incoming from %else]
; CHECK-NOT:     def:
define i32 @phi_wrong_block(i1 %c, i32 %a) {
entry:
  br i1 %c, label %then, label %else
then:
  %x = add i32 %a, 1
  br label %join
else:
  br label %join
join:
  %r = phi i32 [ 0, %then ], [ %x, %else ]
  ret i32 %r
}

; Same block: a use before its def, and an instruction that uses itself.
; Both fail rule (a).
; CHECK-LABEL: SSA dominance check for function 'same_block': 4 uses checked, 2 violations
; CHECK-NEXT:    def: %late = add i32 %a, 1
; CHECK-NEXT:      does not dominate use: %early = add i32 %late, 1 [operand 0]
; CHECK-NEXT:    def: %self = add i32 %self, 1
; CHECK-NEXT:      does not dominate use: %self = add i32 %self, 1 [operand 0]
; CHECK-NOT:     def:
define i32 @same_block(i32 %a) {
entry:
  %early = add i32 %late, 1
  %late = add i32 %a, 1
  %self = add i32 %self, 1
  ret i32 %early
}

; Unreachable code (rule (c)): a use there is always fine, even a
; self-reference, which LLVM's verifier also accepts. But a def in
; unreachable code does not dominate a reachable use.
; CHECK-LABEL: SSA dominance check for function 'unreachable': 2 uses checked, 1 violation
; CHECK-NEXT:    def: %u = add i32 %u, 1
; CHECK-NEXT:      does not dominate use: ret i32 %u [operand 0]
; CHECK-NOT:     def:
define i32 @unreachable() {
entry:
  ret i32 %u
dead:
  %u = add i32 %u, 1
  br label %dead
}
