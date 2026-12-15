; RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<liveness>' \
; RUN:   -disable-output %s 2>&1 | FileCheck %s --check-prefix=LIVENESS
; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=aggressive-dce -S %s \
; RUN:   | FileCheck %s --check-prefix=ADCE

; ADCE.h, section 2: why ADCE does not use layer 2's liveness. The same dead
; cycle, through both passes.

; Liveness says %i.next is live-out of %loop: the phi reads it. %i and
; %i.next keep each other alive.
; LIVENESS-LABEL: Liveness for function 'dead_cycle':
; LIVENESS:         %loop
; LIVENESS-NEXT:      live-in:  none
; LIVENESS-NEXT:      live-out: %i.next

; ADCE asks whether anything USEFUL reads them. Nothing does: both go.
; ADCE-LABEL: define void @dead_cycle(
; ADCE-NOT:     %i
; ADCE:         %c = call i1 @more()
; ADCE-NOT:     %i
; ADCE:       }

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
