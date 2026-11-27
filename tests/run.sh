#!/usr/bin/env bash
# Регрессионные тесты / тесты корректности для плагина проходов Obfuscator.
#
# Стратегия: дифференциальное тестирование. Компилируем программу обычным
# образом и через проходы, запускаем обе и сравниваем вывод — одинаковый вывод
# означает, что преобразования сохранили семантику. Затем убеждаемся, что
# обфускация действительно произошла (строки зашифрованы, IR проходит проверку).
#
# Использование:
#   tests/run.sh [путь-к-MyPass.so] [суффикс-инструментов-llvm]
# Примеры:
#   tests/run.sh                      # использует build/MyPass.so, `clang`/`opt`
#   tests/run.sh build/MyPass.so -21  # использует clang-21 / opt-21 (под вашу сборку!)
set -euo pipefail

SO="${1:-build/MyPass.so}"
SUF="${2:-}"
CLANG="clang${SUF}"
OPT="opt${SUF}"
DIR="$(cd "$(dirname "$0")" && pwd)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

if [ ! -f "$SO" ]; then echo "plugin not found: $SO" >&2; exit 2; fi

# Separate each producer from its comparison so failures propagate under set -e.
compare_output() {
  "$1" > "$tmp/actual"
  diff -u "$2" "$tmp/actual"
  echo "  PASS: $3"
}

"$CLANG" -O0 -emit-llvm -S "$DIR/diff_test.c" -o "$tmp/dt.ll"
"$CLANG" "$tmp/dt.ll" -o "$tmp/base"
"$tmp/base" > "$tmp/expected"
for spec in "string-encrypt" "instr-subst" "bogus-cf" \
            "string-encrypt,function(instr-subst,bogus-cf)"; do
  "$OPT" -load-pass-plugin="$SO" -passes="$spec,verify" "$tmp/dt.ll" -S -o "$tmp/o.ll"
  "$CLANG" "$tmp/o.ll" -o "$tmp/o"
  compare_output "$tmp/o" "$tmp/expected" "$spec"
done

"$OPT" -load-pass-plugin="$SO" -passes='bogus-cf,verify' -obfuscation-probability=100 \
       "$tmp/dt.ll" -S -o "$tmp/o.ll"
"$CLANG" "$tmp/o.ll" -o "$tmp/o"
compare_output "$tmp/o" "$tmp/expected" "bogus-cf@100"

for O in O0 O2; do
  "$CLANG" -"$O" -fpass-plugin="$SO" "$DIR/diff_test.c" -o "$tmp/fp"
  compare_output "$tmp/fp" "$tmp/expected" "clang -$O -fpass-plugin"
done

"$CLANG" -O2 "$DIR/test.c" -o "$tmp/base"
"$tmp/base" > "$tmp/expected"
"$CLANG" -O2 -fpass-plugin="$SO" "$DIR/test.c" -o "$tmp/se"
compare_output "$tmp/se" "$tmp/expected" "string contents"
strings "$tmp/se" > "$tmp/strings"
if grep -E 'hello, obfuscated|SECRET_TOKEN' "$tmp/strings"; then
  echo "FAIL: plaintext still present in binary" >&2
  exit 1
else
  status=$?
  [ "$status" -eq 1 ] || exit "$status"
fi
echo "  PASS: strings encrypted"

for run in 1 2; do
  "$OPT" -load-pass-plugin="$SO" -passes=instr-subst "$tmp/dt.ll" -S -o "$tmp/d$run.ll"
done
diff -u "$tmp/d1.ll" "$tmp/d2.ll"
echo "  PASS: deterministic output"

"$OPT" -load-pass-plugin="$SO" -passes='string-encrypt,function(bogus-cf),verify' \
       -obfuscation-probability=100 "$DIR/pass_edges.golden.ll" -S -o "$tmp/edges.ll"
"$CLANG" "$tmp/edges.ll" -o "$tmp/edges"
"$tmp/edges"
echo "  PASS: literal lifetime, PHI, invoke and application seed"

"$OPT" -load-pass-plugin="$SO" -passes='string-encrypt,verify' \
       "$DIR/big_endian.golden.ll" -S -o "$tmp/big.ll"
grep -Fq 'xtea.dec.loop' "$tmp/big.ll"
"$OPT" -passes='default<O3>' "$tmp/big.ll" -S -o "$tmp/folded.ll"
grep -Eq 'ret i32 1094861636' "$tmp/folded.ll"
echo "  PASS: big-endian string contents"

# Both add and sub must take the MBA branch on every roll at 100%.
awk 'BEGIN {
  print "define i32 @probability(i32 noundef %a, i32 noundef %b) {"
  for (i = 1; i <= 1024; i++)
    printf "  %%op%d = %s i32 %%a, %%b\n", i, (i % 2 ? "add" : "sub")
  print "  ret i32 %op1024\n}"
}' > "$tmp/probability.ll"
"$OPT" -load-pass-plugin="$SO" -passes='instr-subst,verify' -add-mba-prob=100 \
       -add-sub-prob=0 "$tmp/probability.ll" -S -o "$tmp/mba.ll"
count=$(grep -c 'xor i32 %a, %b' "$tmp/mba.ll")
[ "$count" -eq 1024 ]
echo "  PASS: MBA probability at 100%"

"$OPT" -load-pass-plugin="$SO" -passes='instr-subst,verify' -S \
       "$DIR/mul_undef.golden.ll" -o "$tmp/mul.ll"
"FileCheck${SUF}" "$DIR/mul_undef.golden.ll" < "$tmp/mul.ll"
echo "  PASS: repeated additions use one frozen operand"

rename_ir() {
  "$OPT" -load-pass-plugin="$SO" -passes="$1,verify" -S "$2" -o "$3"
}
fixture="$DIR/rename.golden.ll"
rename_ir rename-functions "$fixture" "$tmp/renamed.ll"
rename_ir rename-functions,rename-functions "$fixture" "$tmp/twice.ll"
diff -u "$tmp/renamed.ll" "$tmp/twice.ll"
grep -Fq 'define private i32 @_f.1(' "$tmp/renamed.ll"
grep -Fq 'define internal void @retained(' "$tmp/renamed.ll"
grep -Fq 'define internal i32 @_f.3(' "$tmp/renamed.ll"
"llc${SUF}" -mtriple=x86_64-unknown-linux-gnu -filetype=obj "$tmp/renamed.ll" -o "$tmp/renamed.o"
"$CLANG" "$tmp/renamed.ll" -o "$tmp/renamed"
"$tmp/renamed"
echo "  PASS: local names, collision handling, function pointers and aliases"

for assembly in 'module asm ".quad calculate"' 'define void @use_asm() { call void asm sideeffect ".quad calculate", ""() ret void }'; do
  { echo "$assembly"; cat "$fixture"; } > "$tmp/asm.ll"
  rename_ir rename-functions "$tmp/asm.ll" "$tmp/asm.out.ll"
  grep -Fq 'define internal i32 @calculate(' "$tmp/asm.out.ll"
done
echo "  PASS: assembly references"

for enabled in 0 1; do
  OBF_RENAME_FUNCTIONS="$enabled" "$CLANG" -O0 -fpass-plugin="$SO" -S -emit-llvm \
      "$DIR/diff_test.c" -o "$tmp/clang.ll"
  if [ "$enabled" = 1 ]; then
    grep -Eq '^define internal .*@_f\.[0-9]+\(' "$tmp/clang.ll"
  else
    grep -Eq '^define internal .*@mix\(' "$tmp/clang.ll"
  fi
  "$CLANG" "$tmp/clang.ll" -o "$tmp/clang.out"
  "$tmp/clang.out" > "$tmp/checksum.$enabled"
done
diff -u "$tmp/checksum.0" "$tmp/checksum.1"
echo "  PASS: optional Clang renaming"
