; RUN: opt -load-pass-plugin=%compalgo_plugin \
; RUN:   -passes=loop-invariant-code-motion -S %s | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT. In builds with
; assertions enabled, the pass checks that nothing it could hoist or sink is
; left in any loop, and verifies the IR it produces.

; LICM.h, section 3: lazy-code-motion.ll's while_loop, which PRE leaves
; alone. a * b cannot trap, so speculating it into the preheader is fine.
; CHECK-LABEL: define i32 @while_loop(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %t = mul i32 %a, %b
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
; CHECK-NEXT:    %s = phi i32 [ 0, %entry ], [ %s.next, %body ]
; CHECK-NEXT:    %done = icmp eq i32 %i, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %s.next = add i32 %s, %t
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %s
; CHECK-NEXT:  }
define i32 @while_loop(i32 %a, i32 %b, i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
  %s = phi i32 [ 0, %entry ], [ %s.next, %body ]
  %done = icmp eq i32 %i, %n
  br i1 %done, label %exit, label %body
body:
  %t = mul i32 %a, %b
  %s.next = add i32 %s, %t
  %i.next = add i32 %i, 1
  br label %header
exit:
  ret i32 %s
}

; Section 1: one sweep hoists %u too, as %t is outside by then. %v uses
; %i, a phi: it stays. %t keeps its nsw (section 7).
; CHECK-LABEL: define i32 @chain(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %t = mul nsw i32 %a, %b
; CHECK-NEXT:    %u = add i32 %t, %c
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
; CHECK-NEXT:    %s = phi i32 [ 0, %entry ], [ %s.next, %body ]
; CHECK-NEXT:    %done = icmp eq i32 %i, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %v = add i32 %u, %i
; CHECK-NEXT:    %s.next = add i32 %s, %v
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %s
; CHECK-NEXT:  }
define i32 @chain(i32 %a, i32 %b, i32 %c, i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
  %s = phi i32 [ 0, %entry ], [ %s.next, %body ]
  %done = icmp eq i32 %i, %n
  br i1 %done, label %exit, label %body
body:
  %t = mul nsw i32 %a, %b
  %u = add i32 %t, %c
  %v = add i32 %u, %i
  %s.next = add i32 %s, %v
  %i.next = add i32 %i, 1
  br label %header
exit:
  ret i32 %s
}

; Section 2: the division might trap (b == 0), and %body does not run on
; the path that leaves at once: neither rule holds, so it stays.
; CHECK-LABEL: define i32 @div_while(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
; CHECK-NEXT:    %s = phi i32 [ 0, %entry ], [ %s.next, %body ]
; CHECK-NEXT:    %done = icmp eq i32 %i, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %q = sdiv i32 %a, %b
; CHECK-NEXT:    %s.next = add i32 %s, %q
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %s
; CHECK-NEXT:  }
define i32 @div_while(i32 %a, i32 %b, i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
  %s = phi i32 [ 0, %entry ], [ %s.next, %body ]
  %done = icmp eq i32 %i, %n
  br i1 %done, label %exit, label %body
body:
  %q = sdiv i32 %a, %b
  %s.next = add i32 %s, %q
  %i.next = add i32 %i, 1
  br label %header
exit:
  ret i32 %s
}

; Section 2b: in a do-while loop the division is in the header, which
; dominates the exit: it runs anyway, so it is hoisted.
; CHECK-LABEL: define i32 @div_do_while(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %q = sdiv i32 %a, %b
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %s = phi i32 [ 0, %entry ], [ %s.next, %loop ]
; CHECK-NEXT:    %s.next = add i32 %s, %q
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %s.next
; CHECK-NEXT:  }
define i32 @div_do_while(i32 %a, i32 %b, i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %s = phi i32 [ 0, %entry ], [ %s.next, %loop ]
  %q = sdiv i32 %a, %b
  %s.next = add i32 %s, %q
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  ret i32 %s.next
}

; Section 4: nothing in the loop writes memory, and the load runs anyway.
; CHECK-LABEL: define i32 @load_no_writes(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %v = load i32, ptr %p, align 4
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %s = phi i32 [ 0, %entry ], [ %s.next, %loop ]
; CHECK-NEXT:    %s.next = add i32 %s, %v
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %s.next
; CHECK-NEXT:  }
define i32 @load_no_writes(ptr %p, i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %s = phi i32 [ 0, %entry ], [ %s.next, %loop ]
  %v = load i32, ptr %p
  %s.next = add i32 %s, %v
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  ret i32 %s.next
}

; Section 4: the store through %q may change *%p (no alias analysis).
; CHECK-LABEL: define i32 @load_with_store(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %s = phi i32 [ 0, %entry ], [ %s.next, %loop ]
; CHECK-NEXT:    %v = load i32, ptr %p, align 4
; CHECK-NEXT:    store i32 %i, ptr %q, align 4
; CHECK-NEXT:    %s.next = add i32 %s, %v
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %s.next
; CHECK-NEXT:  }
define i32 @load_with_store(ptr %p, ptr %q, i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %s = phi i32 [ 0, %entry ], [ %s.next, %loop ]
  %v = load i32, ptr %p
  store i32 %i, ptr %q
  %s.next = add i32 %s, %v
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  ret i32 %s.next
}

; Section 6: inner loop first. %t and %u leave %inner for its preheader,
; %outer; then %t, invariant in %outer too, leaves it as well. %u uses %j,
; which changes in %outer: it stays there.
; CHECK-LABEL: define i32 @nested(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %t = mul i32 %a, %b
; CHECK-NEXT:    br label %outer
; CHECK-EMPTY:
; CHECK-NEXT:  outer:
; CHECK-NEXT:    %j = phi i32 [ 0, %entry ], [ %j.next, %outer.latch ]
; CHECK-NEXT:    %s = phi i32 [ 0, %entry ], [ %s.out, %outer.latch ]
; CHECK-NEXT:    %u = add i32 %t, %j
; CHECK-NEXT:    br label %inner
; CHECK-EMPTY:
; CHECK-NEXT:  inner:
; CHECK-NEXT:    %k = phi i32 [ 0, %outer ], [ %k.next, %inner ]
; CHECK-NEXT:    %s.in = phi i32 [ %s, %outer ], [ %s.next, %inner ]
; CHECK-NEXT:    %s.next = add i32 %s.in, %u
; CHECK-NEXT:    %k.next = add i32 %k, 1
; CHECK-NEXT:    %kd = icmp eq i32 %k.next, %m
; CHECK-NEXT:    br i1 %kd, label %outer.latch, label %inner
; CHECK-EMPTY:
; CHECK-NEXT:  outer.latch:
; CHECK-NEXT:    %s.out = phi i32 [ %s.next, %inner ]
; CHECK-NEXT:    %j.next = add i32 %j, 1
; CHECK-NEXT:    %jd = icmp eq i32 %j.next, %n
; CHECK-NEXT:    br i1 %jd, label %exit, label %outer
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %s.out
; CHECK-NEXT:  }
define i32 @nested(i32 %a, i32 %b, i32 %n, i32 %m) {
entry:
  br label %outer
outer:
  %j = phi i32 [ 0, %entry ], [ %j.next, %outer.latch ]
  %s = phi i32 [ 0, %entry ], [ %s.out, %outer.latch ]
  br label %inner
inner:
  %k = phi i32 [ 0, %outer ], [ %k.next, %inner ]
  %s.in = phi i32 [ %s, %outer ], [ %s.next, %inner ]
  %t = mul i32 %a, %b
  %u = add i32 %t, %j
  %s.next = add i32 %s.in, %u
  %k.next = add i32 %k, 1
  %kd = icmp eq i32 %k.next, %m
  br i1 %kd, label %outer.latch, label %inner
outer.latch:
  %s.out = phi i32 [ %s.next, %inner ]
  %j.next = add i32 %j, 1
  %jd = icmp eq i32 %j.next, %n
  br i1 %jd, label %exit, label %outer
exit:
  ret i32 %s.out
}

; Section 5: two edges enter %loop from outside. A preheader is made, the
; phi split between it and the header, and %t hoisted into it.
; CHECK-LABEL: define i32 @no_preheader(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %loop.preheader, label %other
; CHECK-EMPTY:
; CHECK-NEXT:  other:
; CHECK-NEXT:    br label %loop.preheader
; CHECK-EMPTY:
; CHECK-NEXT:  loop.preheader:
; CHECK-NEXT:    %i.ph = phi i32 [ 1, %other ], [ 0, %entry ]
; CHECK-NEXT:    %t = mul i32 %a, %b
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ %i.next, %loop ], [ %i.ph, %loop.preheader ]
; CHECK-NEXT:    %i.next = add i32 %i, %t
; CHECK-NEXT:    %done = icmp sgt i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %i.next
; CHECK-NEXT:  }
define i32 @no_preheader(i32 %a, i32 %b, i32 %n, i1 %c) {
entry:
  br i1 %c, label %loop, label %other
other:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ 1, %other ], [ %i.next, %loop ]
  %t = mul i32 %a, %b
  %i.next = add i32 %i, %t
  %done = icmp sgt i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  ret i32 %i.next
}

; Sinking (section 9).

declare void @use(i32)

; LICM.h, section 9: %t changes every iteration, so it cannot be hoisted,
; but only its last value is used, after the loop: it sinks to %exit.
; CHECK-LABEL: define i32 @sink_basic(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    %t = mul i32 %i, %c
; CHECK-NEXT:    ret i32 %t
; CHECK-NEXT:  }
define i32 @sink_basic(i32 %c, i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %t = mul i32 %i, %c
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  ret i32 %t
}

; Section 9: bottom-up, %u sinks first, then %t follows it, in front.
; CHECK-LABEL: define i32 @sink_chain(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    %t = mul i32 %i, 4
; CHECK-NEXT:    %u = add i32 %t, 1
; CHECK-NEXT:    ret i32 %u
; CHECK-NEXT:  }
define i32 @sink_chain(i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %t = mul i32 %i, 4
  %u = add i32 %t, 1
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  ret i32 %u
}

; Section 9b: the loop uses %t on every iteration: real work, it stays.
; CHECK-LABEL: define i32 @used_in_loop(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %t = mul i32 %i, %c
; CHECK-NEXT:    call void @use(i32 %t)
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %t
; CHECK-NEXT:  }
define i32 @used_in_loop(i32 %c, i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %t = mul i32 %i, %c
  call void @use(i32 %t)
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  ret i32 %t
}

; Section 9c: two exit blocks: not sunk here (LLVM would clone %t into
; each exit that needs it).
; CHECK-LABEL: define i32 @two_exits(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %latch ]
; CHECK-NEXT:    %t = mul i32 %i, %c
; CHECK-NEXT:    br i1 %b, label %early, label %latch
; CHECK-EMPTY:
; CHECK-NEXT:  latch:
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  early:
; CHECK-NEXT:    ret i32 0
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %t
; CHECK-NEXT:  }
define i32 @two_exits(i32 %c, i32 %n, i1 %b) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %latch ]
  %t = mul i32 %i, %c
  br i1 %b, label %early, label %latch
latch:
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
early:
  ret i32 0
exit:
  ret i32 %t
}

; Section 9b: an exit phi (LCSSA form) uses %t: not sunk here.
; CHECK-LABEL: define i32 @exit_phi(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %t = mul i32 %i, %c
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    %t.lcssa = phi i32 [ %t, %loop ]
; CHECK-NEXT:    ret i32 %t.lcssa
; CHECK-NEXT:  }
define i32 @exit_phi(i32 %c, i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %t = mul i32 %i, %c
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  %t.lcssa = phi i32 [ %t, %loop ]
  ret i32 %t.lcssa
}

; Section 9a: a load is never sunk; the store after it in the same
; iteration could change what it reads. %q is used by the load, in the
; loop: it stays too.
; CHECK-LABEL: define i32 @load_after(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %q = getelementptr i32, ptr %p, i32 %i
; CHECK-NEXT:    %v = load i32, ptr %q, align 4
; CHECK-NEXT:    store i32 %i, ptr %p, align 4
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %done = icmp eq i32 %i.next, %n
; CHECK-NEXT:    br i1 %done, label %exit, label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 %v
; CHECK-NEXT:  }
define i32 @load_after(ptr %p, i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %q = getelementptr i32, ptr %p, i32 %i
  %v = load i32, ptr %q
  store i32 %i, ptr %p
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  ret i32 %v
}
