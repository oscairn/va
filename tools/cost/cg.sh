#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-or-later
# Instruction cost of the DSP core with callgrind (the regression gate; docs/cost.md).
# Runs on aarch64 Linux with g++ and valgrind, e.g. in the device-like container:
#   docker run --rm -v "$PWD":/src:ro -v /tmp/cg:/out IMAGE sh /src/tools/cost/cg.sh /src /out [check]
# Builds tools/vcbench.cpp at -O3 -mcpu=cortex-a53, runs every case with one callgrind dump per
# measured 128-frame block, and prints instructions per block (mean, max). With "check" it fails
# (exit 1) when a case's mean is more than 10 % over tools/cost/baseline.txt, or the shell's hosted gate fails.
set -e
SRC=$1; OUT=$2; MODE=$3
F="-std=c++17 -O3 -DNDEBUG -mcpu=cortex-a53 $VA_FLAGS"  # VA_FLAGS: e.g. -DVC_LAYOUT=1 (the kernels' code layout)
mkdir -p "$OUT/runs"
g++ $F "$SRC/core/core.cpp" "$SRC/core/laws.cpp" "$SRC/core/patch.cpp" "$SRC/tools/vcbench.cpp" -o "$OUT/vcbench"
# the plugin as a host loads it, and the hosted driver (the shell's cost: hosted-* cases)
I="-I$SRC/third_party/clap/include -I$SRC/third_party/oscairn-clap/include"
g++ $F -shared -fPIC -fvisibility=hidden $I "$SRC/src/plugin.cpp" "$SRC/src/core_engine.cpp" "$SRC/src/model.cpp" "$SRC/core/core.cpp" "$SRC/core/laws.cpp" "$SRC/core/patch.cpp" -o "$OUT/va.clap"
g++ $F $I "$SRC/tools/hostbench.cpp" -o "$OUT/hostbench" -ldl
run() {  # name args...
  n=$1; shift; d="$OUT/runs/$n"; rm -rf "$d"; mkdir -p "$d"
  case "$n" in
  hosted*) valgrind --tool=callgrind --dump-line=no --callgrind-out-file="$d/cg.out" "$OUT/hostbench" "$OUT/va.clap" "$@" > "$d/out.txt" 2> "$d/err.txt";;
  *) valgrind --tool=callgrind --dump-line=no --callgrind-out-file="$d/cg.out" "$OUT/vcbench" cg "$@" "$d/v.tsv" > "$d/out.txt" 2> "$d/err.txt";;
  esac
  # per-block totals (dumps 1..N); the first measured block is dropped (warm caches of the tool itself)
  ls "$d"/cg.out.* | sort -t. -k3 -n | while read -r f; do sed -n "s/^totals: \([0-9]*\).*/\1/p" "$f"; done > "$d/blocks.txt"
  awk -v n="$n" 'NR>1 {s+=$1; c++; if ($1>m) m=$1} END {printf "%-10s blocks %5d  mean %8.0f  max %8.0f\n", n, c, s/c, m}' "$d/blocks.txt"
  case "$n" in shed*) echo "  $n first blocks (the shed block first): $(head -4 "$d/blocks.txt" | tr "\n" " ")";; esac
  rm -f "$d"/cg.out.*
}
run_cache() {  # name args... (Cortex-A53 cache geometry: 32 KB 2-way I1, 32 KB 4-way D1, 512 KB 16-way L2)
  n=$1; shift; d="$OUT/runs/$n"; rm -rf "$d"; mkdir -p "$d"
  valgrind --tool=callgrind --cache-sim=yes --I1=32768,2,64 --D1=32768,4,64 --LL=524288,16,64 --dump-line=no \
    --callgrind-out-file="$d/cg.out" "$OUT/hostbench" "$OUT/va.clap" "$@" > "$d/out.txt" 2> "$d/err.txt"
  ls "$d"/cg.out.* | sort -t. -k3 -n | tail -n +2 | while read -r f; do grep "^totals:" "$f"; done | \
    awk -v n="$n" '{i1+=$5; d1r+=$6; d1w+=$7; c++} END {printf "%-22s blocks %5d  I1mr %6.0f  D1mr %6.0f  D1mw %6.0f\n", n, c, i1/c, d1r/c, d1w/c}'
  rm -f "$d"/cg.out.*
}
{
run rest rest 0.5 0.5
for v in 1 4 8 16; do run held$v held $v 0.5 0.5; done
run held8-L1 held 8 0.5 0.5 lanes1
run pattern pattern 2 2
run shed8 shed 8 0.5 0.02
run shed16 shed 16 0.5 0.02
run hosted-rest rest 0.5 0.5
run hosted-held8 held 8 0.5 0.5
run hosted-pattern pattern 2 2
# sounds sharing the instance (docs/cost.md): N sounds of probe A, sound k on channel k and bus k (nine ports activated, or the main
# port only: -main), the notes taken in turn
for k in 5 8; do (export HOSTBENCH_SOUNDS=$k; run hosted-rest-s$k rest 0.5 0.5; run hosted-held8-s$k held 8 0.5 0.5); done
(export HOSTBENCH_SOUNDS=8 HOSTBENCH_PORTS=1; run hosted-rest-s8-main rest 0.5 0.5)
run_cache cache-hosted-held8 held 8 0.5 0.1
(export HOSTBENCH_SOUNDS=5; run_cache cache-hosted-held8-s5 held 8 0.5 0.1)
if [ -d "$SRC/tools/cost/plans" ] && [ "$MODE" != check ]; then
  for p in "$SRC"/tools/cost/plans/*.patch; do VC_PATCH="$p" run "plan-$(basename "$p" .patch)" held 8 0.5 0.5; done
fi
g++ $F -c "$SRC/core/core.cpp" -o "$OUT/core.o" && echo "core.cpp text $(size "$OUT/core.o" | awk 'NR==2 {print $1}') bytes"
} | tee "$OUT/summary.txt"
if [ "$MODE" = check ]; then
  fail=0
  while read -r name base; do
    case "$name" in ''|'#'*) continue;; esac
    got=$(awk -v n="$name" '$1==n {print $5}' "$OUT/summary.txt")
    if [ -z "$got" ] || [ "$(awk -v g="$got" -v b="$base" 'BEGIN {print (g > b * 1.10)}')" = 1 ]; then
      echo "REGRESSION $name: $got instructions a block, baseline $base (+10 % allowed)"; fail=1
    else echo "ok $name: $got (baseline $base)"; fi
  done < "$SRC/tools/cost/baseline.txt"
  # the shell's gate (docs/cost.md): hosted at rest at most 1,000 a block, with 1 sound and with 8 sounds prepared (the main port);
  # hosted at 8 voices at most 3 % over the core alone
  hr=$(awk '$1=="hosted-rest" {print $5}' "$OUT/summary.txt"); h8=$(awk '$1=="hosted-held8" {print $5}' "$OUT/summary.txt")
  hs=$(awk '$1=="hosted-rest-s8-main" {print $5}' "$OUT/summary.txt"); c8=$(awk '$1=="held8" {print $5}' "$OUT/summary.txt")
  if [ "$(awk -v r="$hr" -v s="$hs" -v h="$h8" -v c="$c8" 'BEGIN {print (r > 1000 || s > 1000 || h > c * 1.03)}')" = 1 ]; then
    echo "SHELL GATE: hosted rest $hr and with 8 sounds $hs (at most 1000), hosted 8 voices $h8 against the core's $c8 (at most +3 %)"; fail=1
  else echo "ok shell: hosted rest $hr, with 8 sounds $hs, hosted 8 voices $h8 (core $c8)"; fi
  # Cortex-A53 L1 cache gate (docs/cost.md): catches code-bloat I1 thrashing and hot-struct D1 regressions that Ir alone misses
  i1=$(awk '$1=="cache-hosted-held8" {print $5}' "$OUT/summary.txt"); d1=$(awk '$1=="cache-hosted-held8" {print $7}' "$OUT/summary.txt")
  i5=$(awk '$1=="cache-hosted-held8-s5" {print $5}' "$OUT/summary.txt"); d5=$(awk '$1=="cache-hosted-held8-s5" {print $7}' "$OUT/summary.txt")
  if [ -z "$i1" ] || [ -z "$i5" ] || [ "$(awk -v i1="$i1" -v d1="$d1" -v i5="$i5" -v d5="$d5" 'BEGIN {print (i1 > 400 || d1 > 2400 || i5 > 1000 || d5 > 4000)}')" = 1 ]; then
    echo "CACHE GATE: hosted-held8 I1mr=$i1 (<=400) D1mr=$d1 (<=2400), hosted-held8-s5 I1mr=$i5 (<=1000) D1mr=$d5 (<=4000)"; fail=1
  else echo "ok cache: hosted-held8 I1mr=$i1 D1mr=$d1, hosted-held8-s5 I1mr=$i5 D1mr=$d5"; fi
  exit $fail
fi
