; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=sparse-cond-const-prop \
; RUN:   -S %s | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT, so nothing else may
; remain. In builds with assertions enabled, the pass also checks that its
; solution is a fixed point, and verifies the IR it produces.

declare i1 @more()
declare i32 @get()

; The worked example from SCCP.h: %i is 1 only if %else never runs, and
; %else never runs only if %i is 1. Solved together, both hold.
; CHECK-LABEL: define i32 @worked_example(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    br label %then
; CHECK-EMPTY:
; CHECK-NEXT:  then:
; CHECK-NEXT:    br label %latch
; CHECK-EMPTY:
; CHECK-NEXT:  latch:
; CHECK-NEXT:    %again = call i1 @more()
; CHECK-NEXT:    br i1 %again, label %loop, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 1
; CHECK-NEXT:  }
define i32 @worked_example() {
entry:
  br label %loop
loop:
  %i = phi i32 [ 1, %entry ], [ %i.next, %latch ]
  %c = icmp eq i32 %i, 1
  br i1 %c, label %then, label %else
then:
  br label %latch
else:
  br label %latch
latch:
  %i.next = phi i32 [ %i, %then ], [ 2, %else ]
  %again = call i1 @more()
  br i1 %again, label %loop, label %exit
exit:
  ret i32 %i
}

; Simple constant propagation's limitation a (SimpleConstProp.h, section
; 5): a constant carried around a loop. Optimism resolves the circle.
; CHECK-LABEL: define i32 @loop_carried(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %again = call i1 @more()
; CHECK-NEXT:    br i1 %again, label %loop, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret i32 1
; CHECK-NEXT:  }
define i32 @loop_carried() {
entry:
  br label %loop
loop:
  %i = phi i32 [ 1, %entry ], [ %i2, %loop ]
  %i2 = mul i32 %i, 1
  %again = call i1 @more()
  br i1 %again, label %loop, label %exit
exit:
  ret i32 %i
}

; Limitation b: a branch never taken. The phi ignores the input from %then,
; whose edge never becomes executable, and %then is deleted.
; CHECK-LABEL: define i32 @never_taken(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %else
; CHECK-EMPTY:
; CHECK-NEXT:  else:
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    ret i32 1
; CHECK-NEXT:  }
define i32 @never_taken() {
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

; A switch on a constant takes one case: only that edge is executable.
; CHECK-LABEL: define i32 @constant_switch(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %b
; CHECK-EMPTY:
; CHECK-NEXT:  b:
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    ret i32 20
; CHECK-NEXT:  }
define i32 @constant_switch() {
entry:
  %v = add i32 1, 1
  switch i32 %v, label %d [
    i32 1, label %a
    i32 2, label %b
  ]
a:
  br label %join
b:
  br label %join
d:
  br label %join
join:
  %p = phi i32 [ 10, %a ], [ 20, %b ], [ 30, %d ]
  ret i32 %p
}

; A branch on an argument (overdefined) can go both ways. %p gets 1 on both
; edges, so it is 1; %q gets 1 and 2, so it is overdefined, and so is %r.
; CHECK-LABEL: define i32 @argument_branch(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %then, label %else
; CHECK-EMPTY:
; CHECK-NEXT:  then:
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  else:
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    %q = phi i32 [ 1, %then ], [ 2, %else ]
; CHECK-NEXT:    %r = add i32 1, %q
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @argument_branch(i1 %c) {
entry:
  br i1 %c, label %then, label %else
then:
  br label %join
else:
  br label %join
join:
  %p = phi i32 [ 1, %then ], [ 1, %else ]
  %q = phi i32 [ 1, %then ], [ 2, %else ]
  %r = add i32 %p, %q
  ret i32 %r
}

; A call is overdefined, and so is anything computed from it: SCCP does
; not know that x * 0 is 0 (an identity, instsimplify's job).
; CHECK-LABEL: define i32 @call_result(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %x = call i32 @get()
; CHECK-NEXT:    %y = mul i32 %x, 0
; CHECK-NEXT:    ret i32 %y
; CHECK-NEXT:  }
define i32 @call_result() {
entry:
  %x = call i32 @get()
  %y = mul i32 %x, 0
  ret i32 %y
}

; A whole region behind a never-taken branch, with a branch of its own
; that is never evaluated: all of it goes.
; CHECK-LABEL: define i32 @nested(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %a
; CHECK-EMPTY:
; CHECK-NEXT:  a:
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    ret i32 1
; CHECK-NEXT:  }
define i32 @nested(i1 %d) {
entry:
  br i1 true, label %a, label %b
a:
  br label %join
b:
  br i1 %d, label %b1, label %b2
b1:
  br label %join
b2:
  br label %join
join:
  %p = phi i32 [ 1, %a ], [ 2, %b1 ], [ 3, %b2 ]
  ret i32 %p
}
