target datalayout = "E-m:e-i64:64-n32:64"
target triple = "powerpc64-unknown-linux-gnu"

@bytes = private constant [4 x i8] c"ABCD"

define i32 @first_word() {
  %word = load i32, ptr @bytes, align 1
  ret i32 %word
}
