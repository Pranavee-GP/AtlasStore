#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

BUILD_OUT="${BUILD_OUT:-/tmp/atlas_verify_release}"
ASAN_OUT="${ASAN_OUT:-/tmp/atlas_verify_asan}"
TSAN_OUT="${TSAN_OUT:-/tmp/atlas_verify_tsan}"
DEMO_DIR="/tmp/atlas_cli_demo"

echo "=== 1. RELEASE BUILD + ALL 6 TEST SUITES ==="
make -j8 BUILD_DIR="$BUILD_OUT" all test

echo "=== 2. LIVE 3-NODE CLUSTER + ATLAS_CLI END-TO-END TEST ==="
rm -rf "$DEMO_DIR"
mkdir -p "$DEMO_DIR"

"$BUILD_OUT/atlas_node" --id node1 --port 17001 --data "$DEMO_DIR/n1" >"$DEMO_DIR/n1.log" 2>&1 &
P1=$!
"$BUILD_OUT/atlas_node" --id node2 --port 17002 --data "$DEMO_DIR/n2" >"$DEMO_DIR/n2.log" 2>&1 &
P2=$!
"$BUILD_OUT/atlas_node" --id node3 --port 17003 --data "$DEMO_DIR/n3" >"$DEMO_DIR/n3.log" 2>&1 &
P3=$!
sleep 0.5

"$BUILD_OUT/atlas_router" --port 17000 \
  --nodes node1=127.0.0.1:17001,node2=127.0.0.1:17002,node3=127.0.0.1:17003 \
  --rf 3 --w 2 --r 2 >"$DEMO_DIR/r.log" 2>&1 &
PR=$!

cleanup() {
  kill "$PR" "$P1" "$P2" "$P3" 2>/dev/null || true
  wait 2>/dev/null || true
}
trap cleanup EXIT
sleep 0.5

"$BUILD_OUT/atlas_cli" --port 17000 --cmd "HEALTH"
"$BUILD_OUT/atlas_cli" --port 17000 --cmd "PUT emp:001 team=storage;role=sde"
"$BUILD_OUT/atlas_cli" --port 17000 --cmd "PUT emp:002 team=storage;role=principal"
"$BUILD_OUT/atlas_cli" --port 17000 --cmd "GET emp:001"
"$BUILD_OUT/atlas_cli" --port 17000 --cmd "UPDATE emp:001 team=storage;role=senior_sde"
"$BUILD_OUT/atlas_cli" --port 17000 --cmd "EXISTS emp:001"
"$BUILD_OUT/atlas_cli" --port 17000 --cmd "SCAN emp:"
"$BUILD_OUT/atlas_cli" --port 17000 --cmd "QUERY team=storage"
"$BUILD_OUT/atlas_cli" --port 17000 --cmd "QUERY RANGE emp:001 emp:002"
"$BUILD_OUT/atlas_cli" --port 17000 --cmd "DELETE emp:002"
"$BUILD_OUT/atlas_cli" --port 17000 --cmd "EXISTS emp:002"
"$BUILD_OUT/atlas_cli" --port 17000 --cmd "STATS"

cleanup
trap - EXIT

echo "=== 3. ASAN + UBSAN TEST SUITE ==="
make -j8 ASAN_DIR="$ASAN_OUT" test-asan

echo "=== 4. THREADSANITIZER TEST SUITE ==="
make -j8 TSAN_DIR="$TSAN_OUT" test-tsan

echo "=== ALL VERIFICATIONS PASSED ==="
