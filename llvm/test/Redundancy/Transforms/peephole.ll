; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=peephole -S %s \
; RUN:   | FileCheck %s

; Peephole.h, section 1: identities, annihilators, an operand with itself.
; CHECK-LABEL: @identities(
; CHECK-NEXT:    ret i32 %x
; CHECK-NEXT:  }
define i32 @identities(i32 %x, i32 %y) {
  %a = add i32 %x, 0
  %b = mul i32 %a, 1
  %c = or i32 %b, 0
  %d = and i32 %c, -1
  %e = shl i32 %d, 0
  %f = sub i32 %y, %y
  %g = add i32 %e, %f
  %h = xor i32 %g, %g
  %i = or i32 %g, %h
  %z = mul i32 %y, 0
  %r = add i32 %i, %z
  ret i32 %r
}

; Section 2: the constant moves right, x - c becomes x + (-c), and the
; constants of (x + c1) + c2 fold.
; CHECK-LABEL: @canonical(
; CHECK-NEXT:    %b = add i32 %x, 4
; CHECK-NEXT:    ret i32 %b
; CHECK-NEXT:  }
define i32 @canonical(i32 %x) {
  %a = add i32 7, %x
  %b = sub i32 %a, 3
  ret i32 %b
}

; Strength reduction: multiply and the unsigned divisions by powers of 2.
; The signed division stays (section 3: it rounds toward zero).
; CHECK-LABEL: @strength(
; CHECK-NEXT:    %m = shl i32 %x, 3
; CHECK-NEXT:    %d = lshr i32 %m, 2
; CHECK-NEXT:    %r = and i32 %d, 15
; CHECK-NEXT:    %s = sdiv i32 %r, 2
; CHECK-NEXT:    ret i32 %s
; CHECK-NEXT:  }
define i32 @strength(i32 %x) {
  %m = mul nsw i32 %x, 8
  %d = udiv i32 %m, 4
  %r = urem i32 %d, 16
  %s = sdiv i32 %r, 2
  ret i32 %s
}

; Compares and selects decided by their operands; double negation.
; CHECK-LABEL: @decided(
; CHECK-NEXT:    ret i32 %x
; CHECK-NEXT:  }
define i32 @decided(i32 %x, i1 %c) {
  %eq = icmp eq i32 %x, %x
  %lt = icmp slt i32 %x, %x
  %s1 = select i1 %eq, i32 %x, i32 0
  %s2 = select i1 %c, i32 %s1, i32 %s1
  %n1 = sub i32 0, %s2
  %n2 = sub i32 0, %n1
  %z = zext i1 %lt to i32
  %r = add i32 %n2, %z
  ret i32 %r
}
