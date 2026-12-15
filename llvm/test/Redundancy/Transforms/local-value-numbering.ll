; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=local-value-numbering \
; RUN:   -S %s | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT, so nothing else may
; remain. Replaced instructions are deleted; instructions that become
; unused are left for dead code elimination. In builds with assertions
; enabled, the pass also verifies the IR it produces.

declare void @clobber()

; The worked example from LocalValueNumbering.h: commutativity (%t2), a
; chain (%u2), x - x (%z) and x + 0 (%r).
; CHECK-LABEL: define i32 @worked_example(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %t1 = add i32 %a, %b
; CHECK-NEXT:    %u1 = mul i32 %t1, %c
; CHECK-NEXT:    ret i32 %a
; CHECK-NEXT:  }
define i32 @worked_example(i32 %a, i32 %b, i32 %c) {
entry:
  %t1 = add i32 %a, %b
  %t2 = add i32 %b, %a
  %u1 = mul i32 %t1, %c
  %u2 = mul i32 %t2, %c
  %z = sub i32 %u1, %u2
  %r = add i32 %z, %a
  ret i32 %r
}

; a < b and b > a are the same compare once operands and predicate are put
; in order; then c1 & c1 is c1.
; CHECK-LABEL: define i1 @swapped_compare(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %c1 = icmp slt i32 %a, %b
; CHECK-NEXT:    ret i1 %c1
; CHECK-NEXT:  }
define i1 @swapped_compare(i32 %a, i32 %b) {
entry:
  %c1 = icmp slt i32 %a, %b
  %c2 = icmp sgt i32 %b, %a
  %r = and i1 %c1, %c2
  ret i1 %r
}

; 2 + 3 folds to 5, so x * k and x * 5 have the same key, and their
; difference is 0.
; CHECK-LABEL: define i32 @folding(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %m = mul i32 %x, 5
; CHECK-NEXT:    ret i32 0
; CHECK-NEXT:  }
define i32 @folding(i32 %x) {
entry:
  %k = add i32 2, 3
  %m = mul i32 %x, %k
  %n = mul i32 %x, 5
  %r = sub i32 %m, %n
  ret i32 %r
}

; No identities for floats: x + 0.0 is not x for x = -0.0, and x - x is not
; 0.0 for NaN or infinity.
; CHECK-LABEL: define float @float_identity(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %a = fadd float %x, 0.000000e+00
; CHECK-NEXT:    %b = fsub float %x, %x
; CHECK-NEXT:    %c = fadd float %a, %b
; CHECK-NEXT:    ret float %c
; CHECK-NEXT:  }
define float @float_identity(float %x) {
entry:
  %a = fadd float %x, 0.0
  %b = fsub float %x, %x
  %c = fadd float %a, %b
  ret float %c
}

; LocalValueNumbering.h, section 4: %t2 has no nsw, so the leader %t1 that
; replaces it must lose its nsw too.
; CHECK-LABEL: define i32 @flags(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %t1 = add i32 %a, %b
; CHECK-NEXT:    %r = mul i32 %t1, %t1
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @flags(i32 %a, i32 %b) {
entry:
  %t1 = add nsw i32 %a, %b
  %t2 = add i32 %a, %b
  %r = mul i32 %t1, %t2
  ret i32 %r
}

; Section 3: %l2 reuses %l1. The store to %q might write *%p (they may
; alias), so %l3 is a real load; but *%q is known to be 7, so %l4 is 7.
; The call might write anything: %l5 is a real load.
; CHECK-LABEL: define i32 @loads(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %l1 = load i32, ptr %p, align 4
; CHECK-NEXT:    store i32 7, ptr %q, align 4
; CHECK-NEXT:    %l3 = load i32, ptr %p, align 4
; CHECK-NEXT:    call void @clobber()
; CHECK-NEXT:    %l5 = load i32, ptr %q, align 4
; CHECK-NEXT:    %s1 = add i32 %l1, %l1
; CHECK-NEXT:    %s2 = add i32 %l3, 7
; CHECK-NEXT:    %s3 = add i32 %s1, %s2
; CHECK-NEXT:    %s4 = add i32 %s3, %l5
; CHECK-NEXT:    ret i32 %s4
; CHECK-NEXT:  }
define i32 @loads(ptr %p, ptr %q) {
entry:
  %l1 = load i32, ptr %p
  %l2 = load i32, ptr %p
  store i32 7, ptr %q
  %l3 = load i32, ptr %p
  %l4 = load i32, ptr %q
  call void @clobber()
  %l5 = load i32, ptr %q
  %s1 = add i32 %l1, %l2
  %s2 = add i32 %l3, %l4
  %s3 = add i32 %s1, %s2
  %s4 = add i32 %s3, %l5
  ret i32 %s4
}

; Local only: %entry dominates %next, but each block starts with an empty
; table, so %t2 stays. Dominator-based value numbering removes it.
; CHECK-LABEL: define i32 @two_blocks(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %t1 = add i32 %a, %b
; CHECK-NEXT:    br label %next
; CHECK-EMPTY:
; CHECK-NEXT:  next:
; CHECK-NEXT:    %t2 = add i32 %a, %b
; CHECK-NEXT:    %r = mul i32 %t1, %t2
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @two_blocks(i32 %a, i32 %b) {
entry:
  %t1 = add i32 %a, %b
  br label %next
next:
  %t2 = add i32 %a, %b
  %r = mul i32 %t1, %t2
  ret i32 %r
}
