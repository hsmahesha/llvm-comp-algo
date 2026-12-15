; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<points-to>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s

; PointsTo.h, sections 5 and 6: p = &x; q = &y; r = p or q. Andersen keeps
; p and q apart; Steensgaard unifies them through r.
; CHECK-LABEL: function @textbook:
; CHECK-NEXT:  %x: {%x}  steensgaard {%x, %y}
; CHECK-NEXT:  %y: {%y}  steensgaard {%x, %y}
; CHECK-NEXT:  %p: {%x}  steensgaard {%x, %y}
; CHECK-NEXT:  %q: {%y}  steensgaard {%x, %y}
; CHECK-NEXT:  %r: {%x, %y}
define void @textbook(i1 %c) {
  %x = alloca i32
  %y = alloca i32
  %p = getelementptr i8, ptr %x, i64 0
  %q = getelementptr i8, ptr %y, i64 0
  %r = select i1 %c, ptr %p, ptr %q
  store i32 0, ptr %r
  ret void
}

; Section 3: through memory. *slot gets &x, so the load from slot points
; to x; loads and stores are the complex constraints.
; CHECK-LABEL: function @through_memory:
; CHECK-NEXT:  %x: {%x}
; CHECK-NEXT:  %slot: {%slot}
; CHECK-NEXT:  %p: {%x}
define i32 @through_memory() {
  %x = alloca i32
  %slot = alloca ptr
  store ptr %x, ptr %slot
  %p = load ptr, ptr %slot
  %v = load i32, ptr %p
  ret i32 %v
}

; Section 2: context-insensitive. @id is internal and called with &a and
; &b: its argument, and so both call results, may point to either.
; CHECK-LABEL: function @id:
; CHECK-NEXT:  %v: {%a, %b}
define internal ptr @id(ptr %v) {
  ret ptr %v
}

; CHECK-LABEL: function @two_callers:
; CHECK-NEXT:  %a: {%a}  steensgaard {%a, %b}
; CHECK-NEXT:  %b: {%b}  steensgaard {%a, %b}
; CHECK-NEXT:  %ra: {%a, %b}
; CHECK-NEXT:  %rb: {%a, %b}
define void @two_callers() {
  %a = alloca i32
  %b = alloca i32
  %ra = call ptr @id(ptr %a)
  %rb = call ptr @id(ptr %b)
  ret void
}

; Section 2: allocation sites. Two calls to a noalias function, two objects.
declare noalias ptr @malloc(i64)

; CHECK-LABEL: function @heap:
; CHECK-NEXT:  %m1: {%m1}
; CHECK-NEXT:  %m2: {%m2}
define void @heap() {
  %m1 = call ptr @malloc(i64 4)
  %m2 = call ptr @malloc(i64 4)
  ret void
}

; Section 4: the outside world. @exported's argument comes from outside;
; passing &e to @sink makes e escape, so a pointer read from outside may
; point to it.
declare void @sink(ptr)
declare ptr @source()

; CHECK-LABEL: function @exported:
; CHECK-NEXT:  %arg: {external, @target, %e}
; CHECK-NEXT:  %e: {%e}  steensgaard {external, @target, %e}
; CHECK-NEXT:  %kept: {%kept}
; CHECK-NEXT:  %s: {external, @target, %e}
define void @exported(ptr %arg) {
  %e = alloca i32
  %kept = alloca i32
  call void @sink(ptr %e)
  %s = call ptr @source()
  store i32 0, ptr %kept
  ret void
}

; Globals: @holder's initializer stores &target into it. Both are
; internal, but @read_holder is exported and returns the pointer: @target
; escapes, and Steensgaard, having unified @holder's contents with it,
; loses track of @holder too.
@target = internal global i32 0
@holder = internal global ptr @target

; CHECK-LABEL: function @read_holder:
; CHECK-NEXT:  %t: {@target}  steensgaard {external, @target, %e}
define ptr @read_holder() {
  %t = load ptr, ptr @holder
  ret ptr %t
}

; CHECK-LABEL: memory:
; CHECK-NEXT:  *external: {external, @target, %e}
; CHECK-NEXT:  *@target: {external, @target, %e}
; CHECK-NEXT:  *@holder: {@target}  steensgaard {external, @target, %e}
; CHECK-NEXT:  *%slot: {%x}
; CHECK-NEXT:  *%e: {external, @target, %e}
