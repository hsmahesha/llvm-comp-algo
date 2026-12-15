; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=interchange-loops \
; RUN:   -S %s | FileCheck %s

; Each function's whole body is checked with CHECK-NEXT. In builds with
; assertions enabled, the pass verifies the IR it produces; run with
; -debug-only=interchange-loops to see why each nest is or is not
; interchanged.

; LoopInterchange.h, section 1: A[i][j] += 1 with j outside. Both
; accesses walk a column: interchanged. The outer loop now counts what i
; counted (0 to 32), the inner what j counted (0 to 64). The IVs trade
; names with their roles, so the body reads the same, now row by row.
; CHECK-LABEL: define void @column_walk(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %outer
; CHECK-EMPTY:
; CHECK-NEXT:  outer:
; CHECK-NEXT:    %i = phi i64 [ 0, %entry ], [ %i.next, %outer.latch ]
; CHECK-NEXT:    %i.done = icmp eq i64 %i, 32
; CHECK-NEXT:    br i1 %i.done, label %exit, label %inner.ph
; CHECK-EMPTY:
; CHECK-NEXT:  inner.ph:
; CHECK-NEXT:    br label %inner
; CHECK-EMPTY:
; CHECK-NEXT:  inner:
; CHECK-NEXT:    %j = phi i64 [ 0, %inner.ph ], [ %j.next, %body ]
; CHECK-NEXT:    %j.done = icmp eq i64 %j, 64
; CHECK-NEXT:    br i1 %j.done, label %outer.latch, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %p = getelementptr inbounds [32 x [64 x i32]], ptr %A, i64 0, i64 %i, i64 %j
; CHECK-NEXT:    %x = load i32, ptr %p, align 4
; CHECK-NEXT:    %y = add i32 %x, 1
; CHECK-NEXT:    store i32 %y, ptr %p, align 4
; CHECK-NEXT:    %j.next = add i64 %j, 1
; CHECK-NEXT:    br label %inner
; CHECK-EMPTY:
; CHECK-NEXT:  outer.latch:
; CHECK-NEXT:    %i.next = add i64 %i, 1
; CHECK-NEXT:    br label %outer
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @column_walk(ptr %A) {
entry:
  br label %outer
outer:
  %j = phi i64 [ 0, %entry ], [ %j.next, %outer.latch ]
  %j.done = icmp eq i64 %j, 64
  br i1 %j.done, label %exit, label %inner.ph
inner.ph:
  br label %inner
inner:
  %i = phi i64 [ 0, %inner.ph ], [ %i.next, %body ]
  %i.done = icmp eq i64 %i, 32
  br i1 %i.done, label %outer.latch, label %body
body:
  %p = getelementptr inbounds [32 x [64 x i32]], ptr %A, i64 0, i64 %i, i64 %j
  %x = load i32, ptr %p
  %y = add i32 %x, 1
  store i32 %y, ptr %p
  %i.next = add nuw nsw i64 %i, 1
  br label %inner
outer.latch:
  %j.next = add nuw nsw i64 %j, 1
  br label %outer
exit:
  ret void
}

; Section 3: already row by row (the GEP's last subscript is the inner
; IV): interchange would lose stride 1, so nothing changes.
; CHECK-LABEL: define void @row_walk(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %outer
; CHECK-EMPTY:
; CHECK-NEXT:  outer:
; CHECK-NEXT:    %j = phi i64 [ 0, %entry ], [ %j.next, %outer.latch ]
; CHECK-NEXT:    %j.done = icmp eq i64 %j, 64
; CHECK-NEXT:    br i1 %j.done, label %exit, label %inner.ph
; CHECK-EMPTY:
; CHECK-NEXT:  inner.ph:
; CHECK-NEXT:    br label %inner
; CHECK-EMPTY:
; CHECK-NEXT:  inner:
; CHECK-NEXT:    %i = phi i64 [ 0, %inner.ph ], [ %i.next, %body ]
; CHECK-NEXT:    %i.done = icmp eq i64 %i, 32
; CHECK-NEXT:    br i1 %i.done, label %outer.latch, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %p = getelementptr inbounds [64 x [32 x i32]], ptr %A, i64 0, i64 %j, i64 %i
; CHECK-NEXT:    %x = load i32, ptr %p, align 4
; CHECK-NEXT:    %y = add i32 %x, 1
; CHECK-NEXT:    store i32 %y, ptr %p, align 4
; CHECK-NEXT:    %i.next = add nuw nsw i64 %i, 1
; CHECK-NEXT:    br label %inner
; CHECK-EMPTY:
; CHECK-NEXT:  outer.latch:
; CHECK-NEXT:    %j.next = add nuw nsw i64 %j, 1
; CHECK-NEXT:    br label %outer
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @row_walk(ptr %A) {
entry:
  br label %outer
outer:
  %j = phi i64 [ 0, %entry ], [ %j.next, %outer.latch ]
  %j.done = icmp eq i64 %j, 64
  br i1 %j.done, label %exit, label %inner.ph
inner.ph:
  br label %inner
inner:
  %i = phi i64 [ 0, %inner.ph ], [ %i.next, %body ]
  %i.done = icmp eq i64 %i, 32
  br i1 %i.done, label %outer.latch, label %body
body:
  %p = getelementptr inbounds [64 x [32 x i32]], ptr %A, i64 0, i64 %j, i64 %i
  %x = load i32, ptr %p
  %y = add i32 %x, 1
  store i32 %y, ptr %p
  %i.next = add nuw nsw i64 %i, 1
  br label %inner
outer.latch:
  %j.next = add nuw nsw i64 %j, 1
  br label %outer
exit:
  ret void
}

; Section 2: A[i][j] = A[i - 1][j + 1], j outside. Interchange would be
; profitable, but the anti dependence has distance (1, -1): swapped it
; would start with '>'. Nothing changes.
; CHECK-LABEL: define void @illegal(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %outer
; CHECK-EMPTY:
; CHECK-NEXT:  outer:
; CHECK-NEXT:    %j = phi i64 [ 0, %entry ], [ %j.next, %outer.latch ]
; CHECK-NEXT:    %j.done = icmp eq i64 %j, 64
; CHECK-NEXT:    br i1 %j.done, label %exit, label %inner.ph
; CHECK-EMPTY:
; CHECK-NEXT:  inner.ph:
; CHECK-NEXT:    br label %inner
; CHECK-EMPTY:
; CHECK-NEXT:  inner:
; CHECK-NEXT:    %i = phi i64 [ 0, %inner.ph ], [ %i.next, %body ]
; CHECK-NEXT:    %i.done = icmp eq i64 %i, 32
; CHECK-NEXT:    br i1 %i.done, label %outer.latch, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %im1 = add nsw i64 %i, -1
; CHECK-NEXT:    %jp1 = add nuw nsw i64 %j, 1
; CHECK-NEXT:    %src = getelementptr inbounds [32 x [64 x i32]], ptr %A, i64 0, i64 %im1, i64 %jp1
; CHECK-NEXT:    %x = load i32, ptr %src, align 4
; CHECK-NEXT:    %dst = getelementptr inbounds [32 x [64 x i32]], ptr %A, i64 0, i64 %i, i64 %j
; CHECK-NEXT:    store i32 %x, ptr %dst, align 4
; CHECK-NEXT:    %i.next = add nuw nsw i64 %i, 1
; CHECK-NEXT:    br label %inner
; CHECK-EMPTY:
; CHECK-NEXT:  outer.latch:
; CHECK-NEXT:    %j.next = add nuw nsw i64 %j, 1
; CHECK-NEXT:    br label %outer
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @illegal(ptr %A) {
entry:
  br label %outer
outer:
  %j = phi i64 [ 0, %entry ], [ %j.next, %outer.latch ]
  %j.done = icmp eq i64 %j, 64
  br i1 %j.done, label %exit, label %inner.ph
inner.ph:
  br label %inner
inner:
  %i = phi i64 [ 0, %inner.ph ], [ %i.next, %body ]
  %i.done = icmp eq i64 %i, 32
  br i1 %i.done, label %outer.latch, label %body
body:
  %im1 = add nsw i64 %i, -1
  %jp1 = add nuw nsw i64 %j, 1
  %src = getelementptr inbounds [32 x [64 x i32]], ptr %A, i64 0, i64 %im1, i64 %jp1
  %x = load i32, ptr %src
  %dst = getelementptr inbounds [32 x [64 x i32]], ptr %A, i64 0, i64 %i, i64 %j
  store i32 %x, ptr %dst
  %i.next = add nuw nsw i64 %i, 1
  br label %inner
outer.latch:
  %j.next = add nuw nsw i64 %j, 1
  br label %outer
exit:
  ret void
}

; Section 6: a store between the loops makes the nest imperfect.
; CHECK-LABEL: define void @imperfect(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %outer
; CHECK-EMPTY:
; CHECK-NEXT:  outer:
; CHECK-NEXT:    %j = phi i64 [ 0, %entry ], [ %j.next, %outer.latch ]
; CHECK-NEXT:    %j.done = icmp eq i64 %j, 64
; CHECK-NEXT:    br i1 %j.done, label %exit, label %inner.ph
; CHECK-EMPTY:
; CHECK-NEXT:  inner.ph:
; CHECK-NEXT:    br label %inner
; CHECK-EMPTY:
; CHECK-NEXT:  inner:
; CHECK-NEXT:    %i = phi i64 [ 0, %inner.ph ], [ %i.next, %body ]
; CHECK-NEXT:    %i.done = icmp eq i64 %i, 32
; CHECK-NEXT:    br i1 %i.done, label %outer.latch, label %body
; CHECK-EMPTY:
; CHECK-NEXT:  body:
; CHECK-NEXT:    %p = getelementptr inbounds [32 x [64 x i32]], ptr %A, i64 0, i64 %i, i64 %j
; CHECK-NEXT:    %x = load i32, ptr %p, align 4
; CHECK-NEXT:    %y = add i32 %x, 1
; CHECK-NEXT:    store i32 %y, ptr %p, align 4
; CHECK-NEXT:    %i.next = add nuw nsw i64 %i, 1
; CHECK-NEXT:    br label %inner
; CHECK-EMPTY:
; CHECK-NEXT:  outer.latch:
; CHECK-NEXT:    store i32 0, ptr %A, align 4
; CHECK-NEXT:    %j.next = add nuw nsw i64 %j, 1
; CHECK-NEXT:    br label %outer
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @imperfect(ptr %A) {
entry:
  br label %outer
outer:
  %j = phi i64 [ 0, %entry ], [ %j.next, %outer.latch ]
  %j.done = icmp eq i64 %j, 64
  br i1 %j.done, label %exit, label %inner.ph
inner.ph:
  br label %inner
inner:
  %i = phi i64 [ 0, %inner.ph ], [ %i.next, %body ]
  %i.done = icmp eq i64 %i, 32
  br i1 %i.done, label %outer.latch, label %body
body:
  %p = getelementptr inbounds [32 x [64 x i32]], ptr %A, i64 0, i64 %i, i64 %j
  %x = load i32, ptr %p
  %y = add i32 %x, 1
  store i32 %y, ptr %p
  %i.next = add nuw nsw i64 %i, 1
  br label %inner
outer.latch:
  store i32 0, ptr %A
  %j.next = add nuw nsw i64 %j, 1
  br label %outer
exit:
  ret void
}

; Section 4 with do-while loops: each loop tests its incremented IV in
; its latch and leaves when the test is false. The tests move with the
; ranges: the outer loop now stops when %i.next reaches 32.
; CHECK-LABEL: define void @do_while(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %outer
; CHECK-EMPTY:
; CHECK-NEXT:  outer:
; CHECK-NEXT:    %i = phi i64 [ 0, %entry ], [ %i.next, %outer.latch ]
; CHECK-NEXT:    br label %inner
; CHECK-EMPTY:
; CHECK-NEXT:  inner:
; CHECK-NEXT:    %j = phi i64 [ 0, %outer ], [ %j.next, %inner ]
; CHECK-NEXT:    %p = getelementptr inbounds [32 x [64 x i32]], ptr %A, i64 0, i64 %i, i64 %j
; CHECK-NEXT:    %x = load i32, ptr %p, align 4
; CHECK-NEXT:    %y = add i32 %x, 1
; CHECK-NEXT:    store i32 %y, ptr %p, align 4
; CHECK-NEXT:    %j.next = add i64 %j, 1
; CHECK-NEXT:    %j.more = icmp ult i64 %j.next, 64
; CHECK-NEXT:    br i1 %j.more, label %inner, label %outer.latch
; CHECK-EMPTY:
; CHECK-NEXT:  outer.latch:
; CHECK-NEXT:    %i.next = add i64 %i, 1
; CHECK-NEXT:    %i.more = icmp ult i64 %i.next, 32
; CHECK-NEXT:    br i1 %i.more, label %outer, label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @do_while(ptr %A) {
entry:
  br label %outer
outer:
  %j = phi i64 [ 0, %entry ], [ %j.next, %outer.latch ]
  br label %inner
inner:
  %i = phi i64 [ 0, %outer ], [ %i.next, %inner ]
  %p = getelementptr inbounds [32 x [64 x i32]], ptr %A, i64 0, i64 %i, i64 %j
  %x = load i32, ptr %p
  %y = add i32 %x, 1
  store i32 %y, ptr %p
  %i.next = add nuw nsw i64 %i, 1
  %i.more = icmp ult i64 %i.next, 32
  br i1 %i.more, label %inner, label %outer.latch
outer.latch:
  %j.next = add nuw nsw i64 %j, 1
  %j.more = icmp ult i64 %j.next, 64
  br i1 %j.more, label %outer, label %exit
exit:
  ret void
}
