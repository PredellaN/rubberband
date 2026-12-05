# Rubber Band Library — LLM-Optimization Fork

> **Experimental performance fork** of [Rubber Band Library](https://github.com/breakfastquay/rubberband) (`default` branch), developed with LLM assistance.
>
> - **1:1 quality & compatibility**: Targets bit-equivalent / >130 dB SNR fidelity and full API/ABI compatibility with upstream Rubber Band (`R3` and `R3-Short` engines).
> - **Intended use**: Extensive real-world testing (notably with [Mixxx](https://mixxx.org/)) and **full human code review** of every change before any production adoption or upstreaming.

---

## Performance & Audio Quality (`default` vs `upstream/default`)

Measured with `./test_mixxx_sim_all.sh` simulating a real-time Mixxx deck (+8% tempo with keylock, 48 kHz stereo):

| Engine | Buffer | Upstream AvgCPU / RTF | Fork AvgCPU / RTF | Speedup | Upstream p95 / Max | Fork p95 / Max | Misses (Up → Fork) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `r3` | 64 | 12.98% / 7.70x | **3.30% / 30.30x** | **3.93x** | 0.67ms / 16.59ms | **0.17ms / 3.93ms** | 5 → 1 / 105,310 |
| `r3` | 128 | 12.91% / 7.75x | **3.30% / 30.31x** | **3.91x** | 0.68ms / 16.89ms | **0.17ms / 3.92ms** | 1 → 1 / 52,655 |
| `r3` | 256 | 12.81% / 7.80x | **3.43% / 29.18x** | **3.74x** | 1.29ms / 17.20ms | **0.34ms / 4.44ms** | 1 → 0 / 26,327 |
| `r3` | 512 | 12.83% / 7.79x | **3.68% / 27.21x** | **3.49x** | 2.07ms / 17.62ms | **0.68ms / 4.27ms** | 1 → 0 / 13,163 |
| `r3-short` | 64 | 5.06% / 19.76x | **1.20% / 83.25x** | **4.21x** | 0.51ms / 3.85ms | **0.12ms / 0.74ms** | 1 → 0 / 105,278 |
| `r3-short` | 128 | 5.01% / 19.95x | **1.19% / 83.77x** | **4.20x** | 0.51ms / 3.84ms | **0.12ms / 0.73ms** | 1 → 0 / 52,639 |
| `r3-short` | 256 | 5.02% / 19.93x | **1.15% / 87.03x** | **4.37x** | 0.53ms / 3.91ms | **0.12ms / 0.71ms** | 0 → 0 / 26,319 |
| `r3-short` | 512 | 5.00% / 20.00x | **1.17% / 85.27x** | **4.26x** | 1.01ms / 4.26ms | **0.24ms / 0.83ms** | 0 → 0 / 13,159 |

### Audio Fidelity vs `upstream/default`
- **`r3`**: **132.42 dB SNR** | RMS Diff: `-150.87 dBFS` | Max Abs Diff: `-111.63 dBFS`
- **`r3-short`**: **140.74 dB SNR** | RMS Diff: `-159.30 dBFS` | Max Abs Diff: `-134.95 dBFS`

Effective real-life gains in Mixxx are closer to **2x**. Please provide feedback on your experience if you decide to test this!

---

## Key Optimizations in `default`

- **Moving medians (`MovingMedian.h`)**: Transposed SoA history layout and branchless AVX2 cross-bin sorting/selection networks for both 7-tap (`R3-Short`) and 9-tap (`R3`) horizontal filters, plus 10-tap AVX2 sorting network for vertical filtering.
- **Peak picking (`Peak.h`)**: AVX2 peak candidate masking, 16-entry LUT bit-extraction (MSVC/Clang/GCC portable), `p + 1` skip, and small-gap `nearest` unrolling.
- **Phase advance (`PhaseAdvance.h`)**: AVX2 vectorized `princarg` / phase unlocking, `m_prevPeaks` hop reuse, `count == 1` band short-circuit, and branchless `m_greatestChannel` selection.
- **Bin segmentation (`HistogramFilter.h`, `BinSegmenter.h`)**: Compact `uint8_t` classification storage and register-friendly 3-class modal filter fast path.
- **Resampling (`BQResampler.cpp`)**: 4-tap AVX2 stereo reconstruction (`_mm256_permutevar8x32_ps` + FMA/mul-add) and cached parameter lookup.
- **FFT & windowing (`FFT.cpp`, `Window.h`, `R3Stretcher.cpp`)**: Fused `cutShifted` / `cutAndAddCircular` windowing (eliminating separate FFT-shift passes), power-of-2 circular accumulators, fused `v_polar_to_cartesian_scaled`, and optional runtime `libfftw3.so.3` loading on Linux.

All AVX2 and FMA intrinsics are guarded (`#ifdef __AVX2__`, `#if defined(__FMA__) || defined(_MSC_VER)`) with portable C++11 scalar fallbacks for ARM64 and non-AVX2 x86-64 builds.

---

## Building Mixxx with This Fork

### 1. Build and install this Rubber Band fork

Using Meson (recommended; builds shared/static library + `pkg-config` `.pc` file):

```bash
# On x86-64, pass -mavx2 -mfma (or -march=native) to enable the AVX2/FMA fast paths:
meson setup build \
  --prefix="$HOME/.local/rubberband-opt" \
  -Dbuildtype=release \
  -Dc_args="-mavx2 -mfma" \
  -Dcpp_args="-mavx2 -mfma"
ninja -C build
ninja -C build install
```

*(Alternatively, on Linux without Meson, `make -f otherbuilds/Makefile.linux -j$(nproc)` builds `lib/librubberband.a` with `-O3 -ffast-math -mavx2 -mfma`.)*

### 2. Point Mixxx's CMake build to the installed prefix

```bash
cd /path/to/mixxx
export PKG_CONFIG_PATH="$HOME/.local/rubberband-opt/lib/x86_64-linux-gnu/pkgconfig:$HOME/.local/rubberband-opt/lib/pkgconfig:${PKG_CONFIG_PATH:-}"

cmake -B build -S . \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$HOME/.local/rubberband-opt"
cmake --build build -j$(nproc)
```

If Mixxx links against `librubberband.so` dynamically, run Mixxx with:

```bash
LD_LIBRARY_PATH="$HOME/.local/rubberband-opt/lib/x86_64-linux-gnu:$HOME/.local/rubberband-opt/lib:${LD_LIBRARY_PATH:-}" ./build/mixxx
```

*(On Windows with MSVC, enable `/arch:AVX2` in your Rubber Band build if targeting AVX2-capable CPUs. On macOS Apple Silicon, Meson uses the portable scalar C++11 paths and Apple Accelerate/vDSP FFT automatically.)*

---

## Code Review & Testing

- **Inspect the full library diff against upstream**:
  ```bash
  git diff upstream/default..default -- src/
  ```
- **Run the benchmark & audio-fidelity suite** (compares `upstream/default` vs active branch across 64/128/256/512 buffers and generates HTML waveform/SNR diff reports in `tmp/`):
  ```bash
  ./test_mixxx_sim_all.sh /path/to/audio.mp3
  ```
- **CI**: GitHub Actions workflows in `.github/workflows/windows.yml` (Windows MSVC + Meson) and `.github/workflows/macos-ios.yml` (macOS ARM64 Meson + unit tests).

---

## Upstream Attribution & Licence

Rubber Band Library was written by Chris Cannam (`chris.cannam@breakfastquay.com`), published by Particular Programs Ltd t/a Breakfast Quay, Copyright 2007–2024 Particular Programs Ltd.

- Upstream project: https://breakfastquay.com/rubberband/
- Upstream GitHub mirror: https://github.com/breakfastquay/rubberband
- Build documentation: [COMPILING.md](COMPILING.md)

Rubber Band Library is distributed under the **GNU General Public License (GPL v2 or later)**; see [COPYING](COPYING) for details. Commercial licences are available from Particular Programs Ltd. The `.NET` bindings in `dotnet/` are under a BSD-like licence.
