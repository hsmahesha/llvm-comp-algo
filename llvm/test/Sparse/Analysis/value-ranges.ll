; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<value-ranges>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; ValueRanges.h, sections 3 and 4: i < 100. Widening first sends the phi
; to [0, max]; narrowing, with the branch condition refining %i in the
; body, brings it back to [0, 100].
; CHECK-LABEL: Value ranges for function 'bounded':
; CHECK-NEXT:  %i: [0, 100]
; CHECK-NEXT:  %c: full
; CHECK-NEXT:  %i.next: [1, 100]
define i64 @bounded() {
entry:
  br label %header
header:
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %c = icmp slt i64 %i, 100
  br i1 %c, label %body, label %exit
body:
  %i.next = add i64 %i, 1
  br label %header
exit:
  ret i64 %i
}

; Section 4: an unknown bound n keeps only the lower bound.
; CHECK-LABEL: Value ranges for function 'unbounded':
; CHECK-NEXT:  %i: [0, 9223372036854775807]
; CHECK-NEXT:  %c: full
; CHECK-NEXT:  %i.next: [1, 9223372036854775807]
define i64 @unbounded(i64 %n) {
entry:
  br label %header
header:
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %c = icmp slt i64 %i, %n
  br i1 %c, label %body, label %exit
body:
  %i.next = add i64 %i, 1
  br label %header
exit:
  ret i64 %i
}

; Section 2: transfer functions on arguments (full ranges).
; CHECK-LABEL: Value ranges for function 'arithmetic':
; CHECK-NEXT:  %low: [0, 255]
; CHECK-NEXT:  %rem: [-9, 9]
; CHECK-NEXT:  %urem: [0, 9]
; CHECK-NEXT:  %wide: [0, 255]
; CHECK-NEXT:  %sum: [0, 510]
; CHECK-NEXT:  %scaled: [0, 2040]
; CHECK-NEXT:  %half: [0, 1020]
; CHECK-NEXT:  %r: [-9, 1029]
define i32 @arithmetic(i32 %x, i8 %b) {
  %low = and i32 %x, 255
  %rem = srem i32 %x, 10
  %urem = urem i32 %low, 10
  %wide = zext i8 %b to i32
  %sum = add i32 %low, %wide
  %scaled = mul i32 %sum, 4
  %half = ashr i32 %scaled, 1
  %r = add i32 %half, %rem
  ret i32 %r
}

; Section 5: x & 7 > 10 is never true, so the branch has one executable
; edge, and %never is never executed: the phi joins only one input.
; CHECK-LABEL: Value ranges for function 'decided':
; CHECK-NEXT:  %m: [0, 7]
; CHECK-NEXT:  %big: false
; CHECK-NEXT:  %never: never executed
; CHECK-NEXT:  %p: [0, 7]
define i32 @decided(i32 %x) {
entry:
  %m = and i32 %x, 7
  %big = icmp sgt i32 %m, 10
  br i1 %big, label %never, label %join
never:
  br label %join
join:
  %p = phi i32 [ 1000, %never ], [ %m, %entry ]
  ret i32 %p
}

; Section 3: both edges refine. In %neg, %x < 0, but 0 - %x wraps for the
; smallest %x: full. In %pos, %x >= 0, and in %deeper below it too.
; CHECK-LABEL: Value ranges for function 'refined':
; CHECK-NEXT:  %c: full
; CHECK-NEXT:  %a: full
; CHECK-NEXT:  %b: [0, 15]
define i32 @refined(i32 %x) {
entry:
  %c = icmp slt i32 %x, 0
  br i1 %c, label %neg, label %pos
neg:
  %a = sub i32 0, %x
  ret i32 %a
pos:
  br label %deeper
deeper:
  %b = srem i32 %x, 16
  ret i32 %b
}
