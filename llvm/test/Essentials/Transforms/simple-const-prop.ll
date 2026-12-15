; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=simple-const-prop \
; RUN:   -S %s | FileCheck %s

; LLVM has no pass that does exactly this (SimpleConstProp.h, section 6), so
; the expected output is checked by hand.

; The worked example from SimpleConstProp.h: %a, %b, %c and %p fold and are
; deleted; %d and %r keep a non-constant operand. The branch becomes
; `br i1 true`, but keeps both targets.
; CHECK-LABEL: define i32 @worked_example(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %d = add i32 20, %x
; CHECK-NEXT:    br i1 true, label %then, label %else
; CHECK:       join:
; CHECK-NEXT:    %r = add i32 20, %d
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @worked_example(i32 %x) {
entry:
  %a = add i32 2, 3
  %b = mul i32 %a, 4
  %c = icmp sgt i32 %b, 10
  %d = add i32 %b, %x
  br i1 %c, label %then, label %else
then:
  br label %join
else:
  br label %join
join:
  %p = phi i32 [ %b, %then ], [ 20, %else ]
  %r = add i32 %p, %d
  ret i32 %r
}

; Why a worklist: the phi in the header comes before %k in program order,
; and is looked at first, when %k is not a constant yet. Folding %k pushes
; the phi again, and then it folds to 7.
; CHECK-LABEL: define i32 @back_edge(
; CHECK:       header:
; CHECK-NEXT:    %c = call i1 @more()
; CHECK-NEXT:    br i1 %c, label %latch, label %exit
; CHECK:       latch:
; CHECK-NEXT:    br label %header
; CHECK:       exit:
; CHECK-NEXT:    ret i32 7
declare i1 @more()

define i32 @back_edge() {
entry:
  br label %header
header:
  %p = phi i32 [ 7, %entry ], [ %k, %latch ]
  %c = call i1 @more()
  br i1 %c, label %latch, label %exit
latch:
  %k = add i32 3, 4
  br label %header
exit:
  ret i32 %p
}

; Folding follows LLVM's rules for every type: a cast, a select, a
; floating-point add.
; CHECK-LABEL: define double @other_types(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    ret double 2.500000e+00
; CHECK-NEXT:  }
define double @other_types() {
entry:
  %w = zext i8 255 to i32
  %big = icmp ugt i32 %w, 200
  %s = select i1 %big, double 1.5, double 0.0
  %f = fadd double %s, 1.0
  ret double %f
}

; Limitation 5a: %i is always 1, but %i and %i2 each wait for the other to
; become a constant. Nothing changes.
; CHECK-LABEL: define i32 @loop_cycle(
; CHECK:       loop:
; CHECK-NEXT:    %i = phi i32 [ 1, %entry ], [ %i2, %loop ]
; CHECK-NEXT:    %i2 = mul i32 %i, 1
define i32 @loop_cycle() {
entry:
  br label %loop
loop:
  %i = phi i32 [ 1, %entry ], [ %i2, %loop ]
  %i2 = mul i32 %i, 1
  %c = call i1 @more()
  br i1 %c, label %loop, label %exit
exit:
  ret i32 %i
}

; Limitation 5b: %c folds to false, so %then never runs and %p is always 1.
; But the phi sees two different constants and stays.
; CHECK-LABEL: define i32 @dead_branch(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 false, label %then, label %else
; CHECK:       join:
; CHECK-NEXT:    %p = phi i32 [ 2, %then ], [ 1, %else ]
; CHECK-NEXT:    ret i32 %p
define i32 @dead_branch() {
entry:
  %c = icmp slt i32 1, 0
  br i1 %c, label %then, label %else
then:
  br label %join
else:
  br label %join
join:
  %p = phi i32 [ 2, %then ], [ 1, %else ]
  ret i32 %p
}

; Limitation 5c: the load reads 5, but its operand is a pointer, not a
; constant. Nothing changes.
; CHECK-LABEL: define i32 @through_memory(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %p = alloca i32
; CHECK-NEXT:    store i32 5, ptr %p
; CHECK-NEXT:    %v = load i32, ptr %p
; CHECK-NEXT:    ret i32 %v
define i32 @through_memory() {
entry:
  %p = alloca i32
  store i32 5, ptr %p
  %v = load i32, ptr %p
  ret i32 %v
}

; Limitation 5d: both are 0 for any %x, but %x is not a constant, so this is
; not folding. Nothing changes.
; CHECK-LABEL: define i32 @identities(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %m = mul i32 %x, 0
; CHECK-NEXT:    %s = sub i32 %x, %x
; CHECK-NEXT:    %r = add i32 %m, %s
; CHECK-NEXT:    ret i32 %r
define i32 @identities(i32 %x) {
entry:
  %m = mul i32 %x, 0
  %s = sub i32 %x, %x
  %r = add i32 %m, %s
  ret i32 %r
}
