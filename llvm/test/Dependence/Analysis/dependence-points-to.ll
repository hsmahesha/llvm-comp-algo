; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<dependence>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s --check-prefix=ALONE
; RUN: opt -load-pass-plugin=%compalgo_plugin \
; RUN:   -passes='require<points-to>,function(print<dependence>)' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s --check-prefix=PTS

; Dependences.h, section 6, with the points-to sets of layer 6
; (PointsTo.h). %a and %b are arguments: on its own the analysis cannot
; tell them apart, and the dependence is confused.

@A = internal global [100 x i32] zeroinitializer
@B = internal global [100 x i32] zeroinitializer

; Only ever called with (@A, @B): pts(%a) = {@A}, pts(%b) = {@B}, disjoint.
; ALONE-LABEL: Dependences for function 'apart':
; ALONE-NEXT:  anti: load %src -> store %dst  (<)  carried by %header  confused
; ALONE-NEXT:  anti: load %src -> store %dst  (0)  loop independent  confused
; ALONE-NEXT:  flow: store %dst -> load %src  (<)  carried by %header  confused
; PTS-LABEL: Dependences for function 'apart':
; PTS-NEXT:  independent: load %src, store %dst  (disjoint points-to sets)
define internal void @apart(ptr %a, ptr %b) {
entry:
  br label %header
header:
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %done = icmp sge i64 %i, 100
  br i1 %done, label %exit, label %body
body:
  %src = getelementptr inbounds [100 x i32], ptr %b, i64 0, i64 %i
  %x = load i32, ptr %src
  %x1 = add i32 %x, 1
  %dst = getelementptr inbounds [100 x i32], ptr %a, i64 0, i64 %i
  store i32 %x1, ptr %dst
  %i.next = add nsw i64 %i, 1
  br label %header
exit:
  ret void
}

; Called with (@A, @B) and (@B, @A): context-insensitive, both sets are
; {@A, @B}: still confused.
; ALONE-LABEL: Dependences for function 'swapped':
; ALONE-NEXT:  anti: load %src -> store %dst  (<)  carried by %header  confused
; ALONE-NEXT:  anti: load %src -> store %dst  (0)  loop independent  confused
; ALONE-NEXT:  flow: store %dst -> load %src  (<)  carried by %header  confused
; PTS-LABEL: Dependences for function 'swapped':
; PTS-NEXT:  anti: load %src -> store %dst  (<)  carried by %header  confused
; PTS-NEXT:  anti: load %src -> store %dst  (0)  loop independent  confused
; PTS-NEXT:  flow: store %dst -> load %src  (<)  carried by %header  confused
define internal void @swapped(ptr %a, ptr %b) {
entry:
  br label %header
header:
  %i = phi i64 [ 0, %entry ], [ %i.next, %body ]
  %done = icmp sge i64 %i, 100
  br i1 %done, label %exit, label %body
body:
  %src = getelementptr inbounds [100 x i32], ptr %b, i64 0, i64 %i
  %x = load i32, ptr %src
  %x1 = add i32 %x, 1
  %dst = getelementptr inbounds [100 x i32], ptr %a, i64 0, i64 %i
  store i32 %x1, ptr %dst
  %i.next = add nsw i64 %i, 1
  br label %header
exit:
  ret void
}

; ALONE-LABEL: Dependences for function 'main':
; ALONE-NEXT:  no memory accesses in loops
; PTS-LABEL: Dependences for function 'main':
; PTS-NEXT:  no memory accesses in loops
define void @main() {
  call void @apart(ptr @A, ptr @B)
  call void @swapped(ptr @A, ptr @B)
  call void @swapped(ptr @B, ptr @A)
  ret void
}
