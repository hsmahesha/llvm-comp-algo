; RUN: opt -load-pass-plugin=%compalgo_plugin \
; RUN:   -passes=unroll-loops,vectorize-slp -S %s | FileCheck %s

; Layers 7 and 8 together: full unrolling (Unrolling.h, section 3) turns a
; loop of 4 iterations into 4 isomorphic statements, and SLP
; (SLPVectorizer.h) turns them into one vector statement.

; CHECK-LABEL: @four_iterations(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br label %l.ph
; CHECK-EMPTY:
; CHECK-NEXT:  l.ph:
; CHECK-NEXT:    %b.i = getelementptr inbounds i32, ptr %B, i64 0
; CHECK-NEXT:    %c.i = getelementptr inbounds i32, ptr %C, i64 0
; CHECK-NEXT:    %a.i = getelementptr inbounds i32, ptr %A, i64 0
; CHECK-NEXT:    %x.vec = load <4 x i32>, ptr %b.i, align 4
; CHECK-NEXT:    %y.vec = load <4 x i32>, ptr %c.i, align 4
; CHECK-NEXT:    %s.vec = add <4 x i32> %x.vec, %y.vec
; CHECK-NEXT:    store <4 x i32> %s.vec, ptr %a.i, align 4
; CHECK-NEXT:    br label %exit
; CHECK-EMPTY:
; CHECK-NEXT:  exit:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @four_iterations(ptr noalias %A, ptr noalias %B, ptr noalias %C) {
entry:
  br label %l.ph
l.ph:
  br label %l.header
l.header:
  %l.i = phi i64 [ 0, %l.ph ], [ %l.i.next, %l.body ]
  %l.done = icmp eq i64 %l.i, 4
  br i1 %l.done, label %exit, label %l.body
l.body:
  %b.i = getelementptr inbounds i32, ptr %B, i64 %l.i
  %x = load i32, ptr %b.i
  %c.i = getelementptr inbounds i32, ptr %C, i64 %l.i
  %y = load i32, ptr %c.i
  %s = add i32 %x, %y
  %a.i = getelementptr inbounds i32, ptr %A, i64 %l.i
  store i32 %s, ptr %a.i
  %l.i.next = add nuw nsw i64 %l.i, 1
  br label %l.header
exit:
  ret void
}
