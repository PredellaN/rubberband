#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

INPUT_MP3="${1:-/home/nicolas/Mixxx/Music/Kiz/Crates/25 - Fábio Hustle - Bipolar.mp3}"
TEMPO_MULT="1.08" # +8% tempo with keylock
TMP_DIR="$SCRIPT_DIR/tmp"
UPSTREAM_REF="${UPSTREAM_REF:-upstream/default}"
ACTIVE_LABEL="$(git rev-parse --abbrev-ref HEAD 2>/dev/null || echo active)"
ENGINES=("r3" "r3-short")

if [[ ! -f "$INPUT_MP3" ]]; then
    echo "ERROR: Input file not found: $INPUT_MP3" >&2
    exit 1
fi

if ! git rev-parse --verify "$UPSTREAM_REF" >/dev/null 2>&1; then
    echo "ERROR: Upstream ref '$UPSTREAM_REF' not found." >&2
    exit 1
fi

mkdir -p "$TMP_DIR"

SAMPLE_RATE=$(ffprobe -v error -select_streams a:0 -show_entries stream=sample_rate -of default=noprint_wrappers=1:nokey=1 "$INPUT_MP3")
CHANNELS=$(ffprobe -v error -select_streams a:0 -show_entries stream=channels -of default=noprint_wrappers=1:nokey=1 "$INPUT_MP3")

INPUT_F32="$TMP_DIR/input.f32"
if [[ ! -f "$INPUT_F32" ]]; then
    ffmpeg -y -v error -i "$INPUT_MP3" -vn -f f32le -acodec pcm_f32le "$INPUT_F32"
fi

WT_UPSTREAM="$TMP_DIR/wt_all_upstream"
cleanup() {
    if [[ -d "$WT_UPSTREAM" ]]; then
        git worktree remove --force "$WT_UPSTREAM" >/dev/null 2>&1 || rm -rf "$WT_UPSTREAM"
    fi
    git worktree prune >/dev/null 2>&1 || true
}
trap cleanup EXIT

echo "=== Full Mixxx Real-Time Simulation: $UPSTREAM_REF vs $ACTIVE_LABEL (R3 & R3-Short, +8% tempo, keylock) ==="
echo "Input: $INPUT_MP3 ($SAMPLE_RATE Hz, $CHANNELS ch)"
echo ""

RESULTS=()

# 1. Upstream baseline
git worktree remove --force "$WT_UPSTREAM" >/dev/null 2>&1 || rm -rf "$WT_UPSTREAM"
git worktree add --detach "$WT_UPSTREAM" "$UPSTREAM_REF" >/dev/null 2>&1
echo "--- Building $UPSTREAM_REF ---"
(
    cd "$WT_UPSTREAM"
    make -f otherbuilds/Makefile.linux -j"$(nproc)" >/dev/null
    g++ -std=c++11 -O3 -DNDEBUG -ffast-math \
        -I"$WT_UPSTREAM/rubberband" \
        "$SCRIPT_DIR/benchmark/mixxx_sim_bench.cpp" \
        "$WT_UPSTREAM/lib/librubberband.a" \
        -lpthread \
        -o "$WT_UPSTREAM/mixxx_sim_bench"
)
for engine in "${ENGINES[@]}"; do
    for buf in 64 128 256 512; do
        if [[ "$buf" -eq 512 ]]; then
            line=$("$WT_UPSTREAM/mixxx_sim_bench" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "$TEMPO_MULT" "$buf" "$engine" "$TMP_DIR/out_all_${engine}_upstream.wav")
        else
            line=$("$WT_UPSTREAM/mixxx_sim_bench" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "$TEMPO_MULT" "$buf" "$engine")
        fi
        echo "level=$UPSTREAM_REF $line"
        RESULTS+=("level=$UPSTREAM_REF $line")
    done
done

# 2. Active branch / working tree
echo "--- Building $ACTIVE_LABEL (active) ---"
make -f otherbuilds/Makefile.linux -j"$(nproc)" >/dev/null
g++ -std=c++11 -O3 -DNDEBUG -ffast-math \
    -I"$SCRIPT_DIR/rubberband" \
    "$SCRIPT_DIR/benchmark/mixxx_sim_bench.cpp" \
    "$SCRIPT_DIR/lib/librubberband.a" \
    -lpthread \
    -o "$TMP_DIR/mixxx_sim_bench_active"

for engine in "${ENGINES[@]}"; do
    for buf in 64 128 256 512; do
        if [[ "$buf" -eq 512 ]]; then
            line=$("$TMP_DIR/mixxx_sim_bench_active" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "$TEMPO_MULT" "$buf" "$engine" "$TMP_DIR/out_all_${engine}_active.wav")
        else
            line=$("$TMP_DIR/mixxx_sim_bench_active" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "$TEMPO_MULT" "$buf" "$engine")
        fi
        echo "level=$ACTIVE_LABEL $line"
        RESULTS+=("level=$ACTIVE_LABEL $line")
    done
done

echo ""
echo "=== Performance Comparison: $UPSTREAM_REF vs $ACTIVE_LABEL (R3 & R3-Short) ==="
python3 - "$UPSTREAM_REF" "${RESULTS[@]}" <<'PY'
import json
import sys
from pathlib import Path

upstream_label = sys.argv[1]
def parse(line):
    parts = dict(kv.split("=", 1) for kv in line.strip().split())
    return {k: (v if k in ("level", "engine") else float(v.rstrip("x"))) for k, v in parts.items()}

rows = [parse(a) for a in sys.argv[2:]]
baseline = {(r["engine"], int(r["buf"])): r for r in rows if r["level"] == upstream_label}

print(f"{'Level':<18} {'Engine':<9} {'Buf':>4} {'Budget':>8} {'AvgCPU':>8} {'RTF':>8} {'Speedup':>8} {'p50':>8} {'p95':>8} {'Max':>8} {'MaxRAM':>9} {'Misses':>11}")
print("-" * 119)
perf_by_engine = {"r3": [], "r3-short": []}
for r in rows:
    key = (r["engine"], int(r["buf"]))
    base_cpu = baseline[key]["avg_cpu_pct"] if key in baseline else r["avg_cpu_pct"]
    speedup = base_cpu / r["avg_cpu_pct"]
    r_out = dict(r)
    r_out["buf"] = int(r["buf"])
    r_out["callbacks"] = int(r["callbacks"])
    r_out["misses"] = int(r["misses"])
    r_out["speedup"] = speedup
    perf_by_engine[r["engine"]].append(r_out)
    print(
        f"{r['level']:<18} "
        f"{r['engine']:<9} "
        f"{int(r['buf']):>4} "
        f"{r['budget_ms']:>6.2f}ms "
        f"{r['avg_cpu_pct']:>6.2f}% "
        f"{r['rtf']:>6.2f}x "
        f"{speedup:>6.2f}x "
        f"{r['cb_p50_ms']:>6.2f}ms "
        f"{r['cb_p95_ms']:>6.2f}ms "
        f"{r['cb_max_ms']:>6.2f}ms "
        f"{r.get('max_rss_mb', 0.0):>6.1f} MB "
        f"{int(r['misses']):>5}/{int(r['callbacks'])}"
    )

for eng, data in perf_by_engine.items():
    Path(f"tmp/perf_all_{eng}.json").write_text(json.dumps(data, indent=2))
PY

echo ""
echo "=== Generating Audio Quality & Waveform Reports ==="
g++ -std=c++11 -O3 -DNDEBUG "$SCRIPT_DIR/benchmark/audio_diff.cpp" -o "$SCRIPT_DIR/benchmark/audio_diff"

for eng in "${ENGINES[@]}"; do
    "$SCRIPT_DIR/benchmark/audio_diff" "$TMP_DIR/out_all_${eng}_upstream.wav" "$TMP_DIR/out_all_${eng}_active.wav" > "$TMP_DIR/diff_all_${eng}.json"
    python3 "$SCRIPT_DIR/benchmark/generate_report.py" \
        "$TMP_DIR/quality_report_${eng}.html" \
        "$TMP_DIR/perf_all_${eng}.json" \
        "$TMP_DIR/diff_all_${eng}.json"
done

python3 - <<'PY'
import json
for eng in ("r3", "r3-short"):
    d = json.load(open(f"tmp/diff_all_{eng}.json"))
    print(f"[{eng:<8}] SNR: {d['snr_db']:>6.2f} dB | RMS Diff: {d['rms_diff_db']:>7.2f} dBFS | Max Abs Diff: {d['max_abs_diff_db']:>7.2f} dBFS")
PY
