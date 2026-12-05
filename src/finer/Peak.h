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

#ifndef RUBBERBAND_PEAK_H
#define RUBBERBAND_PEAK_H

#include <cstdint>
#include <type_traits>
#include <vector>

#ifdef __AVX2__
#include <immintrin.h>
#endif

namespace RubberBand
{

template <typename T, typename GreaterThan = std::greater<T>, typename IdxT = int>
class Peak
{
public:
    /** Peak picker for array of length n. This allocates on
        construction an internal buffer for temporary values, to be
        used within the peak-picking functions, so that it does not
        have to allocate when used. It does not have persistent state.
    */
    Peak(int n) :
        m_n(n),
        m_locations(n, 0) { }

    /** Find the nearest peak to each bin, and optionally the next
        highest peak above each bin, within an array v, where a peak
        is a value greater than the p nearest neighbours on each
        side. The array must have length n where n is the size passed
        the the constructor.
    */
    void findNearestAndNextPeaks(const T *v,
                                 int p,
                                 IdxT *nearest,
                                 IdxT *next = nullptr)
    {
        findNearestAndNextPeaks(v, 0, m_n, p, nearest, next);
    }

    /** As above but consider only the range of size rangeCount from
        index rangeStart. Write rangeCount results into nearest and
        optionally next, starting to write at index rangeStart - so
        these arrays must have the full length even if rangeCount is
        shorter. Leave the rest of nearest and/or next unmodified.
    */
    void findNearestAndNextPeaks(const T *v,
                                 int rangeStart,
                                 int rangeCount,
                                 int p,
                                 IdxT *nearest,
                                 IdxT *next = nullptr)
    {
        int nPeaks = 0;
        int n = rangeStart + rangeCount;
        GreaterThan greater;

        if (p == 1 && rangeCount >= 2) {
            const T *const R__ vp = v;
            int i = rangeStart;
            if (!greater(vp[i + 1], vp[i])) {
                m_locations[nPeaks++] = static_cast<uint16_t>(i);
                i += 2;
            } else {
                ++i;
            }
#ifdef __AVX2__
            if (std::is_same<GreaterThan, std::greater<T>>::value &&
                sizeof(T) == sizeof(double)) {
                const double *dv = reinterpret_cast<const double *>(vp);
                for (; i + 4 < n; i += 4) {
                    __m256d cur  = _mm256_loadu_pd(dv + i);
                    __m256d prev = _mm256_loadu_pd(dv + i - 1);
                    __m256d nextv = _mm256_loadu_pd(dv + i + 1);
                    __m256d gtPrev = _mm256_cmp_pd(cur, prev, _CMP_GT_OQ);
                    __m256d geNext = _mm256_cmp_pd(cur, nextv, _CMP_GE_OQ);
                    static const uint8_t firstBit[16] = {0, 0, 1, 0, 2, 0, 1, 0, 3, 0, 1, 0, 2, 0, 1, 0};
                    static const uint8_t lastBit[16]  = {0, 0, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3};
                    static const uint8_t popCount[16] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4};
                    int mask = _mm256_movemask_pd(_mm256_and_pd(gtPrev, geNext));
                    // Adjacent bins cannot both be p=1 peaks, so popcount(mask) is 0, 1, or 2
                    if (mask) {
                        m_locations[nPeaks] = static_cast<uint16_t>(i + firstBit[mask]);
                        m_locations[nPeaks + 1] = static_cast<uint16_t>(i + lastBit[mask]);
                        nPeaks += popCount[mask];
                    }
                }
            }
#endif
            while (i + 1 < n) {
                if (greater(vp[i], vp[i - 1]) && !greater(vp[i + 1], vp[i])) {
                    m_locations[nPeaks++] = static_cast<uint16_t>(i);
                    i += 2;
                } else {
                    ++i;
                }
            }
            if (i < n && greater(vp[i], vp[i - 1])) {
                m_locations[nPeaks++] = static_cast<uint16_t>(i);
            }
        } else if (rangeCount >= 1) {
            int i = rangeStart;
            // Handle i == rangeStart separately so AVX2 loop can safely load v[i - 1]
            {
                T x = v[i];
                bool good = true;
                int kMax = std::min(n - 1, i + p);
                for (int k = i + 1; k <= kMax; ++k) {
                    if (greater(v[k], x)) {
                        good = false;
                        break;
                    }
                }
                if (good) {
                    m_locations[nPeaks++] = static_cast<uint16_t>(i);
                    i += p + 1;
                } else {
                    ++i;
                }
            }
#ifdef __AVX2__
            if (std::is_same<GreaterThan, std::greater<T>>::value &&
                sizeof(T) == sizeof(double)) {
                const double *dv = reinterpret_cast<const double *>(v);
                while (i + 4 < n) {
                    __m256d cur = _mm256_loadu_pd(dv + i);
                    __m256d prev = _mm256_loadu_pd(dv + i - 1);
                    __m256d nextv = _mm256_loadu_pd(dv + i + 1);
                    __m256d gtPrev = _mm256_cmp_pd(cur, prev, _CMP_GT_OQ);
                    __m256d geNext = _mm256_cmp_pd(cur, nextv, _CMP_GE_OQ);
                    static const uint8_t firstBit[16] = {0, 0, 1, 0, 2, 0, 1, 0, 3, 0, 1, 0, 2, 0, 1, 0};
                    int mask = _mm256_movemask_pd(_mm256_and_pd(gtPrev, geNext));
                    bool jumped = false;
                    while (mask) {
                        int bit = firstBit[mask];
                        int cand = i + bit;
                        double x = dv[cand];
                        bool good = true;
                        // Immediate neighbors (cand - 1, cand + 1) were already verified by the AVX2 mask
                        int kMin = std::max(rangeStart, cand - p);
                        int kMax = std::min(n - 1, cand + p);
                        for (int k = kMin; k < cand - 1; ++k) {
                            if (!(x > dv[k])) {
                                good = false;
                                break;
                            }
                        }
                        if (good) {
                            for (int k = cand + 2; k <= kMax; ++k) {
                                if (dv[k] > x) {
                                    good = false;
                                    break;
                                }
                            }
                        }
                        if (good) {
                            m_locations[nPeaks++] = static_cast<uint16_t>(cand);
                            i = cand + p + 1;
                            jumped = true;
                            break;
                        }
                        mask &= mask - 1;
                    }
                    if (!jumped) {
                        i += 4;
                    }
                }
            }
#endif
            while (i < n) {
                T x = v[i];
                if ((i > rangeStart && !greater(x, v[i - 1])) ||
                    (i + 1 < n && greater(v[i + 1], x))) {
                    ++i;
                    continue;
                }
                bool good = true;
                for (int k = i - p; k <= i + p; ++k) {
                    if (k < rangeStart || k == i) continue;
                    if (k >= n) break;
                    if (k < i && !greater(x, v[k])) {
                        good = false;
                        break;
                    }
                    if (k > i && greater(v[k], x)) {
                        good = false;
                        break;
                    }
                }
                if (good) {
                    m_locations[nPeaks++] = static_cast<uint16_t>(i);
                    i += p + 1; // No other peak can exist within [i+1 .. i+p]
                } else {
                    ++i;
                }
            }
        }

        if (!next && nearest) {
            if (nPeaks == 0) {
                for (int i = rangeStart; i < n; ++i) {
                    nearest[i] = static_cast<IdxT>(i);
                }
            } else {
                const uint16_t p0 = m_locations[0];
                for (int i = rangeStart; i <= p0; ++i) {
                    nearest[i] = static_cast<IdxT>(p0);
                }
                for (int k = 1; k < nPeaks; ++k) {
                    const uint16_t left = m_locations[k - 1];
                    const uint16_t right = m_locations[k];
                    const int d = int(right) - int(left);
                    if (d == 2) {
                        nearest[left + 1] = static_cast<IdxT>(right);
                        nearest[left + 2] = static_cast<IdxT>(right);
                    } else if (d == 3) {
                        nearest[left + 1] = static_cast<IdxT>(left);
                        nearest[left + 2] = static_cast<IdxT>(right);
                        nearest[left + 3] = static_cast<IdxT>(right);
                    } else if (d == 4) {
                        nearest[left + 1] = static_cast<IdxT>(left);
                        nearest[left + 2] = static_cast<IdxT>(right);
                        nearest[left + 3] = static_cast<IdxT>(right);
                        nearest[left + 4] = static_cast<IdxT>(right);
                    } else {
                        const int leftEnd = (int(left) + int(right) - 1) >> 1;
                        for (int i = left + 1; i <= leftEnd; ++i) {
                            nearest[i] = static_cast<IdxT>(left);
                        }
                        for (int i = leftEnd + 1; i <= right; ++i) {
                            nearest[i] = static_cast<IdxT>(right);
                        }
                    }
                }
                const uint16_t pLast = m_locations[nPeaks - 1];
                for (int i = pLast + 1; i < n; ++i) {
                    nearest[i] = static_cast<IdxT>(pLast);
                }
            }
            return;
        }

        int pp = rangeStart - 1;
        for (int i = rangeStart, j = 0; i < n; ++i) {
            int np = i;
            if (j < nPeaks) {
                np = m_locations[j];
            } else if (nPeaks > 0) {
                np = m_locations[nPeaks-1];
            }
            if (next) {
                if (pp == i || j >= nPeaks) {
                    next[i] = i;
                } else {
                    next[i] = np;
                }
            }
            if (nearest) {
                if (j == 0) {
                    nearest[i] = np;
                } else {
                    if (np - i <= i - pp) {
                        nearest[i] = np;
                    } else {
                        nearest[i] = pp;
                    }
                }
            }
            while (j < nPeaks && m_locations[j] <= i) {
                pp = np;
                ++j;
            }
        }
    }

protected:
    int m_n;
    // uint16_t halves cache footprint (FFT bin counts fit in 16 bits)
    std::vector<uint16_t> m_locations;
};


}

#endif
