; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=simple-dce \
; RUN:   -S %s | FileCheck %s

; LLVM's own `dce` pass is the same algorithm, so the same CHECK lines are
; run against it too.
; RUN: opt -passes=dce -S %s | FileCheck %s

; The worked example from SimpleDCE.h: deleting %y makes %x dead (it is
; used twice by %y, but must be deleted once). The call has a side effect
; and stays.
; CHECK-LABEL: define i32 @worked_example(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %z = sub i32 %a, %b
; CHECK-NEXT:    call void @log()
; CHECK-NEXT:    ret i32 %z
; CHECK-NEXT:  }
declare void @log()

define i32 @worked_example(i32 %a, i32 %b) {
entry:
  %x = add i32 %a, %b
  %y = mul i32 %x, %x
  %z = sub i32 %a, %b
  call void @log()
  ret i32 %z
}

; Side effects (section 1). Stays: the store, the volatile load, the call
; that may write memory. Goes: the plain load, and the call to a function
; known to be harmless (no memory access, no unwinding, always returns).
; CHECK-LABEL: define void @side_effects(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    store i32 1, ptr %p
; CHECK-NEXT:    %v = load volatile i32, ptr %p
; CHECK-NEXT:    %u = call i32 @unknown()
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
declare i32 @unknown()
declare i32 @pure(i32) memory(none) nounwind willreturn

define void @side_effects(ptr %p) {
entry:
  store i32 1, ptr %p
  %l = load i32, ptr %p
  %v = load volatile i32, ptr %p
  %u = call i32 @unknown()
  %k = call i32 @pure(i32 %l)
  ret void
}

; Deadness crosses blocks: the unused phi goes, then the values flowing into
; it, in then and else. The branch and the empty arms stay (section 5b):
; removing them needs control dependence.
; CHECK-LABEL: define void @dead_phi(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %then, label %else
; CHECK:       then:
; CHECK-NEXT:    br label %join
; CHECK:       else:
; CHECK-NEXT:    br label %join
; CHECK:       join:
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @dead_phi(i1 %c, i32 %a) {
entry:
  br i1 %c, label %then, label %else
then:
  %t = add i32 %a, 1
  br label %join
else:
  %e = mul i32 %a, 2
  br label %join
join:
  %x = phi i32 [ %t, %then ], [ %e, %else ]
  ret void
}

; The limitation of section 5a: %i and %i.next are useless, but each uses
; the other, so neither use list is ever empty. Both stay.
; CHECK-LABEL: define void @dead_cycle(
; CHECK:       loop:
; CHECK-NEXT:    %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
; CHECK-NEXT:    %i.next = add i32 %i, 1
; CHECK-NEXT:    %c = call i1 @more()
; CHECK-NEXT:    br i1 %c, label %loop, label %exit
declare i1 @more()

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

; The limitation of section 5c: the stored value is never read, but the
; store writes memory and stays, and so does the alloca it uses.
; CHECK-LABEL: define void @dead_store(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %p = alloca i32
; CHECK-NEXT:    store i32 1, ptr %p
; CHECK-NEXT:    ret void
; CHECK-NEXT:  }
define void @dead_store() {
entry:
  %p = alloca i32
  store i32 1, ptr %p
  ret void
}

; A chain used only along a back edge: %b is used by the phi in the header,
; which comes earlier in the function. The phi is dead, then %b, then %a.
; CHECK-LABEL: define void @back_edge_chain(
; CHECK:       header:
; CHECK-NEXT:    %c = call i1 @more()
; CHECK-NEXT:    br i1 %c, label %body, label %exit
; CHECK:       body:
; CHECK-NEXT:    br label %header
define void @back_edge_chain(i32 %n) {
entry:
  br label %header
header:
  %x = phi i32 [ 0, %entry ], [ %b, %body ]
  %c = call i1 @more()
  br i1 %c, label %body, label %exit
body:
  %a = add i32 %n, 1
  %b = mul i32 %a, 3
  br label %header
exit:
  ret void
}

; Nothing is dead: the function is unchanged.
; CHECK-LABEL: define i32 @nothing_dead(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %s = add i32 %a, 1
; CHECK-NEXT:    ret i32 %s
; CHECK-NEXT:  }
define i32 @nothing_dead(i32 %a) {
entry:
  %s = add i32 %a, 1
  ret i32 %s
}
