; CHECK-LABEL: define i32 @twice(
; CHECK: [[STABLE:%[^ ]+]] = freeze i32 %x
; CHECK: [[SUM:%[^ ]+]] = add i32 [[STABLE]], [[STABLE]]
; CHECK: ret i32 [[SUM]]
define i32 @twice(i32 %x) {
  %result = mul i32 %x, 2
  ret i32 %result
}
