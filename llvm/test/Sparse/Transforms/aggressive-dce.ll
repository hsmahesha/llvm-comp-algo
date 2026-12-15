; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=aggressive-dce -S %s \
; RUN:   | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT, so nothing else may
; remain. In builds with assertions enabled, the pass also verifies the IR
; and checks that no side effect or return was deleted.

declare void @use(i32)
declare i1 @more()

; The worked example from ADCE.h: the if/else computes a value nobody
; useful reads. The values, the branch and the else arm all go; the empty
; jumps stay for simplifycfg.
; CHECK-LABEL: define i32 @worked_example(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %then
; CHECK-EMPTY:
; CHECK-NEXT:  then:
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    call void @use(i32 %a)
; CHECK-NEXT:    ret i32 %a
; CHECK-NEXT:  }
define i32 @worked_example(i1 %c, i32 %a) {
entry:
  br i1 %c, label %then, label %else
then:
  %x1 = add i32 %a, 1
  br label %join
else:
  %x2 = mul i32 %a, 2
  br label %join
join:
  %x = phi i32 [ %x1, %then ], [ %x2, %else ]
  call void @use(i32 %a)
  ret i32 %a
}

; Simple DCE's limitation a (SimpleDCE.h, section 5): a dead cycle. %i and
; %i.next use each other, but nothing useful uses either. The loop itself
; stays: its branch reads the call.
; CHECK-LABEL: define void @dead_cycle(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %loop
; CHECK-EMPTY:
; CHECK-NEXT:  loop:
; CHECK-NEXT:    %c = call i1 @more()
; CHECK-NEXT:    br i1 %c, label %loop, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @dead_cycle() {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %i.next = add i32 %i, 1
  %c = call i1 @more()
  br i1 %c, label %loop, label %exit
exit:
  ret void
}

; Simple DCE's limitation b: a dead branch. Nothing live depends on it, so
; it becomes a jump and the else arm goes.
; CHECK-LABEL: define void @dead_branch(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %then
; CHECK-EMPTY:
; CHECK-NEXT:  then:
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @dead_branch(i1 %c) {
entry:
  br i1 %c, label %then, label %else
then:
  br label %join
else:
  br label %join
join:
  %x = phi i32 [ 1, %then ], [ 2, %else ]
  ret void
}

; A call in one arm is control dependent on the branch: the branch stays.
; CHECK-LABEL: define void @live_arm(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %then, label %join
; CHECK-EMPTY:
; CHECK-NEXT:  then:
; CHECK-NEXT:    call void @use(i32 1)
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @live_arm(i1 %c) {
entry:
  br i1 %c, label %then, label %join
then:
  call void @use(i32 1)
  br label %join
join:
  ret void
}

; ADCE.h, section 4: a live phi needs the edges its values arrive on, so the
; branch choosing between them stays, though both arms are empty.
; CHECK-LABEL: define i32 @phi_keeps_branch(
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
; CHECK-NEXT:    %x = phi i32 [ 1, %then ], [ 2, %else ]
; CHECK-NEXT:    ret i32 %x
; CHECK-NEXT:  }
define i32 @phi_keeps_branch(i1 %c) {
entry:
  br i1 %c, label %then, label %else
then:
  br label %join
else:
  br label %join
join:
  %x = phi i32 [ 1, %then ], [ 2, %else ]
  ret i32 %x
}

; ADCE.h, section 5: a loop with no useful work. Without mustprogress it
; might never finish (for some %n it would, here it always does, but ADCE
; does not know), so its back edge is a root: the loop and everything it
; needs to decide when to stop stay.
; CHECK-LABEL: define void @dead_loop_kept(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i1, %body ]
; CHECK-NEXT:    %c = icmp slt i32 %i, %n
; CHECK-NEXT:    br i1 %c, label %body, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %i1 = add i32 %i, 1
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @dead_loop_kept(i32 %n) {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i1, %body ]
  %c = icmp slt i32 %i, %n
  br i1 %c, label %body, label %exit
body:
  %i1 = add i32 %i, 1
  br label %header
exit:
  ret void
}

; The same loop with mustprogress: it may be assumed to finish, so it is
; deleted. The header's branch jumps straight to its ipdom, %exit.
; CHECK-LABEL: define void @dead_loop_removed(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    br label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @dead_loop_removed(i32 %n) mustprogress {
entry:
  br label %header
header:
  %i = phi i32 [ 0, %entry ], [ %i1, %body ]
  %c = icmp slt i32 %i, %n
  br i1 %c, label %body, label %exit
body:
  %i1 = add i32 %i, 1
  br label %header
exit:
  ret void
}

; A branch into code that never exits stays, even with mustprogress:
; post-dominance cannot see that %entry decides whether %exit runs
; (ControlDependence.h, section 7).
; CHECK-LABEL: define void @into_infinite_loop(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %spin, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  spin:
; CHECK-NEXT:    br label %spin
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @into_infinite_loop(i1 %c) mustprogress {
entry:
  br i1 %c, label %spin, label %exit
spin:
  br label %spin
exit:
  ret void
}

; Nested dead ifs: the outer branch jumps straight to its ipdom %join, and
; the whole region below it becomes unreachable and goes.
; CHECK-LABEL: define i32 @nested(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    ret i32 %a
; CHECK-NEXT:  }
define i32 @nested(i1 %c, i1 %d, i32 %a) {
entry:
  br i1 %c, label %outer, label %join
outer:
  %x = add i32 %a, 1
  br i1 %d, label %inner, label %ojoin
inner:
  %y = mul i32 %x, 2
  br label %ojoin
ojoin:
  %z = phi i32 [ %x, %outer ], [ %y, %inner ]
  br label %join
join:
  %r = phi i32 [ 0, %entry ], [ %z, %ojoin ]
  ret i32 %a
}

; A dead switch with two cases to the same block: all three edges go but
; the one to the ipdom, and the phi entries with them.
; CHECK-LABEL: define void @dead_switch(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %join
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @dead_switch(i32 %v) {
entry:
  switch i32 %v, label %join [
    i32 0, label %a
    i32 1, label %a
  ]
a:
  br label %join
join:
  %p = phi i32 [ 0, %entry ], [ 1, %a ]
  ret void
}
