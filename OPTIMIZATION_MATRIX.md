RUBBER BAND R3 OPTIMIZATION & RISK MATRIX
=========================================

1. SEVERITY SCALE (AUDIO DRAWBACKS)
-----------------------------------
  1-2 (Negligible) : Bit-exact or below human hearing threshold (-80 dB noise floor / < 0.01 rad phase error).
  3-4 (Minor)      : Detectable only in A/B headphone tests on isolated test tones or extreme pitch shifts (> +/-25%).
  5-6 (Moderate)   : Noticeable softening of sub-bass punch, subtle phasiness on sustained pads, or slight transient dulling during rapid jogwheel nudges.
  7-9 (Severe)     : Audible metallic ringing, stereo image collapse, or rhythmic smearing; only viable if raw CPU budget is critically constrained.


2. MASTER OPTIMIZATION & RISK MATRIX
------------------------------------
#1  Full float32 SIMD Pipeline + Power-of-2 Ring Buffers
    Speedup: 1.4x - 1.7x | Latency: None | Risk: 1/10
    Drawbacks: Float phase drift over long mixes unless phase accumulators are wrapped to [-pi, pi] every frame (or phase delta wrapping stays in double).

#2  SIMD sincos, Fast atan2, sqrt (no hypot), fast_log2
    Speedup: 1.3x - 1.6x | Latency: None | Risk: 1/10
    Drawbacks: Noise floor rises slightly (~-85 dB vs -140 dB) from polynomial atan2/sincos error (~0.002 rad). Completely masked by music; zero audible impact.

#3  Pitch Ratio Deadband / Hysteresis (delta < 1e-5)
    Speedup: 1.05x - 1.2x | Latency: None | Risk: 1/10
    Drawbacks: Micro-stepped pitch quantization if set too wide. At 1e-5 (~0.017 cents), well below human discrimination (~3-5 cents), while stopping fader jitter from triggering coefficient rebuilds.

#4  Noise-Floor Phase-Lock Bypass (< -65 dB below frame peak)
    Speedup: 1.15x - 1.3x | Latency: None | Risk: 2/10
    Drawbacks: Phase incoherence in quiet reverb tails on extreme dynamic-range tracks if threshold is too aggressive (-50 dB). Safe at -65 to -70 dB for DJ music.

#5  Replace BQResampler with 4-Tap SIMD Farrow Cubic Interpolator
    Speedup: 1.15x - 1.3x | Latency: -0.5 to -1 ms | Risk: 3/10
    Drawbacks: Slight high-frequency rolloff (-0.5 to -1.5 dB above 17 kHz) and minor aliasing on large pitch-ups (+20% to +50%). Virtually transparent within +/-8% to +/-16%.

#6  Bypass Multi-Window Guidance Above 4-5 kHz
    Speedup: 1.2x - 1.4x | Latency: None | Risk: 3/10
    Drawbacks: Slight metallic shimmer on cymbals, hi-hats, and bright synths during large shifts (> +/-15%), since upper bins rely solely on short-window phase locking.

#7  2-Window Mode (OptionWindowShort - Drop Longest Window)
    Speedup: 1.4x - 1.7x | Latency: -35 to -50 ms | Risk: 4/10
    Drawbacks: Sub-bass (< 80 Hz) softening / slight beat-beating on sustained 808s when two bass harmonics fall in the same medium-window main lobe. Tight enough for club music.

#8  Mid/Side (M/S) Shared Peak & Segmentation Map
    Speedup: 1.3x - 1.5x | Latency: None | Risk: 4/10
    Drawbacks: Stereo narrowing or phase pulling on hard-panned elements if Side > Mid (e.g., wide stereo intro where L = -R). Mitigation: fall back to loudest-channel or L/R when Side > Mid.

#9  Sparse Analysis (Amortize Peak + BinSegmenter every 2-3 hops)
    Speedup: 1.2x - 1.35x | Latency: None | Risk: 5/10
    Drawbacks: Sluggish phase-lock tracking during fast pitch sweeps/vibrato, causing brief 5-10 ms "chorusy" warble after a sudden pitch bend.

#10 Asymmetric Analysis/Synthesis Window (Steep Rise, Long Tail)
    Speedup: 1.0x (latency win) | Latency: -15 to -30 ms | Risk: 5/10
    Drawbacks: Pre-echo / transient smearing on sharp attacks if synthesis overlap isn't carefully matched; higher sensitivity to hop-size jitter during rapid pitch modulation.

#11 Collapse to Single STFT Window (N = 1024 or 2048)
    Speedup: 2.2x - 2.8x | Latency: -45 to -70 ms | Risk: 6/10
    Drawbacks: Noticeable low-end phasiness and kick-drum hollowing (< 100 Hz) because a single window cannot simultaneously resolve tight bass frequencies and sharp transients.

#12 Direct Spectral Bin-Shifting (Delete BQResampler Completely)
    Speedup: 1.3x - 1.5x | Latency: -1 to -2 ms | Risk: 8/10
    Drawbacks: Formant/timbral distortion, bin-quantization stepping, and severe transient smearing on non-integer pitch ratios.

#13 Skip Phase Locking Entirely on Side Channel (L - R)
    Speedup: 1.15x - 1.25x | Latency: None | Risk: 9/10
    Drawbacks: Audible stereo hollowing and comb-filtering when summed to mono or played on club systems as Mid and Side phases drift out of alignment.


3. MEMORY & CACHE ARCHITECTURE (ADDITIONAL 1.3x - 1.8x, RISK 0/10)
---------------------------------------------------------------------
Trading RAM for speed and keeping the DSP pipeline inside L1 (32-48 KB) and
L2 (512 KB-2 MB) cache yields an extra 1.3x-1.8x speedup on top of algorithmic
cuts with zero audio quality penalty.

A. Trading RAM for Performance (Precomputation & LUTs)
  - Polyphase / Windowed-Sinc Resampler Tables (1-4 MB):
    Pre-allocate a 2D float32 LUT (e.g., 512 phase offsets x 16 taps) to
    eliminate on-the-fly Kaiser-sinc coefficient rebuilds during pitch bends.
  - Window, OLA & Twiddle Tables per FFT Size (64-256 KB):
    Pre-store analysis windows, synthesis OLA normalization weights, and
    bit-reversal/twiddle factors in 64-byte aligned arrays to remove OLA divisions.
  - L1-Sized Math LUTs (<= 16-32 KB, e.g., 2048 floats = 8 KB):
    Only use atan2/sincos/log2 LUTs if they fit inside L1d cache. Larger LUTs
    cause scattered gather stalls (vgatherdps) and lose to AVX2/NEON ALU
    polynomial approximations.
  - Pre-Allocated Max-Ratio Ring & Scratch Buffers (2-8 MB):
    Allocate worst-case buffers for 0.5x-2.0x stretch/pitch at init so
    setPitchScale() / setTimeRatio() never reallocate or shift memory live.

B. L1 & L2 Cache Optimization
  - Vertical Loop Fusion (Tile by Frequency Band, Not by Stage):
    Instead of running FFT -> Cart2Polar -> Peak -> BinSegmenter -> PhaseAdvance
    across all 0..N/2 bins per pass, process blocks of 64-128 bins (256-512 B
    per array) through Cart2Polar -> NoiseGate -> PhaseAdvance -> Polar2Cart in
    one fused loop so working vectors stay in L1 registers/L1d (< 4 KB).
  - Strict Structure-of-Arrays (SoA), 64-Byte Aligned:
    Replace interleaved std::complex<float> with separate alignas(64) float re[N]
    and im[N] arrays to eliminate SIMD shuffle/de-interleave overhead and cache-line splits.
  - Compress Metadata Arrays (uint8_t / uint16_t):
    Store peak indices (<= 4096) in uint16_t and bin flags in a uint8_t bitmask
    instead of int/double, cutting metadata footprint by 2x-4x.
  - Flatten std::vector Indirection:
    Replace nested std::vector<std::vector<double>> with a single contiguous
    slab (float* slab) indexed by power-of-2 strides to eliminate pointer chasing.
  - Sequential Forward Access:
    Keep bin loops strictly forward-sequential (k = 0..N/2) for hardware stream
    prefetching; fuse or minimize reverse sweeps in BinSegmenter.


4. RECOMMENDED COMBINATIONS
---------------------------
- Target ~4x-5x Speedup (High Fidelity, Risk <= 4):
  Combine #1, #2, #3, #4, #5, #6, #7 (2-window mode + SIMD math + Farrow
  resampler + >5 kHz guidance cutoff) + Section 3 memory/cache optimizations.
  Preserves R3's bass weight and transient punch while halving latency.

- Target ~10x Speedup (Ultra-Low Latency, Risk <= 6):
  Combine #1, #2, #3, #4, #5, #8 (with Side > Mid fallback), #9 (every 2nd hop),
  and #11 (single 2048-sample Kaiser window, keeping per-hop transient phase reset)
  + Section 3 memory/cache optimizations.
  Accepts minor sub-bass softening for ~10x throughput and ~12-23 ms latency.
