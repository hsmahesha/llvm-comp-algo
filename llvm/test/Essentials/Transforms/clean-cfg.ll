; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=clean-cfg -S %s \
; RUN:   | FileCheck %s

; CleanCFG.h, rule 0: a constant branch; %b loses its predecessor, so the
; phi in %join loses that entry, then the blocks combine (rule 3).
; CHECK-LABEL: @constant_branch(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %x = add i32 %n, 1
; CHECK-NEXT:    ret i32 %x
; CHECK-NEXT:  }
define i32 @constant_branch(i32 %n) {
entry:
  br i1 true, label %a, label %b
a:
  %x = add i32 %n, 1
  br label %join
b:
  br label %join
join:
  %p = phi i32 [ %x, %a ], [ 0, %b ]
  ret i32 %p
}

; Rule 1: both edges to one block.
; CHECK-LABEL: @redundant_branch(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %r = add i32 1, %n
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @redundant_branch(i32 %n, i1 %c) {
entry:
  br i1 %c, label %next, label %next
next:
  %p = phi i32 [ 1, %entry ], [ 1, %entry ]
  %r = add i32 %p, %n
  ret i32 %r
}

; Rule 2: the empty blocks disappear; %exit's phi gets %e2's value for
; each of %e2's old predecessors. %entry then branches to %exit twice,
; with the same value: rule 1 folds that too.
; CHECK-LABEL: @empty_chain(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    ret i32 %n
; CHECK-NEXT:  }
define i32 @empty_chain(i32 %n, i1 %c) {
entry:
  br i1 %c, label %e1, label %other
e1:
  br label %e2
other:
  br label %e2
e2:
  br label %exit
exit:
  %r = phi i32 [ %n, %e2 ]
  ret i32 %r
}

; Section 3: %skip is empty, but %entry jumps to %exit both directly and
; through it, with different phi values: removing it would give the phi
; two entries for %entry. It stays.
; CHECK-LABEL: @phi_conflict(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %skip, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  skip:
; CHECK-NEXT:    br label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    %r = phi i32 [ 1, %entry ], [ %n, %skip ]
; CHECK-NEXT:    ret i32 %r
; CHECK-NEXT:  }
define i32 @phi_conflict(i32 %n, i1 %c) {
entry:
  br i1 %c, label %skip, label %exit
skip:
  br label %exit
exit:
  %r = phi i32 [ 1, %entry ], [ %n, %skip ]
  ret i32 %r
}

; Rule 4: %top jumps to %decide, which only branches: %top branches
; itself, and %yes's phi gets %decide's value for %top. (%decide stays,
; for %entry.)
; CHECK-LABEL: @hoist_branch(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %big = icmp sgt i32 %n, 3
; CHECK-NEXT:    br i1 %c, label %top, label %decide
; CHECK-EMPTY:
; CHECK-NEXT:  top:
; CHECK-NEXT:    %t = add i32 %n, 7
; CHECK-NEXT:    br i1 %big, label %yes, label %no
; CHECK-EMPTY:
; CHECK-NEXT:  decide:
; CHECK-NEXT:    br i1 %big, label %yes, label %no
; CHECK-EMPTY:
; CHECK-NEXT:  yes:
; CHECK-NEXT:    %y = phi i32 [ 1, %decide ], [ 1, %top ]
; CHECK-NEXT:    ret i32 %y
; CHECK-EMPTY:
; CHECK-NEXT:  no:
; CHECK-NEXT:    ret i32 0
; CHECK-NEXT:  }
define i32 @hoist_branch(i32 %n, i1 %c) {
entry:
  %big = icmp sgt i32 %n, 3
  br i1 %c, label %top, label %decide
top:
  %t = add i32 %n, 7
  br label %decide
decide:
  br i1 %big, label %yes, label %no
yes:
  %y = phi i32 [ 1, %decide ]
  ret i32 %y
no:
  ret i32 0
}

; Blocks no path reaches are removed.
; CHECK-LABEL: @unreachable(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    ret i32 %n
; CHECK-NEXT:  }
define i32 @unreachable(i32 %n) {
entry:
  ret i32 %n
dead:
  %d = add i32 %n, 1
  br label %dead2
dead2:
  ret i32 %d
}
