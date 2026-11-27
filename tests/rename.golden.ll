@_f.0 = global i32 7
@"\01_f.2" = global i32 19
@callback = global ptr @calculate
@api_alias = alias i32 (), ptr @calculate
@llvm.used = appending global [1 x ptr] [ptr @retained], section "llvm.metadata"

define internal void @retained() {
  ret void
}

define private i32 @read_value() {
  %v = load i32, ptr @_f.0
  ret i32 %v
}

define internal i32 @calculate() {
  %v = call i32 @read_value()
  ret i32 %v
}

define i32 @main() {
  %fn = load ptr, ptr @callback
  %a = call i32 %fn()
  %b = call i32 @api_alias()
  %sum = add i32 %a, %b
  %status = sub i32 %sum, 14
  ret i32 %status
}
