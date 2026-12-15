; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=strength-reduction \
; RUN:   -S %s | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT. In builds with
; assertions enabled, the pass checks every new variable, and every constant
; trip count after LFTR, against LLVM's ScalarEvolution, and verifies the
; IR.

; StrengthReduction.h, sections 1 and 4: %t = 4 * %i becomes %t.sr, plus 4
; per iteration. The latch leaves when %i.next == 100, after 99 back edges,
; so the test becomes %t.sr == 0 + 99 * 4 = 396; 99 * 4 cannot wrap in i32
; (section 5), and %i dies.
; CHECK-LABEL: define void @constant_trip(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %t.sr = phi i32 [ 0, %entry ], [ %t.sr.next, %loop ]
; CHECK-NEXT:    %p = getelementptr i8, ptr %a, i32 %t.sr
; CHECK-NEXT:    store i32 0, ptr %p, align 4
; CHECK-NEXT:    %done = icmp eq i32 %t.sr, 396
; CHECK-NEXT:    %t.sr.next = add i32 %t.sr, 4
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @constant_trip(ptr %a) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %t = mul i32 %i, 4
  %p = getelementptr i8, ptr %a, i32 %t
  store i32 0, ptr %p
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, 100
  br i1 %done, label %exit, label %loop
exit:
  ret void
}

; Section 5: step 3 is odd, so LFTR is safe even with a symbolic count:
; the header leaves when %i == %n, now when %t.sr == 3 * %n (computed in the
; preheader by the expander, section 2).
; CHECK-LABEL: define void @odd_step(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %0 = mul i32 %n, 3
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %t.sr = phi i32 [ 0, %entry ], [ %t.sr.next, %body ]
; CHECK-NEXT:    %c = icmp ne i32 %t.sr, %0
; CHECK-NEXT:    br i1 %c, label %body, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %p = getelementptr i8, ptr %a, i32 %t.sr
; CHECK-NEXT:    store i8 0, ptr %p, align 1
; CHECK-NEXT:    %t.sr.next = add i32 %t.sr, 3
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @odd_step(ptr %a, i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
  %c = icmp ne i32 %i, %n
  br i1 %c, label %body, label %exit
body:
  %t = mul i32 %i, 3
  %p = getelementptr i8, ptr %a, i32 %t
  store i8 0, ptr %p
  %i.next = add i32 %i, 1
  br label %header
exit:
  ret void
}

; Section 5: step 4 and a symbolic count: 4 * k wraps when %n >= 2^30, so
; the test stays on %i. The new add has no nsw (section 3).
; CHECK-LABEL: define void @even_step_symbolic(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %t.sr = phi i32 [ 0, %entry ], [ %t.sr.next, %body ]
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
; CHECK-NEXT:    %c = icmp ne i32 %i, %n
; CHECK-NEXT:    br i1 %c, label %body, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %p = getelementptr i8, ptr %a, i32 %t.sr
; CHECK-NEXT:    store i32 0, ptr %p, align 4
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %t.sr.next = add i32 %t.sr, 4
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @even_step_symbolic(ptr %a, i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
  %c = icmp ne i32 %i, %n
  br i1 %c, label %body, label %exit
body:
  %t = mul nsw i32 %i, 4
  %p = getelementptr i8, ptr %a, i32 %t
  store i32 0, ptr %p
  %i.next = add i32 %i, 1
  br label %header
exit:
  ret void
}

; Section 5: %i is stored, so it would not die: no LFTR. shl is reduced
; like mul.
; CHECK-LABEL: define void @iv_also_stored(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %t.sr = phi i32 [ 0, %entry ], [ %t.sr.next, %loop ]
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %p = getelementptr i8, ptr %a, i32 %t.sr
; CHECK-NEXT:    store i32 %i, ptr %p, align 4
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, 100
; CHECK-NEXT:    %t.sr.next = add i32 %t.sr, 4
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @iv_also_stored(ptr %a, ptr %q) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %t = shl i32 %i, 2
  %p = getelementptr i8, ptr %a, i32 %t
  store i32 %i, ptr %p
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, 100
  br i1 %done, label %exit, label %loop
exit:
  ret void
}

; Section 6: i * %c is not a recurrence of the mini-SCEV: untouched.
; CHECK-LABEL: define void @symbolic_factor(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %t = mul i32 %i, %c
; CHECK-NEXT:    %p = getelementptr i8, ptr %a, i32 %t
; CHECK-NEXT:    store i32 0, ptr %p, align 4
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, 100
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @symbolic_factor(ptr %a, i32 %c) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %t = mul i32 %i, %c
  %p = getelementptr i8, ptr %a, i32 %t
  store i32 0, ptr %p
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, 100
  br i1 %done, label %exit, label %loop
exit:
  ret void
}

; Section 2: the start 8 * %s is expanded in the preheader. %u = %t + 8 is
; an add, already cheap: left as it is. The count 99 - %s is symbolic and
; the step even: no LFTR.
; CHECK-LABEL: define void @symbolic_start(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %0 = mul i32 %s, 8
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %t.sr = phi i32 [ %0, %entry ], [ %t.sr.next, %loop ]
; CHECK-NEXT:    %i = phi i32 [ %s, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %u = add i32 %t.sr, 4
; CHECK-NEXT:    %p = getelementptr i8, ptr %a, i32 %u
; CHECK-NEXT:    store i32 0, ptr %p, align 4
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, 100
; CHECK-NEXT:    %t.sr.next = add i32 %t.sr, 8
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @symbolic_start(ptr %a, i32 %s) {
entry:
  br label %loop
loop:
  %i = phi i32 [ %s, %entry ], [ %i.next, %loop ]
  %t = mul i32 %i, 8
  %u = add i32 %t, 4
  %p = getelementptr i8, ptr %a, i32 %u
  store i32 0, ptr %p
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, 100
  br i1 %done, label %exit, label %loop
exit:
  ret void
}

; Only the inner loop's multiplication; its start and step go to the inner
; loop's preheader, %outer. 15 back edges: the test becomes %t.sr == 60.
; CHECK-LABEL: define void @nested(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %outer
; CHECK-EMPTY:
; CHECK-NEXT:  outer:
; CHECK-NEXT:    %j = phi i32 [ 0, %entry ], [ %j.next, %outer.latch ]
; CHECK-NEXT:    br label %inner
; CHECK-EMPTY:
; CHECK-NEXT:  inner:
; CHECK-NEXT:    %t.sr = phi i32 [ 0, %outer ], [ %t.sr.next, %inner ]
; CHECK-NEXT:    %u = add i32 %t.sr, %j
; CHECK-NEXT:    %p = getelementptr i8, ptr %a, i32 %u
; CHECK-NEXT:    store i32 0, ptr %p, align 4
; CHECK-NEXT:    %kd = icmp eq i32 %t.sr, 60
; CHECK-NEXT:    %t.sr.next = add i32 %t.sr, 4
; CHECK-NEXT:    br i1 %kd, label %outer.latch, label %inner
; CHECK-EMPTY:
; CHECK-NEXT:  outer.latch:
; CHECK-NEXT:    %j.next = add i32 %j, 1
; CHECK-NEXT:    %jd = icmp eq i32 %j.next, %n
; CHECK-NEXT:    br i1 %jd, label %exit, label %outer
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @nested(ptr %a, i32 %n) {
entry:
  br label %outer
outer:
  %j = phi i32 [ 0, %entry ], [ %j.next, %outer.latch ]
  br label %inner
inner:
  %k = phi i32 [ 0, %outer ], [ %k.next, %inner ]
  %t = mul i32 %k, 4
  %u = add i32 %t, %j
  %p = getelementptr i8, ptr %a, i32 %u
  store i32 0, ptr %p
  %k.next = add i32 %k, 1
  %kd = icmp eq i32 %k.next, 16
  br i1 %kd, label %outer.latch, label %inner
outer.latch:
  %j.next = add i32 %j, 1
  %jd = icmp eq i32 %j.next, %n
  br i1 %jd, label %exit, label %outer
exit:
  ret void
}
