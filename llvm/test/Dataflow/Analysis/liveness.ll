; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<liveness>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; For each block, in function order: the values live at its start and at its
; end, in the order arguments first, then instructions. In builds with
; assertions enabled, the analysis also checks itself against a walk from
; each use back to its definition.

; The worked example from Liveness.h: a counting loop. %n is live all
; through the loop; %sum is live-out at loop but not live-in (its phi
; defines it there); %i.next reaches its phi on the back edge only; %cmp is
; used in its own block and is never live across a block boundary.
; CHECK-LABEL: Liveness for function 'worked_example':
; CHECK-NEXT:    %entry
; CHECK-NEXT:      live-in:  %n
; CHECK-NEXT:      live-out: %n
; CHECK-NEXT:    %loop
; CHECK-NEXT:      live-in:  %n
; CHECK-NEXT:      live-out: %n %i %sum
; CHECK-NEXT:    %body
; CHECK-NEXT:      live-in:  %n %i %sum
; CHECK-NEXT:      live-out: %n %sum.next %i.next
; CHECK-NEXT:    %exit
; CHECK-NEXT:      live-in:  %sum
; CHECK-NEXT:      live-out: none
define i32 @worked_example(i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
  %sum = phi i32 [ 0, %entry ], [ %sum.next, %body ]
  %cmp = icmp slt i32 %i, %n
  br i1 %cmp, label %body, label %exit
body:
  %sum.next = add i32 %sum, %i
  %i.next = add i32 %i, 1
  br label %loop
exit:
  ret i32 %sum
}

; Straight-line code: a value nobody reads (%dead) is never live, and a
; value is live only from its definition to its last use.
; CHECK-LABEL: Liveness for function 'straight_line':
; CHECK-NEXT:    %entry
; CHECK-NEXT:      live-in:  %a %b
; CHECK-NEXT:      live-out: %x
; CHECK-NEXT:    %next
; CHECK-NEXT:      live-in:  %x
; CHECK-NEXT:      live-out: none
define i32 @straight_line(i32 %a, i32 %b) {
entry:
  %dead = add i32 %a, 1
  %x = mul i32 %a, %b
  br label %next
next:
  ret i32 %x
}

; A "may" problem: %x is read on only one of the two paths out of entry,
; and that is enough to make it live-out at entry.
; CHECK-LABEL: Liveness for function 'one_path':
; CHECK-NEXT:    %entry
; CHECK-NEXT:      live-in:  %c %a
; CHECK-NEXT:      live-out: %x
; CHECK-NEXT:    %then
; CHECK-NEXT:      live-in:  %x
; CHECK-NEXT:      live-out: %y
; CHECK-NEXT:    %join
; CHECK-NEXT:      live-in:  none
; CHECK-NEXT:      live-out: none
define i32 @one_path(i1 %c, i32 %a) {
entry:
  %x = add i32 %a, 1
  br i1 %c, label %then, label %join
then:
  %y = mul i32 %x, 2
  br label %join
join:
  %r = phi i32 [ %y, %then ], [ 0, %entry ]
  ret i32 %r
}

; Phi operands are read on their incoming edge: %a is live through left
; only and %b through right only; neither is live-in at join.
; CHECK-LABEL: Liveness for function 'phi_edges':
; CHECK-NEXT:    %entry
; CHECK-NEXT:      live-in:  %c %a %b
; CHECK-NEXT:      live-out: %a %b
; CHECK-NEXT:    %left
; CHECK-NEXT:      live-in:  %a
; CHECK-NEXT:      live-out: %a
; CHECK-NEXT:    %right
; CHECK-NEXT:      live-in:  %b
; CHECK-NEXT:      live-out: %b
; CHECK-NEXT:    %join
; CHECK-NEXT:      live-in:  none
; CHECK-NEXT:      live-out: none
define i32 @phi_edges(i1 %c, i32 %a, i32 %b) {
entry:
  br i1 %c, label %left, label %right
left:
  br label %join
right:
  br label %join
join:
  %x = phi i32 [ %a, %left ], [ %b, %right ]
  ret i32 %x
}

; A value defined before a loop and read after it (%x) is live in every
; block of the loop, though the loop never reads it.
; CHECK-LABEL: Liveness for function 'live_through_loop':
; CHECK-NEXT:    %entry
; CHECK-NEXT:      live-in:  %a %n
; CHECK-NEXT:      live-out: %n %x
; CHECK-NEXT:    %loop
; CHECK-NEXT:      live-in:  %n %x
; CHECK-NEXT:      live-out: %n %x %i.next
; CHECK-NEXT:    %exit
; CHECK-NEXT:      live-in:  %x
; CHECK-NEXT:      live-out: none
define i32 @live_through_loop(i32 %a, i32 %n) {
entry:
  %x = mul i32 %a, %a
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %i.next = add i32 %i, 1
  %done = icmp eq i32 %i.next, %n
  br i1 %done, label %exit, label %loop
exit:
  ret i32 %x
}

; No exit block, so no boundary: the infinite loop starts from the empty
; set and still finds %q live around the back edge.
; CHECK-LABEL: Liveness for function 'infinite_loop':
; CHECK-NEXT:    %entry
; CHECK-NEXT:      live-in:  %a
; CHECK-NEXT:      live-out: %a
; CHECK-NEXT:    %loop
; CHECK-NEXT:      live-in:  none
; CHECK-NEXT:      live-out: %q
define void @infinite_loop(i32 %a) {
entry:
  br label %loop
loop:
  %p = phi i32 [ %a, %entry ], [ %q, %loop ]
  %q = add i32 %p, 1
  br label %loop
}

; Unreachable blocks are solved too. In unreachable code an instruction may
; read itself; that read comes before the definition, so %x is live-in at
; %dead.
; CHECK-LABEL: Liveness for function 'unreachable':
; CHECK-NEXT:    %entry
; CHECK-NEXT:      live-in:  %a
; CHECK-NEXT:      live-out: none
; CHECK-NEXT:    %dead
; CHECK-NEXT:      live-in:  %a %x
; CHECK-NEXT:      live-out: %a %x
define i32 @unreachable(i32 %a) {
entry:
  ret i32 %a
dead:
  %x = add i32 %x, %a
  br label %dead
}
