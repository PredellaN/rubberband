#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

INPUT_MP3="${1:-/home/nicolas/Mixxx/Music/Kiz/Crates/25 - Fábio Hustle - Bipolar.mp3}"
TEMPO_MULT="${2:-1.08}" # +8% tempo with keylock by default
TMP_DIR="$SCRIPT_DIR/tmp"
UPSTREAM_REF="${UPSTREAM_REF:-upstream/default}"
ACTIVE_LABEL="$(git rev-parse --abbrev-ref HEAD 2>/dev/null || echo active)"
ENGINES=("r3" "r3-short")
BUFFERS=(256)

if [[ ! -f "$INPUT_MP3" ]]; then
    echo "ERROR: Input file not found: $INPUT_MP3" >&2
    exit 1
fi

if ! git rev-parse --verify "$UPSTREAM_REF" >/dev/null 2>&1; then
    echo "ERROR: Upstream ref '$UPSTREAM_REF' not found." >&2
    exit 1
fi

mkdir -p "$TMP_DIR"

if [[ ! -d "$TMP_DIR/signalsmith-stretch/include" ]]; then
    echo "--- Cloning signalsmith-stretch ---"
    git clone --depth 1 https://github.com/Signalsmith-Audio/signalsmith-stretch.git "$TMP_DIR/signalsmith-stretch" >/dev/null 2>&1
fi
if [[ ! -d "$TMP_DIR/signalsmith-linear/include" ]]; then
    echo "--- Cloning signalsmith-linear ---"
    git clone --depth 1 --branch 0.6.6 https://github.com/Signalsmith-Audio/linear.git "$TMP_DIR/signalsmith-linear" >/dev/null 2>&1
fi

if [[ ! -d "$TMP_DIR/bungee/src" ]]; then
    echo "--- Cloning bungee ---"
    git clone --depth 1 https://github.com/bungee-audio-stretch/bungee.git "$TMP_DIR/bungee" >/dev/null 2>&1
fi
if [[ ! -d "$TMP_DIR/bungee/submodules/eigen/Eigen" || ! -f "$TMP_DIR/bungee/submodules/pffft/pffft.c" ]]; then
    echo "--- Initializing bungee submodules ---"
    (cd "$TMP_DIR/bungee" && git submodule update --init --depth 1 submodules/eigen submodules/pffft >/dev/null 2>&1)
fi

SAMPLE_RATE=$(ffprobe -v error -select_streams a:0 -show_entries stream=sample_rate -of default=noprint_wrappers=1:nokey=1 "$INPUT_MP3")
CHANNELS=$(ffprobe -v error -select_streams a:0 -show_entries stream=channels -of default=noprint_wrappers=1:nokey=1 "$INPUT_MP3")

INPUT_F32="$TMP_DIR/input.f32"
if [[ ! -f "$INPUT_F32" ]]; then
    ffmpeg -y -v error -i "$INPUT_MP3" -vn -f f32le -acodec pcm_f32le "$INPUT_F32"
fi

WT_UPSTREAM="$TMP_DIR/wt_signalsmith_upstream"
cleanup() {
    if [[ -d "$WT_UPSTREAM" ]]; then
        git worktree remove --force "$WT_UPSTREAM" >/dev/null 2>&1 || rm -rf "$WT_UPSTREAM"
    fi
    git worktree prune >/dev/null 2>&1 || true
}
trap cleanup EXIT

echo "=== Mixxx Real-Time Simulation: r2, r3, r3-short, my r3, my r3-short, signalsmith, signalsmith-cheap, bungee (tempo=${TEMPO_MULT}x, keylock) ==="
echo "Input: $INPUT_MP3 ($SAMPLE_RATE Hz, $CHANNELS ch)"
echo ""

RESULTS=()

# 1. Upstream baseline (r2, r3, r3-short)
git worktree remove --force "$WT_UPSTREAM" >/dev/null 2>&1 || rm -rf "$WT_UPSTREAM"
git worktree add --detach "$WT_UPSTREAM" "$UPSTREAM_REF" >/dev/null 2>&1
echo "--- Building $UPSTREAM_REF (r2, r3, r3-short) ---"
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
for engine in r2 "${ENGINES[@]}"; do
    for buf in "${BUFFERS[@]}"; do
        line=$("$WT_UPSTREAM/mixxx_sim_bench" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "$TEMPO_MULT" "$buf" "$engine")
        label="$engine"
        echo "name=$label $line"
        RESULTS+=("name=$label $line")
    done
done

# 2. Active branch / working tree (my r3, my r3-short)
echo "--- Building $ACTIVE_LABEL (my r3, my r3-short) ---"
make -f otherbuilds/Makefile.linux -j"$(nproc)" >/dev/null
g++ -std=c++11 -O3 -DNDEBUG -ffast-math \
    -I"$SCRIPT_DIR/rubberband" \
    "$SCRIPT_DIR/benchmark/mixxx_sim_bench.cpp" \
    "$SCRIPT_DIR/lib/librubberband.a" \
    -lpthread \
    -o "$TMP_DIR/mixxx_sim_bench_active"

for engine in "${ENGINES[@]}"; do
    for buf in "${BUFFERS[@]}"; do
        line=$("$TMP_DIR/mixxx_sim_bench_active" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "$TEMPO_MULT" "$buf" "$engine")
        label="my-$engine"
        echo "name=$label $line"
        RESULTS+=("name=$label $line")
    done
done

# 3. Signalsmith Stretch
echo "--- Building signalsmith ---"
g++ -std=c++11 -O3 -DNDEBUG -ffast-math \
    -I"$TMP_DIR/signalsmith-stretch/include" \
    -I"$TMP_DIR/signalsmith-linear/include" \
    "$SCRIPT_DIR/benchmark/signalsmith_sim_bench.cpp" \
    -o "$TMP_DIR/signalsmith_sim_bench"

for s_eng in signalsmith signalsmith-cheap; do
    for buf in "${BUFFERS[@]}"; do
        line=$("$TMP_DIR/signalsmith_sim_bench" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "$TEMPO_MULT" "$buf" "$s_eng")
        echo "name=$s_eng $line"
        RESULTS+=("name=$s_eng $line")
    done
done

# 4. Bungee
echo "--- Building bungee ---"
BUNGEE_OBJ_DIR="$TMP_DIR/bungee_obj"
mkdir -p "$BUNGEE_OBJ_DIR"
gcc -O3 -DNDEBUG -ffast-math -fno-finite-math-only -fno-exceptions -c "$TMP_DIR/bungee/submodules/pffft/pffft.c" -o "$BUNGEE_OBJ_DIR/pffft.o"
gcc -O3 -DNDEBUG -ffast-math -fno-finite-math-only -fno-exceptions -c "$TMP_DIR/bungee/submodules/pffft/fftpack.c" -o "$BUNGEE_OBJ_DIR/fftpack.o"
BUNGEE_OBJS=("$BUNGEE_OBJ_DIR/pffft.o" "$BUNGEE_OBJ_DIR/fftpack.o")
for src in "$TMP_DIR/bungee/src/"*.cpp; do
    obj="$BUNGEE_OBJ_DIR/$(basename "${src%.cpp}.o")"
    g++ -std=c++20 -O3 -DNDEBUG -fwrapv \
        -DEIGEN_DONT_PARALLELIZE=1 -DBUNGEE_SELF_TEST=0 \
        -DBUNGEE_VISIBILITY= -DBUNGEE_VERSION='"0.0.0"' -Deigen_assert=BUNGEE_ASSERT1 \
        -I"$TMP_DIR/bungee" -I"$TMP_DIR/bungee/submodules/eigen" -I"$TMP_DIR/bungee/submodules/pffft" \
        -c "$src" -o "$obj"
    BUNGEE_OBJS+=("$obj")
done
g++ -std=c++20 -O3 -DNDEBUG \
    -I"$TMP_DIR/bungee" \
    "$SCRIPT_DIR/benchmark/bungee_sim_bench.cpp" \
    "${BUNGEE_OBJS[@]}" \
    -o "$TMP_DIR/bungee_sim_bench"

for buf in "${BUFFERS[@]}"; do
    line=$("$TMP_DIR/bungee_sim_bench" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "$TEMPO_MULT" "$buf" "bungee")
    echo "name=bungee $line"
    RESULTS+=("name=bungee $line")
done

echo ""
echo "=== Performance Comparison: r2 vs r3 vs r3-short vs my-r3 vs my-r3-short vs signalsmith vs signalsmith-cheap vs bungee ==="
python3 - "${RESULTS[@]}" <<'PY'
import json
import sys
from pathlib import Path

def parse(line):
    parts = dict(kv.split("=", 1) for kv in line.strip().split())
    return {k: (v if k in ("name", "engine") else float(v.rstrip("x"))) for k, v in parts.items()}

def color_rgb(t, text):
    c = max(0.0, min(1.0, t))
    if c < 0.5:
        k = c * 2.0
        r = int(round(248 + (245 - 248) * k))
        g = int(round(113 + (158 - 113) * k))
        b = int(round(113 + (11 - 113) * k))
    else:
        k = (c - 0.5) * 2.0
        r = int(round(245 + (52 - 245) * k))
        g = int(round(158 + (211 - 158) * k))
        b = int(round(11 + (153 - 11) * k))
    return f"\033[38;2;{r};{g};{b}m{text}\033[0m"

rows = [parse(a) for a in sys.argv[1:]]
baseline_r3 = {int(r["buf"]): r for r in rows if r["name"] == "r3"}

print(f"{'Engine':<20} {'Buf':>13} {'AvgCPU':>8} {'vs r3':>8} {'Max':>8} {'MaxRAM':>9} {'Misses':>11}")
print("-" * 83)

perf_json = []
by_buf = {}
for r in rows:
    buf = int(r["buf"])
    base_cpu = baseline_r3[buf]["avg_cpu_pct"] if buf in baseline_r3 else r["avg_cpu_pct"]
    speedup = base_cpu / r["avg_cpu_pct"]
    r_out = dict(r)
    r_out["buf"] = buf
    r_out["callbacks"] = int(r["callbacks"])
    r_out["misses"] = int(r["misses"])
    r_out["speedup_vs_r3"] = speedup
    perf_json.append(r_out)
    by_buf.setdefault(buf, []).append(r_out)

for buf in sorted(by_buf):
    for r in by_buf[buf]:
        buf_s = f"{r['buf']} ({r['budget_ms']:.2f}ms)"
        cpu_s = color_rgb(1.0 - (r["avg_cpu_pct"] - 1.5) / 10.0, f"{r['avg_cpu_pct']:>6.2f}%")
        spd_s = color_rgb((r["speedup_vs_r3"] - 0.8) / 2.2, f"{r['speedup_vs_r3']:>6.2f}x")
        max_s = color_rgb(1.0 - (r["cb_max_ms"] / r["budget_ms"]), f"{r['cb_max_ms']:>6.2f}ms")
        miss_s = color_rgb(1.0 if r["misses"] == 0 else 0.0, f"{r['misses']:>5}/{r['callbacks']}")
        print(
            f"{r['name']:<20} "
            f"{buf_s:>13} "
            f"{cpu_s} "
            f"{spd_s} "
            f"{max_s} "
            f"{r.get('max_rss_mb', 0.0):>6.1f} MB "
            f"{miss_s}"
        )
    print("-" * 83)

Path("tmp/perf_signalsmith_comparison.json").write_text(json.dumps(perf_json, indent=2))
PY
