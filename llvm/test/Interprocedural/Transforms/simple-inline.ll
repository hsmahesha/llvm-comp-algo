; RUN: opt -load-pass-plugin=%compalgo_plugin \
; RUN:   -passes='simple-inline<threshold=8>' -S %s | FileCheck %s
; RUN: opt -load-pass-plugin=%compalgo_plugin \
; RUN:   -passes='simple-inline<threshold=8>' -S %s \
; RUN:   | FileCheck %s --check-prefix=DELETED

; Each function's whole body is checked with CHECK-NEXT; the deleted ones
; by the second run, whose DELETED-NOT lines scan the whole output. In builds with assertions enabled, the pass
; checks that no copy still refers to its callee, and verifies the module.

@g = global i32 0

; Callees that stay: external functions may be called from elsewhere.
; CHECK-LABEL: define i32 @sq(
; CHECK-NEXT:    %r = mul i32 %x, %x
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @sq(i32 %x) {
  %r = mul i32 %x, %x
  ret i32 %r
}

; Inliner.h, section 2: split after the call, the body in between, the
; return becomes a branch to %sq.exit. The parameter %x became %a.
; CHECK-LABEL: define i32 @leaf_caller(
; CHECK-NEXT:    br label %1
; CHECK-EMPTY:
; CHECK-NEXT:  1:
; CHECK-NEXT:    %s = mul i32 %a, %a
; CHECK-NEXT:    br label %sq.exit
; CHECK-EMPTY:
; CHECK-NEXT:  sq.exit:
; CHECK-NEXT:    %t = add i32 %s, 1
; CHECK-NEXT:    ret i32 %t
; CHECK-NEXT:  }
define i32 @leaf_caller(i32 %a) {
  %s = call i32 @sq(i32 %a)
  %t = add i32 %s, 1
  ret i32 %t
}

; CHECK-LABEL: define i32 @abs(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %neg = icmp slt i32 %x, 0
; CHECK-NEXT:    br i1 %neg, label %flip, label %keep
; CHECK-EMPTY:
; CHECK-NEXT:  flip:
; CHECK-NEXT:    %m = sub i32 0, %x
; CHECK-NEXT:    ret i32 %m
; CHECK-EMPTY:
; CHECK-NEXT:  keep:
; CHECK-NEXT:    ret i32 %x
; CHECK-NEXT:  }
define i32 @abs(i32 %x) {
entry:
  %neg = icmp slt i32 %x, 0
  br i1 %neg, label %flip, label %keep
flip:
  %m = sub i32 0, %x
  ret i32 %m
keep:
  ret i32 %x
}

; Section 2d: two returns, so a phi in the continuation picks the value.
; CHECK-LABEL: define i32 @two_returns(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %entry.i
; CHECK-EMPTY:
; CHECK-NEXT:  entry.i:
; CHECK-NEXT:    %neg.i = icmp slt i32 %a, 0
; CHECK-NEXT:    br i1 %neg.i, label %flip.i, label %keep.i
; CHECK-EMPTY:
; CHECK-NEXT:  flip.i:
; CHECK-NEXT:    %m.i = sub i32 0, %a
; CHECK-NEXT:    br label %abs.exit
; CHECK-EMPTY:
; CHECK-NEXT:  keep.i:
; CHECK-NEXT:    br label %abs.exit
; CHECK-EMPTY:
; CHECK-NEXT:  abs.exit:
; CHECK-NEXT:    %r = phi i32 [ %m.i, %flip.i ], [ %a, %keep.i ]
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @two_returns(i32 %a) {
entry:
  %r = call i32 @abs(i32 %a)
  ret i32 %r
}

; CHECK-LABEL: define void @bump(
; CHECK-NEXT:    %v = load i32, ptr @g, align 4
; CHECK-NEXT:    %w = add i32 %v, 1
; CHECK-NEXT:    store i32 %w, ptr @g, align 4
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @bump() {
  %v = load i32, ptr @g
  %w = add i32 %v, 1
  store i32 %w, ptr @g
  ret void
}

; A void callee, inlined twice: two copies, renamed apart.
; CHECK-LABEL: define void @void_callee(
; CHECK-NEXT:    br label %1
; CHECK-EMPTY:
; CHECK-NEXT:  1:
; CHECK-NEXT:    %v.i = load i32, ptr @g, align 4
; CHECK-NEXT:    %w.i = add i32 %v.i, 1
; CHECK-NEXT:    store i32 %w.i, ptr @g, align 4
; CHECK-NEXT:    br label %bump.exit
; CHECK-EMPTY:
; CHECK-NEXT:  bump.exit:
; CHECK-NEXT:    br label %2
; CHECK-EMPTY:
; CHECK-NEXT:  2:
; CHECK-NEXT:    %v.i2 = load i32, ptr @g, align 4
; CHECK-NEXT:    %w.i3 = add i32 %v.i2, 1
; CHECK-NEXT:    store i32 %w.i3, ptr @g, align 4
; CHECK-NEXT:    br label %bump.exit1
; CHECK-EMPTY:
; CHECK-NEXT:  bump.exit1:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @void_callee() {
  call void @bump()
  call void @bump()
  ret void
}

; CHECK-LABEL: define i32 @local_var(
; CHECK-NEXT:    %slot = alloca i32, align 4
; CHECK-NEXT:    store i32 %x, ptr %slot, align 4
; CHECK-NEXT:    %v = load i32, ptr %slot, align 4
; CHECK-NEXT:    ret i32 %v
; CHECK-NEXT:  }
define i32 @local_var(i32 %x) {
  %slot = alloca i32
  store i32 %x, ptr %slot
  %v = load i32, ptr %slot
  ret i32 %v
}

; Section 2f: the callee's alloca goes to the caller's entry block, not
; into the loop, where it would allocate on every iteration.
; CHECK-LABEL: define i32 @alloca_in_loop(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %slot.i = alloca i32, align 4
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %local_var.exit ]
; CHECK-NEXT:    br label %0
; CHECK-EMPTY:
; CHECK-NEXT:  0:
; CHECK-NEXT:    store i32 %i, ptr %slot.i, align 4
; CHECK-NEXT:    %v = load i32, ptr %slot.i, align 4
; CHECK-NEXT:    br label %local_var.exit
; CHECK-EMPTY:
; CHECK-NEXT:  local_var.exit:
; CHECK-NEXT:    %i.next = add i32 %i, %v
; CHECK-NEXT:    %done = icmp sge i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %i.next
; CHECK-NEXT:  }
define i32 @alloca_in_loop(i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %v = call i32 @local_var(i32 %i)
  %i.next = add i32 %i, %v
  %done = icmp sge i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  ret i32 %i.next
}

; Section 4: @fact calls itself and @even/@odd call each other: those
; calls are never inlined.
; CHECK-LABEL: define i32 @fact(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %z = icmp eq i32 %n, 0
; CHECK-NEXT:    br i1 %z, label %base, label %rec
; CHECK-EMPTY:
; CHECK-NEXT:  base:
; CHECK-NEXT:    ret i32 1
; CHECK-EMPTY:
; CHECK-NEXT:  rec:
; CHECK-NEXT:    %m = sub i32 %n, 1
; CHECK-NEXT:    %f = call i32 @fact(i32 %m)
; CHECK-NEXT:    %r = mul i32 %n, %f
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @fact(i32 %n) {
entry:
  %z = icmp eq i32 %n, 0
  br i1 %z, label %base, label %rec
base:
  ret i32 1
rec:
  %m = sub i32 %n, 1
  %f = call i32 @fact(i32 %m)
  %r = mul i32 %n, %f
  ret i32 %r
}

; CHECK-LABEL: define i32 @even(
; CHECK-NEXT:    %z = icmp eq i32 %n, 0
; CHECK-NEXT:    br i1 %z, label %yes, label %no
; CHECK-EMPTY:
; CHECK-NEXT:  yes:
; CHECK-NEXT:    ret i32 1
; CHECK-EMPTY:
; CHECK-NEXT:  no:
; CHECK-NEXT:    %m = sub i32 %n, 1
; CHECK-NEXT:    %r = call i32 @odd(i32 %m)
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @even(i32 %n) {
  %z = icmp eq i32 %n, 0
  br i1 %z, label %yes, label %no
yes:
  ret i32 1
no:
  %m = sub i32 %n, 1
  %r = call i32 @odd(i32 %m)
  ret i32 %r
}

; CHECK-LABEL: define i32 @odd(
; CHECK-NEXT:    %z = icmp eq i32 %n, 0
; CHECK-NEXT:    br i1 %z, label %yes, label %no
; CHECK-EMPTY:
; CHECK-NEXT:  yes:
; CHECK-NEXT:    ret i32 0
; CHECK-EMPTY:
; CHECK-NEXT:  no:
; CHECK-NEXT:    %m = sub i32 %n, 1
; CHECK-NEXT:    %r = call i32 @even(i32 %m)
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @odd(i32 %n) {
  %z = icmp eq i32 %n, 0
  br i1 %z, label %yes, label %no
yes:
  ret i32 0
no:
  %m = sub i32 %n, 1
  %r = call i32 @even(i32 %m)
  ret i32 %r
}

; A recursive function can still be inlined into an OUTSIDE caller, once;
; the recursive call inside the copy stays a call.
; CHECK-LABEL: define i32 @call_recursive(
; CHECK-NEXT:    br label %entry.i
; CHECK-EMPTY:
; CHECK-NEXT:  entry.i:
; CHECK-NEXT:    %z.i = icmp eq i32 %a, 0
; CHECK-NEXT:    br i1 %z.i, label %base.i, label %rec.i
; CHECK-EMPTY:
; CHECK-NEXT:  base.i:
; CHECK-NEXT:    br label %fact.exit
; CHECK-EMPTY:
; CHECK-NEXT:  rec.i:
; CHECK-NEXT:    %m.i = sub i32 %a, 1
; CHECK-NEXT:    %f.i = call i32 @fact(i32 %m.i)
; CHECK-NEXT:    %r.i = mul i32 %a, %f.i
; CHECK-NEXT:    br label %fact.exit
; CHECK-EMPTY:
; CHECK-NEXT:  fact.exit:
; CHECK-NEXT:    %f = phi i32 [ 1, %base.i ], [ %r.i, %rec.i ]
; CHECK-NEXT:    br label %1
; CHECK-EMPTY:
; CHECK-NEXT:  1:
; CHECK-NEXT:    %z.i1 = icmp eq i32 %a, 0
; CHECK-NEXT:    br i1 %z.i1, label %yes.i, label %no.i
; CHECK-EMPTY:
; CHECK-NEXT:  yes.i:
; CHECK-NEXT:    br label %even.exit
; CHECK-EMPTY:
; CHECK-NEXT:  no.i:
; CHECK-NEXT:    %m.i2 = sub i32 %a, 1
; CHECK-NEXT:    %r.i3 = call i32 @odd(i32 %m.i2)
; CHECK-NEXT:    br label %even.exit
; CHECK-EMPTY:
; CHECK-NEXT:  even.exit:
; CHECK-NEXT:    %e = phi i32 [ 1, %yes.i ], [ %r.i3, %no.i ]
; CHECK-NEXT:    %r = add i32 %f, %e
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @call_recursive(i32 %a) {
  %f = call i32 @fact(i32 %a)
  %e = call i32 @even(i32 %a)
  %r = add i32 %f, %e
  ret i32 %r
}

; Section 3, with threshold=8: @big (10 instructions) is kept; @big_once
; is as big, but internal and called once, so it is inlined and deleted.
; CHECK-LABEL: define i32 @big(
; CHECK-NEXT:    %a1 = add i32 %x, 1
; CHECK-NEXT:    %a2 = mul i32 %a1, 3
; CHECK-NEXT:    %a3 = add i32 %a2, 4
; CHECK-NEXT:    %a4 = mul i32 %a3, 5
; CHECK-NEXT:    %a5 = add i32 %a4, 6
; CHECK-NEXT:    %a6 = mul i32 %a5, 7
; CHECK-NEXT:    %a7 = add i32 %a6, 8
; CHECK-NEXT:    %a8 = mul i32 %a7, 9
; CHECK-NEXT:    %a9 = add i32 %a8, 10
; CHECK-NEXT:    ret i32 %a9
; CHECK-NEXT:  }
define i32 @big(i32 %x) {
  %a1 = add i32 %x, 1
  %a2 = mul i32 %a1, 3
  %a3 = add i32 %a2, 4
  %a4 = mul i32 %a3, 5
  %a5 = add i32 %a4, 6
  %a6 = mul i32 %a5, 7
  %a7 = add i32 %a6, 8
  %a8 = mul i32 %a7, 9
  %a9 = add i32 %a8, 10
  ret i32 %a9
}

define internal i32 @big_once(i32 %x) {
  %a1 = add i32 %x, 1
  %a2 = mul i32 %a1, 3
  %a3 = add i32 %a2, 4
  %a4 = mul i32 %a3, 5
  %a5 = add i32 %a4, 6
  %a6 = mul i32 %a5, 7
  %a7 = add i32 %a6, 8
  %a8 = mul i32 %a7, 9
  %a9 = add i32 %a8, 10
  ret i32 %a9
}

; CHECK-LABEL: define i32 @size_policy(
; CHECK-NEXT:    %b = call i32 @big(i32 %a)
; CHECK-NEXT:    br label %1
; CHECK-EMPTY:
; CHECK-NEXT:  1:
; CHECK-NEXT:    %a1.i = add i32 %b, 1
; CHECK-NEXT:    %a2.i = mul i32 %a1.i, 3
; CHECK-NEXT:    %a3.i = add i32 %a2.i, 4
; CHECK-NEXT:    %a4.i = mul i32 %a3.i, 5
; CHECK-NEXT:    %a5.i = add i32 %a4.i, 6
; CHECK-NEXT:    %a6.i = mul i32 %a5.i, 7
; CHECK-NEXT:    %a7.i = add i32 %a6.i, 8
; CHECK-NEXT:    %a8.i = mul i32 %a7.i, 9
; CHECK-NEXT:    %c = add i32 %a8.i, 10
; CHECK-NEXT:    br label %big_once.exit
; CHECK-EMPTY:
; CHECK-NEXT:  big_once.exit:
; CHECK-NEXT:    ret i32 %c
; CHECK-NEXT:  }
define i32 @size_policy(i32 %a) {
  %b = call i32 @big(i32 %a)
  %c = call i32 @big_once(i32 %b)
  ret i32 %c
}

; Section 3: noinline is respected; alwaysinline wins over the size.
; CHECK-LABEL: define i32 @never(
; CHECK-NEXT:    %r = add i32 %x, 1
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @never(i32 %x) noinline {
  %r = add i32 %x, 1
  ret i32 %r
}

; CHECK-LABEL: define i32 @always(
; CHECK-NEXT:    %a1 = add i32 %x, 1
; CHECK-NEXT:    %a2 = mul i32 %a1, 3
; CHECK-NEXT:    %a3 = add i32 %a2, 4
; CHECK-NEXT:    %a4 = mul i32 %a3, 5
; CHECK-NEXT:    %a5 = add i32 %a4, 6
; CHECK-NEXT:    %a6 = mul i32 %a5, 7
; CHECK-NEXT:    %a7 = add i32 %a6, 8
; CHECK-NEXT:    %a8 = mul i32 %a7, 9
; CHECK-NEXT:    %a9 = add i32 %a8, 10
; CHECK-NEXT:    ret i32 %a9
; CHECK-NEXT:  }
define i32 @always(i32 %x) alwaysinline {
  %a1 = add i32 %x, 1
  %a2 = mul i32 %a1, 3
  %a3 = add i32 %a2, 4
  %a4 = mul i32 %a3, 5
  %a5 = add i32 %a4, 6
  %a6 = mul i32 %a5, 7
  %a7 = add i32 %a6, 8
  %a8 = mul i32 %a7, 9
  %a9 = add i32 %a8, 10
  ret i32 %a9
}

; CHECK-LABEL: define i32 @attributes(
; CHECK-NEXT:    %n = call i32 @never(i32 %a)
; CHECK-NEXT:    br label %1
; CHECK-EMPTY:
; CHECK-NEXT:  1:
; CHECK-NEXT:    %a1.i = add i32 %n, 1
; CHECK-NEXT:    %a2.i = mul i32 %a1.i, 3
; CHECK-NEXT:    %a3.i = add i32 %a2.i, 4
; CHECK-NEXT:    %a4.i = mul i32 %a3.i, 5
; CHECK-NEXT:    %a5.i = add i32 %a4.i, 6
; CHECK-NEXT:    %a6.i = mul i32 %a5.i, 7
; CHECK-NEXT:    %a7.i = add i32 %a6.i, 8
; CHECK-NEXT:    %a8.i = mul i32 %a7.i, 9
; CHECK-NEXT:    %y = add i32 %a8.i, 10
; CHECK-NEXT:    br label %always.exit
; CHECK-EMPTY:
; CHECK-NEXT:  always.exit:
; CHECK-NEXT:    ret i32 %y
; CHECK-NEXT:  }
define i32 @attributes(i32 %a) {
  %n = call i32 @never(i32 %a)
  %y = call i32 @always(i32 %n)
  ret i32 %y
}

define internal i32 @c(i32 %x) {
  %r = add i32 %x, 1
  ret i32 %r
}

define internal i32 @b(i32 %x) {
  %r = call i32 @c(i32 %x)
  %s = mul i32 %r, 2
  ret i32 %s
}

; Section 4, bottom-up: @c goes into @b first; then @b, still small, goes
; into @a. Both are internal and no longer called: deleted.
; CHECK-LABEL: define i32 @a(
; CHECK-NEXT:    br label %1
; CHECK-EMPTY:
; CHECK-NEXT:  1:
; CHECK-NEXT:    br label %2
; CHECK-EMPTY:
; CHECK-NEXT:  2:
; CHECK-NEXT:    %r.i = add i32 %x, 1
; CHECK-NEXT:    br label %c.exit.i
; CHECK-EMPTY:
; CHECK-NEXT:  c.exit.i:
; CHECK-NEXT:    %r = mul i32 %r.i, 2
; CHECK-NEXT:    br label %b.exit
; CHECK-EMPTY:
; CHECK-NEXT:  b.exit:
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @a(i32 %x) {
  %r = call i32 @b(i32 %x)
  ret i32 %r
}

; DELETED-NOT: define {{.*}} @big_once(
; DELETED-NOT: define {{.*}} @b(
; DELETED-NOT: define {{.*}} @c(
