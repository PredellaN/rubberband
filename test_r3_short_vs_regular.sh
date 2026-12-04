#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

INPUT_MP3="${1:-/home/nicolas/Mixxx/Music/Kiz/Crates/25 - Fábio Hustle - Bipolar.mp3}"
TEMPO_MULT="${2:-1.08}" # +8% tempo with keylock by default
TMP_DIR="$SCRIPT_DIR/tmp"
ACTIVE_LABEL="$(git rev-parse --abbrev-ref HEAD 2>/dev/null || echo active)"

if [[ ! -f "$INPUT_MP3" ]]; then
    echo "ERROR: Input file not found: $INPUT_MP3" >&2
    exit 1
fi

mkdir -p "$TMP_DIR"

SAMPLE_RATE=$(ffprobe -v error -select_streams a:0 -show_entries stream=sample_rate -of default=noprint_wrappers=1:nokey=1 "$INPUT_MP3")
CHANNELS=$(ffprobe -v error -select_streams a:0 -show_entries stream=channels -of default=noprint_wrappers=1:nokey=1 "$INPUT_MP3")

INPUT_F32="$TMP_DIR/input.f32"
if [[ ! -f "$INPUT_F32" ]]; then
    ffmpeg -y -v error -i "$INPUT_MP3" -vn -f f32le -acodec pcm_f32le "$INPUT_F32"
fi

echo "=== R3 Regular vs R3 Short Window Quality & Performance ($ACTIVE_LABEL, tempo=${TEMPO_MULT}x, keylock) ==="
echo "Input: $INPUT_MP3 ($SAMPLE_RATE Hz, $CHANNELS ch)"
echo ""

echo "--- Building $ACTIVE_LABEL ---"
make -f otherbuilds/Makefile.linux -j"$(nproc)" >/dev/null
g++ -std=c++11 -O3 -DNDEBUG -ffast-math \
    -I"$SCRIPT_DIR/rubberband" \
    "$SCRIPT_DIR/benchmark/mixxx_sim_bench.cpp" \
    "$SCRIPT_DIR/lib/librubberband.a" \
    -lpthread \
    -o "$TMP_DIR/mixxx_sim_bench_active"

RESULTS=()

for eng in r3 r3-short; do
    for buf in 256 512; do
        if [[ "$buf" -eq 512 ]]; then
            out_wav="$TMP_DIR/out_${eng}.wav"
            line=$("$TMP_DIR/mixxx_sim_bench_active" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "$TEMPO_MULT" "$buf" "$eng" "$out_wav")
        else
            line=$("$TMP_DIR/mixxx_sim_bench_active" "$INPUT_F32" "$SAMPLE_RATE" "$CHANNELS" "$TEMPO_MULT" "$buf" "$eng")
        fi
        echo "level=$eng $line"
        RESULTS+=("level=$eng $line")
    done
done

echo ""
echo "=== Performance Comparison: r3 (regular) vs r3-short ==="
python3 - "${RESULTS[@]}" <<'PY'
import json
import sys
from pathlib import Path

def parse(line):
    parts = dict(kv.split("=", 1) for kv in line.strip().split())
    return {k: (v if k in ("level", "engine") else float(v.rstrip("x"))) for k, v in parts.items()}

rows = [parse(a) for a in sys.argv[1:]]
baseline = {int(r["buf"]): r for r in rows if r["engine"] == "r3"}

print(f"{'Engine':<10} {'Buf':>4} {'Budget':>8} {'AvgCPU':>8} {'RTF':>8} {'Speedup':>8} {'p50':>8} {'p95':>8} {'Max':>8} {'MaxRAM':>9} {'Misses':>10}")
print("-" * 100)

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

perf_json = []
for r in rows:
    buf = int(r["buf"])
    base_cpu = baseline[buf]["avg_cpu_pct"] if buf in baseline else r["avg_cpu_pct"]
    speedup = base_cpu / r["avg_cpu_pct"]
    r_out = dict(r)
    r_out["buf"] = buf
    r_out["callbacks"] = int(r["callbacks"])
    r_out["misses"] = int(r["misses"])
    r_out["speedup"] = speedup
    perf_json.append(r_out)
    cpu_s = color_rgb(1.0 - (r["avg_cpu_pct"] - 1.5) / 10.0, f"{r['avg_cpu_pct']:>6.2f}%")
    spd_s = color_rgb((speedup - 0.8) / 2.2, f"{speedup:>6.2f}x")
    max_s = color_rgb(1.0 - (r["cb_max_ms"] / r["budget_ms"]), f"{r['cb_max_ms']:>6.2f}ms")
    miss_s = color_rgb(1.0 if int(r["misses"]) == 0 else 0.0, f"{int(r['misses']):>4}/{int(r['callbacks'])}")
    print(
        f"{r['engine']:<10} "
        f"{buf:>4} "
        f"{r['budget_ms']:>6.2f}ms "
        f"{cpu_s} "
        f"{r['rtf']:>6.2f}x "
        f"{spd_s} "
        f"{r['cb_p50_ms']:>6.2f}ms "
        f"{r['cb_p95_ms']:>6.2f}ms "
        f"{max_s} "
        f"{r.get('max_rss_mb', 0.0):>6.1f} MB "
        f"{miss_s}"
    )

Path("tmp/perf_r3_window.json").write_text(json.dumps(perf_json, indent=2))
PY

echo ""
echo "=== Generating Audio Quality & Waveform Report (r3 regular vs r3-short) ==="
g++ -std=c++11 -O3 -DNDEBUG "$SCRIPT_DIR/benchmark/audio_diff.cpp" -o "$SCRIPT_DIR/benchmark/audio_diff"
"$SCRIPT_DIR/benchmark/audio_diff" "$TMP_DIR/out_r3.wav" "$TMP_DIR/out_r3-short.wav" > "$TMP_DIR/diff_r3_window.json"
python3 "$SCRIPT_DIR/benchmark/generate_report.py" \
    "$TMP_DIR/quality_report_r3_short_vs_regular.html" \
    "$TMP_DIR/perf_r3_window.json" \
    "$TMP_DIR/diff_r3_window.json"
python3 - <<'PY'
import json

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

d = json.load(open("tmp/diff_r3_window.json"))
lsd_s = color_rgb(1.0 - (d["bark_lsd_db"] - 0.5) / 5.5, f"{d['bark_lsd_db']:.2f} dB")
scorr_s = color_rgb((d["spectral_corr"] - 0.90) / 0.10, f"{d['spectral_corr']:.4f}")
ecorr_s = color_rgb((d["env_corr"] - 0.90) / 0.10, f"{d['env_corr']:.4f}")
ediff_s = color_rgb(1.0 - (d["env_diff_db"] - 0.5) / 5.5, f"{d['env_diff_db']:.2f} dB")
snr_s = color_rgb(d["snr_db"] / 60.0, f"{d['snr_db']:.2f} dB")
rms_s = color_rgb((-d["rms_diff_db"] - 10.0) / 70.0, f"{d['rms_diff_db']:.2f} dBFS")
max_s = color_rgb(-d["max_abs_diff_db"] / 60.0, f"{d['max_abs_diff_db']:.2f} dBFS")
print(f"[r3 vs r3-short] Perceptual: Bark LSD: {lsd_s} | Spectral Corr: {scorr_s} | Env Corr: {ecorr_s} | Env Diff: {ediff_s} (lag {d['env_lag_ms']:+.1f} ms)")
print(f"[r3 vs r3-short] Waveform:   SNR: {snr_s} | RMS Diff: {rms_s} | Max Abs Diff: {max_s}")

print("\nSpectral Band Relative Error (r3 regular vs r3-short):")
for b in d.get("bands", []):
    err_s = color_rgb((-b["rel_err_db"] - 10.0) / 70.0, f"{b['rel_err_db']:>7.2f} dB")
    print(f"  {b['name']:<20} {err_s}")
PY
