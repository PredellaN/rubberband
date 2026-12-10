#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

INPUT_MP3="${1:-/home/nicolas/Mixxx/Music/Kiz/Crates/25 - Fábio Hustle - Bipolar.mp3}"
BUF_SIZE=256
TMP_DIR="$SCRIPT_DIR/tmp"
UPSTREAM_REF="${UPSTREAM_REF:-upstream/default}"
ACTIVE_LABEL="$(git rev-parse --abbrev-ref HEAD 2>/dev/null || echo active)"

if [[ ! -f "$INPUT_MP3" ]]; then
    echo "ERROR: Input file not found: $INPUT_MP3" >&2
    exit 1
fi

if ! command -v flatpak >/dev/null 2>&1 || ! flatpak info fm.reaper.Reaper >/dev/null 2>&1; then
    echo "ERROR: flatpak fm.reaper.Reaper is not installed." >&2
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
DURATION=$(ffprobe -v error -show_entries format=duration -of default=noprint_wrappers=1:nokey=1 "$INPUT_MP3")

INPUT_F32="$TMP_DIR/input_pb.f32"
INPUT_WAV="$TMP_DIR/input_pb.wav"
if [[ ! -f "$INPUT_F32" || ! -f "$INPUT_WAV" ]]; then
    ffmpeg -y -v error -i "$INPUT_MP3" -vn -f f32le -acodec pcm_f32le "$INPUT_F32"
    python3 - "$INPUT_F32" "$INPUT_WAV" "$SAMPLE_RATE" "$CHANNELS" <<'PY'
import struct, sys
raw = open(sys.argv[1], "rb").read()
sr, ch = int(sys.argv[3]), int(sys.argv[4])
n = len(raw)
hdr = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + n, b"WAVE", b"fmt ", 16, 3, ch, sr, sr * ch * 4, ch * 4, 32, b"data", n)
open(sys.argv[2], "wb").write(hdr + raw)
PY
fi

WT_UPSTREAM="$TMP_DIR/wt_pb_upstream"
cleanup() {
    if [[ -d "$WT_UPSTREAM" ]]; then
        git worktree remove --force "$WT_UPSTREAM" >/dev/null 2>&1 || rm -rf "$WT_UPSTREAM"
    fi
    git worktree prune >/dev/null 2>&1 || true
}
trap cleanup EXIT

echo "=== Keylock (+8% Tempo) Quality Benchmark vs REAPER Elastique 3.3.3 Pro (buf=${BUF_SIZE}) ==="
echo "Input: $INPUT_MP3 ($SAMPLE_RATE Hz, $CHANNELS ch, ${DURATION}s)"
echo ""

# 1. Render reference with REAPER Elastique 3.3.3 Pro
echo "--- Rendering reference with REAPER (élastique 3.3.3 Pro) ---"
REAPER_RAW_WAV="$TMP_DIR/out_pb_reaper_raw.wav"
REAPER_WAV="$TMP_DIR/out_pb_elastique.wav"
RPP_FILE="$TMP_DIR/pitch_bend_reaper.rpp"
rm -f "$REAPER_RAW_WAV" "$REAPER_WAV"

python3 - "$INPUT_WAV" "$REAPER_RAW_WAV" "$RPP_FILE" "$SAMPLE_RATE" "$CHANNELS" "$DURATION" <<'PY'
import sys
in_wav, out_wav, rpp_path, sr, ch, dur = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5]), float(sys.argv[6])
tempo = 1.08
out_dur = dur / tempo

rpp = f"""<REAPER_PROJECT 0.1 "7.85/linux-x86_64" 1796552474 0
  RENDER_FILE "{out_wav}"
  RENDER_PATTERN ""
  RENDER_FMT 0 {ch} {sr}
  RENDER_1X 0 0
  RENDER_RANGE 1 0 {out_dur:.6f} 0 1000
  RENDER_RESAMPLE 3 0 1
  RENDER_ADDTOPROJ 0
  RENDER_STEMS 0
  RENDER_DITHER 0
  DEFPITCHMODE 589824 0
  SAMPLERATE {sr} 0 0
  <RENDER_CFG
    ZXZhdxgAAQ==
  >
  MASTER_NCH {ch} {ch}
  <TRACK
    NAME "Bench"
    <ITEM
      POSITION 0
      LENGTH {out_dur:.6f}
      LOOP 0
      PLAYRATE {tempo:.6f} 1 0 -1 0 0.0025
      <SOURCE WAVE
        FILE "{in_wav}"
      >
    >
  >
>
"""
open(rpp_path, "w").write(rpp)
PY

flatpak run fm.reaper.Reaper -nosplash -ignoreerrors -renderproject "$RPP_FILE" >/dev/null 2>&1

python3 - "$REAPER_RAW_WAV" "$REAPER_WAV" "$SAMPLE_RATE" "$CHANNELS" <<'PY'
import struct, subprocess, sys
src, dst, sr, ch = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
raw = subprocess.check_output(["ffmpeg", "-y", "-v", "error", "-i", src, "-f", "f32le", "-acodec", "pcm_f32le", "-"])
n = len(raw)
hdr = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + n, b"WAVE", b"fmt ", 16, 3, ch, sr, sr * ch * 4, ch * 4, 32, b"data", n)
open(dst, "wb").write(hdr + raw)
PY

PERF_LINES=()

# 2. Upstream baseline (r2, r3, r3-short)
git worktree remove --force "$WT_UPSTREAM" >/dev/null 2>&1 || rm -rf "$WT_UPSTREAM"
git worktree add --detach "$WT_UPSTREAM" "$UPSTREAM_REF" >/dev/null 2>&1
echo "--- Building & running $UPSTREAM_REF (r2, r3, r3-short) ---"
(
    cd "$WT_UPSTREAM"
    make -f otherbuilds/Makefile.linux -j"$(nproc)" >/dev/null
    g++ -std=c++11 -O3 -DNDEBUG -ffast-math \
        -I"$WT_UPSTREAM/rubberband" \
        "$SCRIPT_DIR/benchmark/pitch_bend_bench.cpp" \
        "$WT_UPSTREAM/lib/librubberband.a" \
        -lpthread \
        -o "$WT_UPSTREAM/pitch_bend_bench"
)
for eng in r2 r3 r3-short; do
    line=$("$WT_UPSTREAM/pitch_bend_bench" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "$BUF_SIZE" "$eng" "$TMP_DIR/out_pb_${eng}.wav")
    echo "name=$eng $line"
    PERF_LINES+=("name=$eng $line")
done

# 3. Active branch (my-r3, my-r3-short)
echo "--- Building & running $ACTIVE_LABEL (my-r3, my-r3-short) ---"
make -f otherbuilds/Makefile.linux -j"$(nproc)" >/dev/null
g++ -std=c++11 -O3 -DNDEBUG -ffast-math \
    -I"$SCRIPT_DIR/rubberband" \
    "$SCRIPT_DIR/benchmark/pitch_bend_bench.cpp" \
    "$SCRIPT_DIR/lib/librubberband.a" \
    -lpthread \
    -o "$TMP_DIR/pitch_bend_bench_active"

for eng in r3 r3-short; do
    line=$("$TMP_DIR/pitch_bend_bench_active" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "$BUF_SIZE" "$eng" "$TMP_DIR/out_pb_my-${eng}.wav")
    echo "name=my-$eng $line"
    PERF_LINES+=("name=my-$eng $line")
done

# 4. Signalsmith (signalsmith, signalsmith-cheap)
echo "--- Building & running signalsmith & signalsmith-cheap ---"
g++ -std=c++11 -O3 -DNDEBUG -ffast-math \
    -I"$TMP_DIR/signalsmith-stretch/include" \
    -I"$TMP_DIR/signalsmith-linear/include" \
    "$SCRIPT_DIR/benchmark/signalsmith_pitch_bend_bench.cpp" \
    -o "$TMP_DIR/signalsmith_pitch_bend_bench"

for eng in signalsmith signalsmith-cheap; do
    line=$("$TMP_DIR/signalsmith_pitch_bend_bench" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "$BUF_SIZE" "$eng" "$TMP_DIR/out_pb_${eng}.wav")
    echo "name=$eng $line"
    PERF_LINES+=("name=$eng $line")
done

# 4b. Bungee
echo "--- Building & running bungee ---"
BUNGEE_OBJ_DIR="$TMP_DIR/bungee_obj"
mkdir -p "$BUNGEE_OBJ_DIR"
if [[ ! -f "$BUNGEE_OBJ_DIR/pffft.o" ]]; then
    gcc -O3 -DNDEBUG -ffast-math -fno-finite-math-only -fno-exceptions -c "$TMP_DIR/bungee/submodules/pffft/pffft.c" -o "$BUNGEE_OBJ_DIR/pffft.o"
    gcc -O3 -DNDEBUG -ffast-math -fno-finite-math-only -fno-exceptions -c "$TMP_DIR/bungee/submodules/pffft/fftpack.c" -o "$BUNGEE_OBJ_DIR/fftpack.o"
    for src in "$TMP_DIR/bungee/src/"*.cpp; do
        obj="$BUNGEE_OBJ_DIR/$(basename "${src%.cpp}.o")"
        g++ -std=c++20 -O3 -DNDEBUG -fwrapv \
            -DEIGEN_DONT_PARALLELIZE=1 -DBUNGEE_SELF_TEST=0 \
            -DBUNGEE_VISIBILITY= -DBUNGEE_VERSION='"0.0.0"' -Deigen_assert=BUNGEE_ASSERT1 \
            -I"$TMP_DIR/bungee" -I"$TMP_DIR/bungee/submodules/eigen" -I"$TMP_DIR/bungee/submodules/pffft" \
            -c "$src" -o "$obj"
    done
fi
g++ -std=c++20 -O3 -DNDEBUG \
    -I"$TMP_DIR/bungee" \
    "$SCRIPT_DIR/benchmark/bungee_sim_bench.cpp" \
    "$BUNGEE_OBJ_DIR/"*.o \
    -o "$TMP_DIR/bungee_sim_bench"
line=$("$TMP_DIR/bungee_sim_bench" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "1.08" "$BUF_SIZE" "bungee" "$TMP_DIR/out_pb_bungee.wav")
echo "name=bungee $line"
PERF_LINES+=("name=bungee $line")

# 5. Audio quality diff vs REAPER Elastique
echo ""
echo "--- Computing quality metrics vs REAPER Elastique 3.3.3 Pro ---"
g++ -std=c++11 -O3 -DNDEBUG "$SCRIPT_DIR/benchmark/audio_diff.cpp" -o "$SCRIPT_DIR/benchmark/audio_diff"

for name in r2 r3 r3-short my-r3 my-r3-short signalsmith signalsmith-cheap bungee; do
    "$SCRIPT_DIR/benchmark/audio_diff" "$REAPER_WAV" "$TMP_DIR/out_pb_${name}.wav" > "$TMP_DIR/diff_pb_${name}.json"
done

echo ""
echo "=== Keylock (+8% Tempo) Quality vs REAPER Elastique 3.3.3 Pro (buf=${BUF_SIZE}) ==="
python3 - "${PERF_LINES[@]}" <<'PY'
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

perf = {r["name"]: r for r in (parse(a) for a in sys.argv[1:])}
names = ["r2", "r3", "r3-short", "my-r3", "my-r3-short", "signalsmith", "signalsmith-cheap", "bungee"]

print(f"{'Engine':<20} {'BarkLSD':>9} {'SpecCorr':>9} {'EnvCorr':>9} {'EnvDiff':>9} {'Lag':>8} {'SNR':>8} {'AvgCPU':>8} {'Max':>8} {'Misses':>9}")
print("-" * 104)

summary = []
for name in names:
    d = json.load(open(f"tmp/diff_pb_{name}.json"))
    p = perf[name]
    lsd_s = color_rgb(1.0 - (d["bark_lsd_db"] - 0.5) / 5.5, f"{d['bark_lsd_db']:>6.2f} dB")
    scorr_s = color_rgb((d["spectral_corr"] - 0.85) / 0.15, f"{d['spectral_corr']:>9.4f}")
    ecorr_s = color_rgb((d["env_corr"] - 0.85) / 0.15, f"{d['env_corr']:>9.4f}")
    ediff_s = color_rgb(1.0 - (d["env_diff_db"] - 0.5) / 5.5, f"{d['env_diff_db']:>6.2f} dB")
    lag_s = color_rgb(1.0 - abs(d["env_lag_ms"]) / 20.0, f"{d['env_lag_ms']:>+5.1f}ms")
    snr_s = color_rgb(d["snr_db"] / 30.0, f"{d['snr_db']:>5.2f}dB")
    cpu_s = color_rgb(1.0 - (p["avg_cpu_pct"] - 1.5) / 10.0, f"{p['avg_cpu_pct']:>6.2f}%")
    max_s = color_rgb(1.0 - (p["cb_max_ms"] / p["budget_ms"]), f"{p['cb_max_ms']:>6.2f}ms")
    misses = int(p["misses"])
    callbacks = int(p["callbacks"])
    miss_s = color_rgb(1.0 if misses == 0 else 0.0, f"{misses:>4}/{callbacks:<4}")
    print(
        f"{name:<20} "
        f"{lsd_s} "
        f"{scorr_s} "
        f"{ecorr_s} "
        f"{ediff_s} "
        f"{lag_s:>8} "
        f"{snr_s:>8} "
        f"{cpu_s:>8} "
        f"{max_s} "
        f"{miss_s}"
    )
    summary.append({"name": name, "diff": d, "perf": p})

Path("tmp/pitch_bend_summary.json").write_text(json.dumps(summary, indent=2))
PY
