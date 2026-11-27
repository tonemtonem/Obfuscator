@literal = private constant [4 x i8] c"abc\00"
@other = private constant [4 x i8] c"xyz\00"
@__bcf_seed = global i32 17

define ptr @choose(i1 %first) {
entry:
  br i1 %first, label %a, label %b
a:
  br label %done
b:
  br label %done
done:
  %p = phi ptr [ @literal, %a ], [ @other, %b ]
  ret ptr %p
}

define ptr @literal_address() {
  ret ptr @literal
}

define i32 @answer() {
  ret i32 42
}

declare i32 @__gcc_personality_v0(...)

define i32 @with_unwind() personality ptr @__gcc_personality_v0 {
entry:
  %v = invoke i32 @answer() to label %normal unwind label %cleanup
normal:
  ret i32 %v
cleanup:
  %exc = landingpad { ptr, i32 } cleanup
  resume { ptr, i32 } %exc
}

define i32 @main() {
  %p = call ptr @choose(i1 true)
  %q = call ptr @literal_address()
  %same = icmp eq ptr %p, %q
  %byte = load i8, ptr %p
  %contents = icmp eq i8 %byte, 97
  %v = call i32 @with_unwind()
  %answer_ok = icmp eq i32 %v, 42
  %seed = load i32, ptr @__bcf_seed
  %seed_ok = icmp eq i32 %seed, 17
  %a = and i1 %same, %contents
  %b = and i1 %answer_ok, %seed_ok
  %ok = and i1 %a, %b
  %status = select i1 %ok, i32 0, i32 1
  ret i32 %status
}
