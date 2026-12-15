; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=reassociate-by-rank \
; RUN:   -S %s | FileCheck %s
; RUN: opt -load-pass-plugin=%compalgo_plugin \
; RUN:   -passes=reassociate-by-rank,dom-value-numbering,loop-invariant-code-motion \
; RUN:   -S %s | FileCheck %s --check-prefix=PIPE

; What the rewrite enables: value numbering finds the two sums equal, and
; LICM hoists a + b out of the loop.
; PIPE-LABEL: @same_leaves(
; PIPE:         %r = mul i32 %x, %x
; PIPE-LABEL: @loop_invariant(
; PIPE-NEXT:  entry:
; PIPE-NEXT:    %s.next.part = add i32 %a, %b
; PIPE-NEXT:    br label %header

; Reassociation.h, sections 1 and 2: (a + b) + c and (c + a) + b have the
; same leaves. As chains in rank order they are one expression, which
; dom-value-numbering then finds twice.
; CHECK-LABEL: @same_leaves(
; CHECK-NEXT:    %t1 = add i32 %a, %b
; CHECK-NEXT:    %x = add i32 %t1, %c
; CHECK-NEXT:    %y.part = add i32 %a, %b
; CHECK-NEXT:    %y = add i32 %y.part, %c
; CHECK-NEXT:    %r = mul i32 %x, %y
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @same_leaves(i32 %a, i32 %b, i32 %c) {
  %t1 = add i32 %a, %b
  %x = add i32 %t1, %c
  %t2 = add i32 %c, %a
  %y = add i32 %t2, %b
  %r = mul i32 %x, %y
  ret i32 %r
}

; Section 2: the constants, wherever they are in the tree, fold into one
; at the end; the nsw flags go (section 4).
; CHECK-LABEL: @constants(
; CHECK-NEXT:    %t3.part = add i32 %a, %b
; CHECK-NEXT:    %t3 = add i32 %t3.part, 7
; CHECK-NEXT:    ret i32 %t3
; CHECK-NEXT:  }
define i32 @constants(i32 %a, i32 %b) {
  %t1 = add nsw i32 %a, 3
  %t2 = add nsw i32 %t1, %b
  %t3 = add nsw i32 %t2, 4
  ret i32 %t3
}

; Section 3: in the loop, i ranks after a and b (the header's phi comes
; later in reverse postorder), so (i + a) + b becomes (a + b) + i, and
; LICM can hoist a + b.
; CHECK-LABEL: @loop_invariant(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
; CHECK-NEXT:    %s = phi i32 [ 0, %entry ], [ %s.next, %body ]
; CHECK-NEXT:    %done = icmp sge i32 %i, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %s.next.part = add i32 %a, %b
; CHECK-NEXT:    %s.next.part1 = add i32 %s.next.part, %i
; CHECK-NEXT:    %s.next = add i32 %s.next.part1, %s
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %s
; CHECK-NEXT:  }
define i32 @loop_invariant(i32 %a, i32 %b, i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
  %s = phi i32 [ 0, %entry ], [ %s.next, %body ]
  %done = icmp sge i32 %i, %n
  br i1 %done, label %exit, label %body
body:
  %t = add i32 %i, %a
  %u = add i32 %t, %b
  %s.next = add i32 %s, %u
  %i.next = add i32 %i, 1
  br label %header
exit:
  ret i32 %s
}

; A value used twice is a leaf, not part of the tree: %t stays.
; CHECK-LABEL: @shared(
; CHECK-NEXT:    %t = add i32 %b, %c
; CHECK-NEXT:    %x = add i32 %a, %t
; CHECK-NEXT:    %y = mul i32 %t, %x
; CHECK-NEXT:    ret i32 %y
; CHECK-NEXT:  }
define i32 @shared(i32 %a, i32 %b, i32 %c) {
  %t = add i32 %c, %b
  %x = add i32 %t, %a
  %y = mul i32 %t, %x
  ret i32 %y
}

; Section 4: floating point is not associative; left alone.
; CHECK-LABEL: @float(
; CHECK-NEXT:    %t = fadd float %c, %a
; CHECK-NEXT:    %x = fadd float %t, %b
; CHECK-NEXT:    ret float %x
; CHECK-NEXT:  }
define float @float(float %a, float %b, float %c) {
  %t = fadd float %c, %a
  %x = fadd float %t, %b
  ret float %x
}
