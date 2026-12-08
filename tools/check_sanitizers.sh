#!/usr/bin/env bash
# HarmonicFet: the sanitizer checks, on top of python tools/build_all.py (macOS with Apple clang, or Linux with clang).
#
#   tools/check_sanitizers.sh     1. DSP tests under ASan/UBSan
#                                 2. the plugin (src/HarmonicFet.cpp + the SDK framework) built as a library with
#                                    ASan/UBSan, and tests/plugin_e2e.cpp (identity, no host calls, threaded stress) run on it
#                                 3. the same with TSan (a separate build: TSan and ASan do not mix)
#
# TSan reports from the SDK framework's own glue (Plugin::internalSetSampleRate / internalSetBlockSize /
# internalResume writing sampleRate_, blockSize_, prepared_, numMidiIn_, currentProgram_ on the UI thread while
# internalProcess reads them) are known, shared by every SDK plugin and not ours to fix (docs/DESIGN.md). The script
# fails if any TSan report has a frame in this plugin's own code (src/), or if the e2e test fails.
set -euo pipefail
PROJ="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${MPC_SDK:-$(cd "$PROJ/../.." && pwd)}"
CXX="${CXX:-clang++}"
OUT="$PROJ/build/sanitize"
mkdir -p "$OUT"
cd "$PROJ"
if [ "$(uname)" = "Darwin" ]; then LIBEXT=dylib; SHARED=(-dynamiclib); LDL=(); else LIBEXT=so; SHARED=(-shared -fPIC); LDL=(-ldl -lpthread); fi
INC=(-I"$SDK/framework" -Isrc -Itests -Itests/ref_1_1_0)
COMMON=(-std=c++17 -O1 -g -fno-omit-frame-pointer -Wall -Wextra -Wshadow -DHFET_SANITIZE)

echo "== DSP tests (ASan/UBSan)"
"$CXX" "${COMMON[@]}" -fsanitize=address,undefined -fno-sanitize-recover=undefined "${INC[@]}" tests/dsp_test.cpp \
    -o "$OUT/dsp_test_asan"
"$OUT/dsp_test_asan" > "$OUT/dsp_test_asan.log" 2>&1 || { cat "$OUT/dsp_test_asan.log"; exit 1; }
tail -1 "$OUT/dsp_test_asan.log"

echo "== plugin + end-to-end stress (ASan/UBSan)"
"$CXX" "${COMMON[@]}" -fsanitize=address,undefined -fno-sanitize-recover=undefined "${SHARED[@]}" "${INC[@]}" \
    src/HarmonicFet.cpp -o "$OUT/harmonicfet_asan.$LIBEXT"
"$CXX" "${COMMON[@]}" -fsanitize=address,undefined -fno-sanitize-recover=undefined "${INC[@]}" tests/plugin_e2e.cpp \
    ${LDL[@]+"${LDL[@]}"} -o "$OUT/plugin_e2e_asan"
ASAN_OPTIONS=detect_leaks=0:abort_on_error=0 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
    "$OUT/plugin_e2e_asan" "$OUT/harmonicfet_asan.$LIBEXT" 2>&1 | tee "$OUT/plugin_e2e_asan.log"
[ "${PIPESTATUS[0]}" -eq 0 ] || { echo "FAILED: e2e under ASan/UBSan"; exit 1; }
if grep -q "ERROR: AddressSanitizer\|runtime error:" "$OUT/plugin_e2e_asan.log"; then echo "FAILED: ASan/UBSan report"; exit 1; fi

echo "== plugin + end-to-end stress (TSan)"
"$CXX" "${COMMON[@]}" -fsanitize=thread "${SHARED[@]}" "${INC[@]}" src/HarmonicFet.cpp -o "$OUT/harmonicfet_tsan.$LIBEXT"
"$CXX" "${COMMON[@]}" -fsanitize=thread "${INC[@]}" tests/plugin_e2e.cpp ${LDL[@]+"${LDL[@]}"} -o "$OUT/plugin_e2e_tsan"
set +e
TSAN_OPTIONS="halt_on_error=0:report_signal_unsafe=0:history_size=4" \
    "$OUT/plugin_e2e_tsan" "$OUT/harmonicfet_tsan.$LIBEXT" > "$OUT/plugin_e2e_tsan.log" 2>&1
rc=$?
set -e
grep "plugin_e2e\|stress:\|FAIL" "$OUT/plugin_e2e_tsan.log" || true
reports=$(grep -c "WARNING: ThreadSanitizer" "$OUT/plugin_e2e_tsan.log" || true)
python3 - "$OUT/plugin_e2e_tsan.log" <<'EOF'
import re, sys
text = open(sys.argv[1], errors="replace").read()
ours, framework, other = 0, {}, 0
for rep in text.split("WARNING: ThreadSanitizer")[1:]:
    rep = rep.split("SUMMARY:")[0]
    # only the racing accesses' stacks (not "Location is ... allocated by", not "Thread T1 created by")
    access = re.findall(r"\n  (?:Previous )?(?:[Aa]tomic )?(?:[Rr]ead|[Ww]rite)[^\n]*\n((?:    #\d+[^\n]*\n)+)", rep)
    frames = "".join(access)
    if "HarmonicFet.cpp" in frames or "hfet_engine.h" in frames:
        ours += 1
        print(rep)
        continue
    tops = re.findall(r"    #0 (.*?) \S+:\d*\s*\(|    #0 (.*?) mpc_plugin\.h", frames)
    tops = sorted({(t[0] or t[1]).split("(")[0] for t in tops})
    if "mpc_plugin.h" in frames and all("mpc::" in t for t in tops):
        key = " / ".join(tops)
        framework[key] = framework.get(key, 0) + 1
    else:
        other += 1
        print(rep)
print("  TSan reports with a frame in the plugin's own code (src/): %d" % ours)
for k, v in sorted(framework.items()):
    print("  TSan report inside the SDK framework (known, shared by every SDK plugin): %s  x%d" % (k, v))
print("  other TSan reports: %d" % other)
sys.exit(1 if ours or other else 0)
EOF
echo "  ($reports TSan warnings in all; full log: $OUT/plugin_e2e_tsan.log)"
[ "$rc" -eq 0 ] || grep -q "plugin_e2e: all passed" "$OUT/plugin_e2e_tsan.log" || { echo "FAILED: e2e under TSan"; exit 1; }
echo "== all sanitizer checks passed"
