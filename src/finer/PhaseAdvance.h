/* -*- c-basic-offset: 4 indent-tabs-mode: nil -*-  vi:set ts=8 sts=4 sw=4: */

/*
    Rubber Band Library
    An audio time-stretching and pitch-shifting library.
    Copyright 2007-2024 Particular Programs Ltd.

    This program is free software; you can redistribute it and/or
    modify it under the terms of the GNU General Public License as
    published by the Free Software Foundation; either version 2 of the
    License, or (at your option) any later version.  See the file
    COPYING included with this distribution for more information.

    Alternatively, if you have a valid commercial licence for the
    Rubber Band Library obtained by agreement with the copyright
    holders, you may redistribute and/or modify it under the terms
    described in that licence.

    If you wish to distribute code using the Rubber Band Library
    under terms other than those of the GNU General Public License,
    you must obtain a valid commercial licence before doing so.
*/

#ifndef RUBBERBAND_PHASE_ADVANCE_H
#define RUBBERBAND_PHASE_ADVANCE_H

#include "Guide.h"

#include "../common/Log.h"
#include "../common/mathmisc.h"
#include "../common/Profiler.h"

#include <cstdint>
#include <cstring>
#include <sstream>
#include <functional>

#ifdef __AVX2__
#include <immintrin.h>
static inline __m256d rb_fmadd_pd(__m256d a, __m256d b, __m256d c) {
#if defined(__FMA__) || defined(_MSC_VER)
    return _mm256_fmadd_pd(a, b, c);
#else
    return _mm256_add_pd(_mm256_mul_pd(a, b), c);
#endif
}
static inline __m256 rb_fmadd_ps(__m256 a, __m256 b, __m256 c) {
#if defined(__FMA__) || defined(_MSC_VER)
    return _mm256_fmadd_ps(a, b, c);
#else
    return _mm256_add_ps(_mm256_mul_ps(a, b), c);
#endif
}
#endif

namespace RubberBand
{

class GuidedPhaseAdvance
{
public:
    struct Parameters {
        int fftSize;
        double sampleRate;
        int channels;
        bool singleWindowMode;
        Parameters(int _fftSize, double _sampleRate, int _channels,
                   bool _singleWindow) :
            fftSize(_fftSize), sampleRate(_sampleRate), channels(_channels),
            singleWindowMode(_singleWindow) { }
    };
    
    GuidedPhaseAdvance(Parameters parameters, Log log) :
        m_parameters(parameters),
        m_log(log),
        m_binCount(parameters.fftSize / 2 + 1),
        m_peakPicker(m_binCount),
        m_reported(false),
        m_havePrevPeaks(false) {
        int ch = m_parameters.channels;
        m_currentPeaks = allocate_and_zero_channels<uint16_t>(ch, m_binCount);
        m_prevPeaks = allocate_and_zero_channels<uint16_t>(ch, m_binCount);
        m_greatestChannel = allocate_and_zero<uint8_t>(m_binCount);
        m_prevInPhase = allocate_and_zero_channels<process_t>(ch, m_binCount);
        m_prevOutPhase = allocate_and_zero_channels<process_t>(ch, m_binCount);
        m_unlocked = allocate_and_zero_channels<process_t>(ch, m_binCount);
        m_peakBase = allocate_and_zero_channels<process_t>(ch, m_binCount);

        for (int c = 0; c < ch; ++c) {
            for (int i = 0; i < m_binCount; ++i) {
                m_prevPeaks[c][i] = i;
            }
        }
    }

    ~GuidedPhaseAdvance() {
        int ch = m_parameters.channels;
        deallocate_channels(m_currentPeaks, ch);
        deallocate_channels(m_prevPeaks, ch);
        deallocate(m_greatestChannel);
        deallocate_channels(m_prevInPhase, ch);
        deallocate_channels(m_prevOutPhase, ch);
        deallocate_channels(m_unlocked, ch);
        deallocate_channels(m_peakBase, ch);
    }

    void reset() {
        int ch = m_parameters.channels;
        v_zero_channels(m_prevPeaks, ch, m_binCount);
        v_zero_channels(m_prevInPhase, ch, m_binCount);
        v_zero_channels(m_prevOutPhase, ch, m_binCount);
        v_zero_channels(m_peakBase, ch, m_binCount);
        m_havePrevPeaks = false;
    }
    
    void advance(process_t *const *outPhase,
                 const process_t *const *mag,
                 const process_t *const *phase,
                 const process_t *const *prevMag,
                 const Guide::Configuration &configuration,
                 const Guide::Guidance *const *guidance,
                 bool usingMidSide,
                 int inhop,
                 int outhop) {

        Profiler profiler("GuidedPhaseAdvance::advance");
        
        int myFftBand = 0;
        int bandi = 0;
        for (const auto &fband : guidance[0]->fftBands) {
            if (fband.fftSize == m_parameters.fftSize) {
                myFftBand = bandi;
                break;
            }
            ++bandi;
        }

        int bs = m_parameters.fftSize / 2 + 1;
        int channels = m_parameters.channels;
        double ratio = double(outhop) / double(inhop);

        int lowest = configuration.fftBandLimits[myFftBand].b0min;
        int highest = configuration.fftBandLimits[myFftBand].b1max;
        
        if (m_log.getDebugLevel() > 0 && !m_reported) {
            m_log.log(1, "PhaseAdvance: for fftSize and bins",
                      m_parameters.fftSize, bs);
            m_log.log(1, "PhaseAdvance: channels", channels);
            m_log.log(1, "PhaseAdvance: widest bin range for this size",
                      lowest, highest);
            m_log.log(1, "PhaseAdvance: widest freq range for this size",
                      configuration.fftBandLimits[myFftBand].f0min,
                      configuration.fftBandLimits[myFftBand].f1max);
            m_log.log(1, "PhaseAdvance: initial inhop and outhop",
                      inhop, outhop);
            m_log.log(1, "PhaseAdvance: initial ratio", ratio);
            m_reported = true;
        }
        
        bool canReusePrevPeaks = m_havePrevPeaks;
        for (int c = 0; c < channels; ++c) {
            if (!canReusePrevPeaks) {
                m_peakPicker.findNearestAndNextPeaks(prevMag[c],
                                                     lowest, highest - lowest + 1,
                                                     1, m_prevPeaks[c],
                                                     nullptr);
            }
        }

        bool allP1Full = true;
        for (int c = 0; c < channels; ++c) {
            uint16_t *const curPeaks = m_currentPeaks[c];
            bool coveredFull = false;
            if (guidance[c]->phaseLockBandCount >= 1 && guidance[c]->phaseLockBands[0].p == 1) {
                const auto &band0 = guidance[c]->phaseLockBands[0];
                int startBin0 = binForFrequency
                    (band0.f0, m_parameters.fftSize, m_parameters.sampleRate);
                int endBin0 = binForFrequency
                    (band0.f1, m_parameters.fftSize, m_parameters.sampleRate);
                if (startBin0 <= lowest && endBin0 >= highest) {
                    coveredFull = true;
                    for (int i = 1; i < guidance[c]->phaseLockBandCount; ++i) {
                        const auto &b = guidance[c]->phaseLockBands[i];
                        int sb = binForFrequency(b.f0, m_parameters.fftSize, m_parameters.sampleRate);
                        int eb = binForFrequency(b.f1, m_parameters.fftSize, m_parameters.sampleRate);
                        if (sb <= highest && eb >= lowest) {
                            coveredFull = false;
                            break;
                        }
                    }
                }
            }
            if (!coveredFull) {
                allP1Full = false;
                for (int i = lowest; i <= highest; ++i) {
                    curPeaks[i] = static_cast<uint16_t>(i);
                }
            }
            for (int i = 0; i < guidance[c]->phaseLockBandCount; ++i) {
                const auto &band = guidance[c]->phaseLockBands[i];
                int startBin = binForFrequency
                    (band.f0, m_parameters.fftSize, m_parameters.sampleRate);
                int endBin = binForFrequency
                    (band.f1, m_parameters.fftSize, m_parameters.sampleRate);
                if (startBin > highest || endBin < lowest) continue;
                if (startBin < lowest) startBin = lowest;
                if (endBin > highest) endBin = highest;
                int count = endBin - startBin + 1;
                if (count < 1) continue;
                if (count == 1) {
                    curPeaks[startBin] = static_cast<uint16_t>(startBin);
                    continue;
                }
                m_peakPicker.findNearestAndNextPeaks(mag[c],
                                                     startBin, count,
                                                     band.p, m_currentPeaks[c],
                                                     nullptr);
            }
        }

        if (channels == 2) {
            const process_t *const m0 = mag[0];
            const process_t *const m1 = mag[1];
            uint8_t *const gc = m_greatestChannel;
            int i = lowest;
#ifdef __AVX2__
            if (sizeof(process_t) == sizeof(double)) {
                static const uint32_t maskToBytes[16] = {
                    0x00000000u, 0x00000001u, 0x00000100u, 0x00000101u,
                    0x00010000u, 0x00010001u, 0x00010100u, 0x00010101u,
                    0x01000000u, 0x01000001u, 0x01000100u, 0x01000101u,
                    0x01010000u, 0x01010001u, 0x01010100u, 0x01010101u
                };
                const double *dm0 = reinterpret_cast<const double *>(m0);
                const double *dm1 = reinterpret_cast<const double *>(m1);
                for (; i + 4 <= highest + 1; i += 4) {
                    __m256d v0 = _mm256_loadu_pd(dm0 + i);
                    __m256d v1 = _mm256_loadu_pd(dm1 + i);
                    int mask = _mm256_movemask_pd(_mm256_cmp_pd(v1, v0, _CMP_GT_OQ));
                    std::memcpy(gc + i, &maskToBytes[mask], 4);
                }
            }
#endif
            for (; i <= highest; ++i) {
                gc[i] = (m1[i] > m0[i]) ? 1 : 0;
            }
        } else if (channels > 2) {
            for (int i = lowest; i <= highest; ++i) {
                int gc = 0;
                float gmag = mag[0][i];
                for (int c = 1; c < channels; ++c) {
                    if (mag[c][i] > gmag) {
                        gmag = mag[c][i];
                        gc = c;
                    }
                }
                m_greatestChannel[i] = gc;
            }
        } else {
            v_zero(m_greatestChannel, bs);
        }

        process_t omegaFactor = 2.0 * M_PI * process_t(inhop) /
            process_t(m_parameters.fftSize);
        for (int c = 0; c < channels; ++c) {
            const process_t *const phIn = phase[c];
            process_t *const prevIn = m_prevInPhase[c];
            const process_t *const prevOut = m_prevOutPhase[c];
            process_t *const unl = m_unlocked[c];
            int i = lowest;
#ifdef __AVX2__
            // Vectorized unlocked phase advance: princarg(x) = (x + pi) - 2*pi*floor((x + pi) / 2*pi) - pi
            if (sizeof(process_t) == sizeof(double)) {
                const __m256d vOmegaFactor = _mm256_set1_pd(double(omegaFactor));
                const __m256d vRatio = _mm256_set1_pd(double(ratio));
                const __m256d vPi = _mm256_set1_pd(3.14159265358979323846);
                const __m256d vTwoPi = _mm256_set1_pd(6.28318530717958647692);
                const __m256d vNegInvTwoPi = _mm256_set1_pd(-0.15915494309189533577);
                const __m256d vStep = _mm256_set_pd(3.0, 2.0, 1.0, 0.0);
                const double *pIn = reinterpret_cast<const double *>(phIn);
                double *pPrevIn = reinterpret_cast<double *>(prevIn);
                const double *pPrevOut = reinterpret_cast<const double *>(prevOut);
                double *pUnl = reinterpret_cast<double *>(unl);
                for (; i + 4 <= highest + 1; i += 4) {
                    __m256d idx = _mm256_add_pd(_mm256_set1_pd(double(i)), vStep);
                    __m256d omega = _mm256_mul_pd(vOmegaFactor, idx);
                    __m256d ph = _mm256_loadu_pd(pIn + i);
                    __m256d expected = _mm256_add_pd(_mm256_loadu_pd(pPrevIn + i), omega);
                    __m256d diff = _mm256_sub_pd(ph, expected);
                    __m256d x = _mm256_add_pd(diff, vPi);
                    __m256d k = _mm256_floor_pd(_mm256_mul_pd(x, vNegInvTwoPi));
                    __m256d err = _mm256_add_pd(rb_fmadd_pd(vTwoPi, k, x), vPi);
                    __m256d adv = _mm256_mul_pd(vRatio, _mm256_add_pd(omega, err));
                    _mm256_storeu_pd(pUnl + i, _mm256_add_pd(_mm256_loadu_pd(pPrevOut + i), adv));
                    _mm256_storeu_pd(pPrevIn + i, ph);
                }
            } else if (sizeof(process_t) == sizeof(float)) {
                const __m256 vOmegaFactor = _mm256_set1_ps(float(omegaFactor));
                const __m256 vRatio = _mm256_set1_ps(float(ratio));
                const __m256 vPi = _mm256_set1_ps(3.14159265358979323846f);
                const __m256 vTwoPi = _mm256_set1_ps(6.28318530717958647692f);
                const __m256 vNegInvTwoPi = _mm256_set1_ps(-0.15915494309189533577f);
                const __m256 vStep = _mm256_set_ps(7.f, 6.f, 5.f, 4.f, 3.f, 2.f, 1.f, 0.f);
                const float *pIn = reinterpret_cast<const float *>(phIn);
                float *pPrevIn = reinterpret_cast<float *>(prevIn);
                const float *pPrevOut = reinterpret_cast<const float *>(prevOut);
                float *pUnl = reinterpret_cast<float *>(unl);
                for (; i + 8 <= highest + 1; i += 8) {
                    __m256 idx = _mm256_add_ps(_mm256_set1_ps(float(i)), vStep);
                    __m256 omega = _mm256_mul_ps(vOmegaFactor, idx);
                    __m256 ph = _mm256_loadu_ps(pIn + i);
                    __m256 expected = _mm256_add_ps(_mm256_loadu_ps(pPrevIn + i), omega);
                    __m256 diff = _mm256_sub_ps(ph, expected);
                    __m256 x = _mm256_add_ps(diff, vPi);
                    __m256 k = _mm256_floor_ps(_mm256_mul_ps(x, vNegInvTwoPi));
                    __m256 err = _mm256_add_ps(rb_fmadd_ps(vTwoPi, k, x), vPi);
                    __m256 adv = _mm256_mul_ps(vRatio, _mm256_add_ps(omega, err));
                    _mm256_storeu_ps(pUnl + i, _mm256_add_ps(_mm256_loadu_ps(pPrevOut + i), adv));
                    _mm256_storeu_ps(pPrevIn + i, ph);
                }
            }
#endif
            for (; i <= highest; ++i) {
                process_t omega = omegaFactor * process_t(i);
                process_t ph = phIn[i];
                process_t expected = prevIn[i] + omega;
                process_t error = princarg(ph - expected);
                process_t advance = ratio * (omega + error);
                unl[i] = prevOut[i] + advance;
                prevIn[i] = ph;
            }
        }

        const process_t binToFreq = process_t(m_parameters.sampleRate) /
            process_t(m_parameters.fftSize);
        const process_t freqToBin = process_t(m_parameters.fftSize) /
            process_t(m_parameters.sampleRate);

        // Preconvert frequency ranges into inclusive [b0, b1] bin bounds once per hop
        // so the inner loop uses integer comparisons instead of per-bin frequencyForBin()
        auto rangeToBins = [&](const Guide::Range &r, int &b0, int &b1) {
            if (!r.present || r.f1 <= r.f0) {
                b0 = 1;
                b1 = 0;
                return;
            }
            int lo = static_cast<int>(std::ceil(r.f0 * freqToBin));
            int hi = static_cast<int>(std::ceil(r.f1 * freqToBin)) - 1;
            if (lo > 0 && process_t(lo - 1) * binToFreq >= r.f0) --lo;
            if (hi + 1 <= highest && process_t(hi + 1) * binToFreq < r.f1) ++hi;
            b0 = std::max(lo, lowest);
            b1 = std::min(hi, highest);
        };

        if (inhop == outhop) {
            const int copyCount = highest - lowest + 1;
            for (int c = 0; c < channels; ++c) {
                v_copy(outPhase[c] + lowest, m_unlocked[c] + lowest, copyCount);
            }
        } else {
            for (int c = 0; c < channels; ++c) {
                const process_t *const unl = m_unlocked[c];
                const process_t *const prevOut = m_prevOutPhase[c];
                const uint16_t *const prevPeaks = m_prevPeaks[c];
                process_t *const pb = m_peakBase[c];
                int i = lowest;
#ifdef __AVX2__
                if (sizeof(process_t) == sizeof(double)) {
                    const double *dUnl = reinterpret_cast<const double *>(unl);
                    const double *dPrevOut = reinterpret_cast<const double *>(prevOut);
                    double *dPb = reinterpret_cast<double *>(pb);
                    for (; i + 4 <= highest + 1; i += 4) {
                        __m128i idx16 = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(prevPeaks + i));
                        __m128i idx32 = _mm_cvtepu16_epi32(idx16);
                        __m256d peakPrev = _mm256_i32gather_pd(dPrevOut, idx32, 8);
                        __m256d vUnl = _mm256_loadu_pd(dUnl + i);
                        __m256d vPrev = _mm256_loadu_pd(dPrevOut + i);
                        _mm256_storeu_pd(dPb + i, _mm256_add_pd(_mm256_sub_pd(vUnl, vPrev), peakPrev));
                    }
                }
#endif
                for (; i <= highest; ++i) {
                    pb[i] = (unl[i] - prevOut[i]) + prevOut[prevPeaks[i]];
                }
            }

            for (int c = 0; c < channels; ++c) {
                const Guide::Guidance *g = guidance[c];
                const process_t *const phIn = phase[c];
                const process_t *const unl = m_unlocked[c];
                process_t *const phOut = outPhase[c];

                int pr0, pr1, k0, k1, prOther0 = 1, prOther1 = 0;
                int hu0, hu1, cl0, cl1;
                rangeToBins(g->phaseReset, pr0, pr1);
                rangeToBins(g->kick, k0, k1);
                if (usingMidSide && channels == 2 && c == 0) {
                    rangeToBins(guidance[1]->phaseReset, prOther0, prOther1);
                }
                rangeToBins(g->highUnlocked, hu0, hu1);
                rangeToBins(g->channelLock, cl0, cl1);

                int clOther0 = 1, clOther1 = 0;
                if (channels == 2 && cl0 <= cl1) {
                    rangeToBins(guidance[1 - c]->channelLock, clOther0, clOther1);
                }

                // Iterate per phase-lock band so beta is constant across each inner loop
                int bandStart = lowest;
                for (int band = 0; band < g->phaseLockBandCount && bandStart <= highest; ++band) {
                    int bandEnd = highest;
                    if (band + 1 < g->phaseLockBandCount) {
                        process_t f1 = g->phaseLockBands[band].f1;
                        int b = static_cast<int>(std::floor(f1 * freqToBin)) + 1;
                        while (b > lowest && process_t(b - 1) * binToFreq > f1) --b;
                        while (b <= highest && process_t(b) * binToFreq <= f1) ++b;
                        bandEnd = std::min(highest, b - 1);
                    }
                    if (bandEnd < bandStart) continue;

                    const process_t beta = process_t(g->phaseLockBands[band].beta);
                    const uint16_t *const curPeaksC = m_currentPeaks[c];
                    const uint16_t *const prevPeaksC = m_prevPeaks[c];
                    const process_t *const pbC = m_peakBase[c];
                    const process_t *const phC = phase[c];
                    const int bCl0 = std::max(bandStart, cl0);
                    const int bCl1 = std::min(bandEnd, cl1);

                    auto lockSpan = [&](int s0, int s1) {
                        int i = s0;
#ifdef __AVX2__
                        if (sizeof(process_t) == sizeof(double)) {
                            const __m256d vBeta = _mm256_set1_pd(double(beta));
                            const double *dPb = reinterpret_cast<const double *>(pbC);
                            const double *dPhC = reinterpret_cast<const double *>(phC);
                            const double *dPhIn = reinterpret_cast<const double *>(phIn);
                            double *dPhOut = reinterpret_cast<double *>(phOut);
                            for (; i + 4 <= s1; i += 4) {
                                __m128i idx16 = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(curPeaksC + i));
                                __m128i idx32 = _mm_cvtepu16_epi32(idx16);
                                __m256d vPb = _mm256_i32gather_pd(dPb, idx32, 8);
                                __m256d vPhPeak = _mm256_i32gather_pd(dPhC, idx32, 8);
                                __m256d vPhIn = _mm256_loadu_pd(dPhIn + i);
                                __m256d res = rb_fmadd_pd(vBeta, _mm256_sub_pd(vPhIn, vPhPeak), vPb);
                                _mm256_storeu_pd(dPhOut + i, res);
                            }
                        }
#endif
                        for (; i < s1; ++i) {
                            const int peak = curPeaksC[i];
                            phOut[i] = pbC[peak] + beta * (phIn[i] - phC[peak]);
                        }
                    };

                    lockSpan(bandStart, std::min(bCl0, bandEnd + 1));
                    for (int i = bCl0; i <= bCl1; ++i) {
                        const int peak = curPeaksC[i];
                        const int other = m_greatestChannel[i];
                        if (other != c) {
                            const bool otherLocked = (channels == 2)
                                ? (i >= clOther0 && i <= clOther1)
                                : inRange(process_t(i) * binToFreq,
                                          guidance[other]->channelLock);
                            if (otherLocked) {
                                const int prevPeak = prevPeaksC[peak];
                                const int otherPeak = m_currentPeaks[other][i];
                                if (m_prevPeaks[other][otherPeak] == prevPeak) {
                                    const process_t peakNew = m_prevOutPhase[other][prevPeak] +
                                        (m_unlocked[other][peak] - m_prevOutPhase[other][peak]);
                                    phOut[i] = peakNew + beta * (phIn[i] - phase[other][peak]);
                                    continue;
                                }
                            }
                        }
                        phOut[i] = pbC[peak] + beta * (phIn[i] - phC[peak]);
                    }
                    lockSpan(std::max(bandStart, bCl1 + 1), bandEnd + 1);
                    bandStart = bandEnd + 1;
                }

                if (hu0 <= hu1) v_copy(phOut + hu0, unl + hu0, hu1 - hu0 + 1);
                if (pr0 <= pr1) v_copy(phOut + pr0, phIn + pr0, pr1 - pr0 + 1);
                if (k0 <= k1)   v_copy(phOut + k0,  phIn + k0,  k1 - k0 + 1);
                if (prOther0 <= prOther1) v_copy(phOut + prOther0, phIn + prOther0, prOther1 - prOther0 + 1);
            }
        }

        // Fused AVX2 princarg(outPhase) + copy to m_prevOutPhase
        for (int c = 0; c < channels; ++c) {
            process_t *const phOut = outPhase[c];
            process_t *const prevOut = m_prevOutPhase[c];
            int i = lowest;
#ifdef __AVX2__
            // Vectorized unlocked phase advance: princarg(x) = (x + pi) - 2*pi*floor((x + pi) / 2*pi) - pi
            if (sizeof(process_t) == sizeof(double)) {
                const __m256d vPi = _mm256_set1_pd(3.14159265358979323846);
                const __m256d vTwoPi = _mm256_set1_pd(6.28318530717958647692);
                const __m256d vNegInvTwoPi = _mm256_set1_pd(-0.15915494309189533577);
                double *pOut = reinterpret_cast<double *>(phOut);
                double *pPrev = reinterpret_cast<double *>(prevOut);
                for (; i + 4 <= highest + 1; i += 4) {
                    __m256d a = _mm256_loadu_pd(pOut + i);
                    __m256d x = _mm256_add_pd(a, vPi);
                    __m256d k = _mm256_floor_pd(_mm256_mul_pd(x, vNegInvTwoPi));
                    __m256d w = _mm256_add_pd(rb_fmadd_pd(vTwoPi, k, x), vPi);
                    _mm256_storeu_pd(pOut + i, w);
                    _mm256_storeu_pd(pPrev + i, w);
                }
            } else if (sizeof(process_t) == sizeof(float)) {
                const __m256 vPi = _mm256_set1_ps(3.14159265358979323846f);
                const __m256 vTwoPi = _mm256_set1_ps(6.28318530717958647692f);
                const __m256 vNegInvTwoPi = _mm256_set1_ps(-0.15915494309189533577f);
                float *pOut = reinterpret_cast<float *>(phOut);
                float *pPrev = reinterpret_cast<float *>(prevOut);
                for (; i + 8 <= highest + 1; i += 8) {
                    __m256 a = _mm256_loadu_ps(pOut + i);
                    __m256 x = _mm256_add_ps(a, vPi);
                    __m256 k = _mm256_floor_ps(_mm256_mul_ps(x, vNegInvTwoPi));
                    __m256 w = _mm256_add_ps(rb_fmadd_ps(vTwoPi, k, x), vPi);
                    _mm256_storeu_ps(pOut + i, w);
                    _mm256_storeu_ps(pPrev + i, w);
                }
            }
#endif
            for (; i <= highest; ++i) {
                process_t w = princarg(phOut[i]);
                phOut[i] = w;
                prevOut[i] = w;
            }
        }

        if (allP1Full) {
            const int peakCopyCount = highest - lowest + 1;
            for (int c = 0; c < channels; ++c) {
                v_copy(m_prevPeaks[c] + lowest, m_currentPeaks[c] + lowest, peakCopyCount);
            }
            m_havePrevPeaks = true;
        } else {
            m_havePrevPeaks = false;
        }
    }

    void setDebugLevel(int debugLevel) {
        m_log.setDebugLevel(debugLevel);
    }
    
protected:
    Parameters m_parameters;
    Log m_log;
    int m_binCount;
    // Compact uint16_t/uint8_t tables halve cache footprint during peak-locked advance
    Peak<process_t, std::greater<process_t>, uint16_t> m_peakPicker;
    uint16_t **m_currentPeaks;
    uint16_t **m_prevPeaks;
    uint8_t *m_greatestChannel;
    process_t **m_prevInPhase;
    process_t **m_prevOutPhase;
    process_t **m_unlocked;
    process_t **m_peakBase;
    bool m_reported;
    bool m_havePrevPeaks;

    bool inRange(process_t f, const Guide::Range &r) {
        return r.present && f >= r.f0 && f < r.f1;
    }

    GuidedPhaseAdvance(const GuidedPhaseAdvance &) =delete;
    GuidedPhaseAdvance &operator=(const GuidedPhaseAdvance &) =delete;
};

}

#endif
