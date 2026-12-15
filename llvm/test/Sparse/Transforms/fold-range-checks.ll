; RUN: opt -load-pass-plugin=%compalgo_plugin \
; RUN:   -passes=fold-range-checks,sparse-cond-const-prop -S %s | FileCheck %s

; SCCP runs after, to show the branches to @abort go away; the empty
; blocks left behind are CFG simplification's job.

declare void @abort()

; FoldRangeChecks.h, section 1: the index check i <u 100 (one unsigned
; compare covers i >= 0 too) is true in the body: folded, and SCCP then
; drops the branch to @abort.
; CHECK-LABEL: @bounds_check(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i64 [ 0, %entry ], [ %i.next, %ok ]
; CHECK-NEXT:    %c = icmp slt i64 %i, 100
; CHECK-NEXT:    br i1 %c, label %body, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    br label %ok
; CHECK-EMPTY:
; CHECK-NEXT:  ok:
; CHECK-NEXT:    %p = getelementptr inbounds i32, ptr %A, i64 %i
; CHECK-NEXT:    store i32 1, ptr %p, align 4
; CHECK-NEXT:    %i.next = add i64 %i, 1
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @bounds_check(ptr %A) {
entry:
  br label %header
header:
  %i = phi i64 [ 0, %entry ], [ %i.next, %ok ]
  %c = icmp slt i64 %i, 100
  br i1 %c, label %body, label %exit
body:
  %in = icmp ult i64 %i, 100
  br i1 %in, label %ok, label %fail
ok:
  %p = getelementptr inbounds i32, ptr %A, i64 %i
  store i32 1, ptr %p
  %i.next = add i64 %i, 1
  br label %header
fail:
  call void @abort()
  unreachable
exit:
  ret void
}

; The loop runs to n, the check is against 100: not decided, kept. The
; check still bounds %i: the loop only continues through it.
; CHECK-LABEL: @not_decided(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i64 [ 0, %entry ], [ %i.next, %ok ]
; CHECK-NEXT:    %c = icmp slt i64 %i, %n
; CHECK-NEXT:    br i1 %c, label %body, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %in = icmp ult i64 %i, 100
; CHECK-NEXT:    br i1 %in, label %ok, label %fail
; CHECK-EMPTY:
; CHECK-NEXT:  ok:
; CHECK-NEXT:    %p = getelementptr inbounds i32, ptr %A, i64 %i
; CHECK-NEXT:    store i32 2, ptr %p, align 4
; CHECK-NEXT:    %i.next = add i64 %i, 1
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  fail:
; CHECK-NEXT:    call void @abort()
; CHECK-NEXT:    unreachable
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @not_decided(ptr %A, i64 %n) {
entry:
  br label %header
header:
  %i = phi i64 [ 0, %entry ], [ %i.next, %ok ]
  %c = icmp slt i64 %i, %n
  br i1 %c, label %body, label %exit
body:
  %in = icmp ult i64 %i, 100
  br i1 %in, label %ok, label %fail
ok:
  %p = getelementptr inbounds i32, ptr %A, i64 %i
  store i32 2, ptr %p
  %i.next = add i64 %i, 1
  br label %header
fail:
  call void @abort()
  unreachable
exit:
  ret void
}

; In the body i < 98, so j = i + 1 is in [1, 98]: j < 100 holds.
; CHECK-LABEL: @offset_check(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  header:
; CHECK-NEXT:    %i = phi i64 [ 0, %entry ], [ %i.next, %ok ]
; CHECK-NEXT:    %c = icmp slt i64 %i, 98
; CHECK-NEXT:    br i1 %c, label %body, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %j = add i64 %i, 1
; CHECK-NEXT:    br label %ok
; CHECK-EMPTY:
; CHECK-NEXT:  ok:
; CHECK-NEXT:    %p = getelementptr inbounds i32, ptr %A, i64 %j
; CHECK-NEXT:    store i32 3, ptr %p, align 4
; CHECK-NEXT:    %i.next = add i64 %i, 2
; CHECK-NEXT:    br label %header
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @offset_check(ptr %A) {
entry:
  br label %header
header:
  %i = phi i64 [ 0, %entry ], [ %i.next, %ok ]
  %c = icmp slt i64 %i, 98
  br i1 %c, label %body, label %exit
body:
  %j = add i64 %i, 1
  %in = icmp slt i64 %j, 100
  br i1 %in, label %ok, label %fail
ok:
  %p = getelementptr inbounds i32, ptr %A, i64 %j
  store i32 3, ptr %p
  %i.next = add i64 %i, 2
  br label %header
fail:
  call void @abort()
  unreachable
exit:
  ret void
}
