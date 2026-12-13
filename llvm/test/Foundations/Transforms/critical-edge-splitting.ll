; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=split-critical-edges \
; RUN:   -S %s | FileCheck %s

; LLVM's own pass must give exactly the same result, so the same CHECK
; lines are run against it too.
; RUN: opt -passes=break-crit-edges -S %s | FileCheck %s

; Each critical edge P -> S gets a new block P.S_crit_edge, placed right
; after P, that only jumps to S; the phis in S name the new block instead of
; P.

; The worked example from CriticalEdgeSplitting.h: only entry -> join is
; critical.
; CHECK-LABEL: define i32 @worked_example(
; CHECK:       entry:
; CHECK-NEXT:    br i1 %c, label %then, label %entry.join_crit_edge
; CHECK:       entry.join_crit_edge:
; CHECK-NEXT:    br label %join
; CHECK:       then:
; CHECK-NEXT:    br label %join
; CHECK:       join:
; CHECK-NEXT:    %x = phi i32 [ 1, %entry.join_crit_edge ], [ 2, %then ]
define i32 @worked_example(i1 %c) {
entry:
  br i1 %c, label %then, label %join
then:
  br label %join
join:
  %x = phi i32 [ 1, %entry ], [ 2, %then ]
  ret i32 %x
}

; The lost-copy example: the back edge loop -> loop is critical. loop -> exit
; is not (exit has one predecessor), and neither is entry -> loop (entry has
; one successor).
; CHECK-LABEL: define i32 @lost_copy(
; CHECK:       loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop.loop_crit_edge ]
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %c = icmp slt i32 %i.next, %n
; CHECK-NEXT:    br i1 %c, label %loop.loop_crit_edge, label %exit
; CHECK:       loop.loop_crit_edge:
; CHECK-NEXT:    br label %loop
; CHECK:       exit:
; CHECK-NEXT:    ret i32 %i
define i32 @lost_copy(i32 %n) {
entry:
  br label %loop
loop:
  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
  %i.next = add i32 %i, 1
  %c = icmp slt i32 %i.next, %n
  br i1 %c, label %loop, label %exit
exit:
  ret i32 %i
}

; Two switch cases jump to %s: two edges sw -> s, both critical, so two new
; blocks (LLVM numbers the second name). Each new block goes right after
; %sw, so the one made last comes first. Each takes over one of the phi's two
; entries for %sw. The default edge sw -> d is not critical.
; CHECK-LABEL: define i32 @multi_edge(
; CHECK:       sw:
; CHECK-NEXT:    switch i32 %v, label %d [
; CHECK-NEXT:      i32 0, label %sw.s_crit_edge
; CHECK-NEXT:      i32 1, label %sw.s_crit_edge1
; CHECK-NEXT:    ]
; CHECK:       sw.s_crit_edge1:
; CHECK-NEXT:    br label %s
; CHECK:       sw.s_crit_edge:
; CHECK-NEXT:    br label %s
; CHECK:       s:
; CHECK-NEXT:    %x = phi i32 [ 5, %sw.s_crit_edge ], [ 5, %sw.s_crit_edge1 ], [ 7, %d ]
define i32 @multi_edge(i32 %v) {
sw:
  switch i32 %v, label %d [
    i32 0, label %s
    i32 1, label %s
  ]
d:
  br label %s
s:
  %x = phi i32 [ 5, %sw ], [ 5, %sw ], [ 7, %d ]
  ret i32 %x
}

; No critical edges: a diamond. Nothing changes.
; CHECK-LABEL: define i32 @no_critical_edges(
; CHECK-NOT:   _crit_edge
; CHECK:       ret i32
define i32 @no_critical_edges(i1 %c) {
entry:
  br i1 %c, label %a, label %b
a:
  br label %join
b:
  br label %join
join:
  %x = phi i32 [ 1, %a ], [ 2, %b ]
  ret i32 %x
}
