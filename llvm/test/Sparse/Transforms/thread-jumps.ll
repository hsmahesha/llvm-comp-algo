; RUN: opt -load-pass-plugin=%compalgo_plugin -passes=thread-jumps,clean-cfg \
; RUN:   -S %s | FileCheck %s

; clean-cfg (layer 1) runs after, to remove what threading leaves behind.

; JumpThreading.h, section 1: `n > 0 && n < 5`. Along %entry -> %join,
; %c is false: %entry jumps to %else directly.
; CHECK-LABEL: @short_circuit(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %a = icmp sgt i32 %n, 0
; CHECK-NEXT:    br i1 %a, label %check_b, label %else
; CHECK-EMPTY:
; CHECK-NEXT:  check_b:
; CHECK-NEXT:    %b = icmp slt i32 %n, 5
; CHECK-NEXT:    br i1 %b, label %then, label %else
; CHECK-EMPTY:
; CHECK-NEXT:  then:
; CHECK-NEXT:    ret i32 1
; CHECK-EMPTY:
; CHECK-NEXT:  else:
; CHECK-NEXT:    ret i32 0
; CHECK-NEXT:  }
define i32 @short_circuit(i32 %n) {
entry:
  %a = icmp sgt i32 %n, 0
  br i1 %a, label %check_b, label %join
check_b:
  %b = icmp slt i32 %n, 5
  br label %join
join:
  %c = phi i1 [ false, %entry ], [ %b, %check_b ]
  br i1 %c, label %then, label %else
then:
  ret i32 1
else:
  ret i32 0
}

; Section 2, with ranges: after n < 5, n < 10 holds. %small jumps to %yes;
; along %big -> %join, n >= 5 does not decide n < 10. %join's phi is used
; only by the phis of its successors (as after LCSSA), which take %small's
; value directly.
; CHECK-LABEL: @repeated_test(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %lt5 = icmp slt i32 %n, 5
; CHECK-NEXT:    br i1 %lt5, label %small, label %join
; CHECK-EMPTY:
; CHECK-NEXT:  small:
; CHECK-NEXT:    %s = mul i32 %n, 2
; CHECK-NEXT:    br label %yes
; CHECK-EMPTY:
; CHECK-NEXT:  join:
; CHECK-NEXT:    %v = phi i32 [ %n, %entry ]
; CHECK-NEXT:    %lt10 = icmp slt i32 %n, 10
; CHECK-NEXT:    br i1 %lt10, label %yes, label %no
; CHECK-EMPTY:
; CHECK-NEXT:  yes:
; CHECK-NEXT:    %vy = phi i32 [ %v, %join ], [ %s, %small ]
; CHECK-NEXT:    %r = add i32 %vy, 100
; CHECK-NEXT:    ret i32 %r
; CHECK-EMPTY:
; CHECK-NEXT:  no:
; CHECK-NEXT:    %vn = phi i32 [ %v, %join ]
; CHECK-NEXT:    ret i32 %vn
; CHECK-NEXT:  }
define i32 @repeated_test(i32 %n) {
entry:
  %lt5 = icmp slt i32 %n, 5
  br i1 %lt5, label %small, label %big
small:
  %s = mul i32 %n, 2
  br label %join
big:
  br label %join
join:
  %v = phi i32 [ %s, %small ], [ %n, %big ]
  %lt10 = icmp slt i32 %n, 10
  br i1 %lt10, label %yes, label %no
yes:
  %vy = phi i32 [ %v, %join ]
  %r = add i32 %vy, 100
  ret i32 %r
no:
  %vn = phi i32 [ %v, %join ]
  ret i32 %vn
}

; The same condition twice: below `br %c`, %c is known along both edges
; into %join, and both are threaded.
; CHECK-LABEL: @same_condition(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    br i1 %c, label %a, label %f
; CHECK-EMPTY:
; CHECK-NEXT:  a:
; CHECK-NEXT:    %x = add i32 %n, 1
; CHECK-NEXT:    ret i32 %x
; CHECK-EMPTY:
; CHECK-NEXT:  f:
; CHECK-NEXT:    %pf = phi i32 [ %n, %entry ]
; CHECK-NEXT:    %q = sub i32 0, %pf
; CHECK-NEXT:    ret i32 %q
; CHECK-NEXT:  }
define i32 @same_condition(i32 %n, i1 %c) {
entry:
  br i1 %c, label %a, label %b
a:
  %x = add i32 %n, 1
  br label %join
b:
  br label %join
join:
  %p = phi i32 [ %x, %a ], [ %n, %b ]
  br i1 %c, label %t, label %f
t:
  %pt = phi i32 [ %p, %join ]
  ret i32 %pt
f:
  %pf = phi i32 [ %p, %join ]
  %q = sub i32 0, %pf
  ret i32 %q
}

; Section 3: %join computes something used later: not threaded.
; CHECK-LABEL: @real_code(
; CHECK-NEXT:  entry:
; CHECK-NEXT:    %neg = icmp slt i32 %n, 0
; CHECK-NEXT:    %w = mul i32 %n, 3
; CHECK-NEXT:    %lt = icmp slt i32 %n, 0
; CHECK-NEXT:    br i1 %lt, label %t, label %f
; CHECK-EMPTY:
; CHECK-NEXT:  t:
; CHECK-NEXT:    ret i32 %w
; CHECK-EMPTY:
; CHECK-NEXT:  f:
; CHECK-NEXT:    ret i32 0
; CHECK-NEXT:  }
define i32 @real_code(i32 %n) {
entry:
  %neg = icmp slt i32 %n, 0
  br i1 %neg, label %join, label %pos
pos:
  br label %join
join:
  %w = mul i32 %n, 3
  %lt = icmp slt i32 %n, 0
  br i1 %lt, label %t, label %f
t:
  ret i32 %w
f:
  ret i32 0
}
