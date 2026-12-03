#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

INPUT_MP3="${1:-/home/nicolas/Mixxx/Music/Kiz/Crates/25 - Fábio Hustle - Bipolar.mp3}"
TEMPO_MULT="1.08" # +8% tempo with keylock (pitch unchanged)
TMP_DIR="$SCRIPT_DIR/tmp"
PREFIX="${PREFIX:-$HOME/.local}"

if [[ ! -f "$INPUT_MP3" ]]; then
    echo "ERROR: Input file not found: $INPUT_MP3" >&2
    exit 1
fi

mkdir -p "$TMP_DIR" "$PREFIX/lib" "$PREFIX/include/rubberband"

echo "=== 1. Building & installing librubberband ==="
make -f otherbuilds/Makefile.linux -j"$(nproc)" >/dev/null
cp lib/librubberband.a "$PREFIX/lib/"
cp rubberband/*.h "$PREFIX/include/rubberband/"

g++ -std=c++11 -O3 -DNDEBUG -ffast-math \
    -I"$PREFIX/include/rubberband" \
    benchmark/r3_bench.cpp \
    "$PREFIX/lib/librubberband.a" \
    -lpthread \
    -o benchmark/r3_bench

echo "Installed library to $PREFIX/lib/librubberband.a"

echo "=== 2. Decoding input audio ==="
SAMPLE_RATE=$(ffprobe -v error -select_streams a:0 -show_entries stream=sample_rate -of default=noprint_wrappers=1:nokey=1 "$INPUT_MP3")
CHANNELS=$(ffprobe -v error -select_streams a:0 -show_entries stream=channels -of default=noprint_wrappers=1:nokey=1 "$INPUT_MP3")
DURATION=$(ffprobe -v error -show_entries format=duration -of default=noprint_wrappers=1:nokey=1 "$INPUT_MP3")

INPUT_F32="$TMP_DIR/input.f32"
ffmpeg -y -v error -i "$INPUT_MP3" -vn -f f32le -acodec pcm_f32le "$INPUT_F32"
printf "Input: %s\n" "$INPUT_MP3"
printf "Format: %s Hz, %s ch, %.3f s\n\n" "$SAMPLE_RATE" "$CHANNELS" "$DURATION"

echo "=== 3. Running RubberBand R3 Short Window (+8% tempo, keylock) ==="

run_case() {
    local engine="$1"
    local mode="$2"
    local out_wav="$3"
    "$SCRIPT_DIR/benchmark/r3_bench" \
        "$INPUT_F32" "$out_wav" "$SAMPLE_RATE" "$CHANNELS" "$TEMPO_MULT" "$engine" "$mode"
}

R3_SHORT_OFFLINE=$(run_case r3-short offline "$TMP_DIR/output_r3_short_offline.wav")
R3_SHORT_REALTIME=$(run_case r3-short realtime "$TMP_DIR/output_r3_short_realtime.wav")

echo "$R3_SHORT_OFFLINE"
echo "$R3_SHORT_REALTIME"
echo ""

echo "=== 4. Performance Summary ==="
python3 - "$R3_SHORT_OFFLINE" "$R3_SHORT_REALTIME" <<'PY'
import sys

def parse(line):
    parts = dict(kv.split("=", 1) for kv in line.strip().split())
    return {
        "engine": parts["engine"],
        "mode": parts["mode"],
        "input_s": float(parts["input_s"]),
        "output_s": float(parts["output_s"]),
        "elapsed_s": float(parts["elapsed_s"]),
        "elapsed_ms": float(parts["elapsed_ms"]),
        "rtf": float(parts["rtf"].rstrip("x")),
    }

rows = [parse(arg) for arg in sys.argv[1:]]

print(f"{'Engine':<12} {'Mode':<10} {'Elapsed (s)':>12} {'Elapsed (ms)':>13} {'Speed (RTF)':>12} {'Output (s)':>11}")
print("-" * 74)
for r in rows:
    print(f"{r['engine']:<12} {r['mode']:<10} {r['elapsed_s']:>12.3f} {r['elapsed_ms']:>13.1f} {r['rtf']:>11.2f}x {r['output_s']:>11.3f}")
PY

echo ""
echo "Output WAV files saved in $TMP_DIR/"
