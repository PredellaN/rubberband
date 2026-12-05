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

#ifndef RUBBERBAND_MOVING_MEDIAN_H
#define RUBBERBAND_MOVING_MEDIAN_H

#include "SampleFilter.h"
#include "FixedVector.h"
#include "Allocators.h"
#include "SingleThreadRingBuffer.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <vector>

#ifdef __AVX2__
#include <immintrin.h>
#endif

namespace RubberBand
{

/**
 * A median or modal filter implemented using sorting, for continuous
 * values. Pushing a value updates the sorted record, after which you
 * can get() the median.  You can call drop() to drop the oldest value
 * without pushing a new one, for example to drain the filter at the
 * tail of the sequence.
 */
template <typename T>
class MovingMedian : public SampleFilter<T>
{
    static constexpr float fifty = 50.f;
    
public:
    MovingMedian(int filterLength, float percentile = fifty) :
        m_buffer(filterLength),
        m_sortspace(filterLength, {}),
        m_fill(0),
        m_percentile(percentile)
    { }

    ~MovingMedian() { }

    MovingMedian(const MovingMedian &) =default;
    MovingMedian &operator=(const MovingMedian &) =default;

    int getSize() const {
        return m_buffer.getSize();
    }

    void setPercentile(float p) {
        m_percentile = p;
    }
    
    void push(T value) {
        if (value != value) {
            std::cerr << "WARNING: MovingMedian: NaN encountered" << std::endl;
            value = T();
        }
        if (m_fill == getSize()) {
            T toDrop = m_buffer.readOne();
            dropAndPut(toDrop, value);
        } else {
            put(value);
        }
        m_buffer.writeOne(value);
    }

    void drop() {
        if (m_fill > 0) {
            T toDrop = m_buffer.readOne();
            drop(toDrop);
        }
    }
    
    /** Return the median of the values in the filter currently. If
     *  the median lies between two values, return the first of them.
     */
    T get() const {
        int n = m_fill - 1;
        if (m_percentile == fifty) { // exact default value
            return m_sortspace[n / 2];
        } else {
            int index = int(floorf(float(n) * m_percentile / 100.f));
            if (index >= m_fill) index = m_fill - 1;
            return m_sortspace[index];
        }
    }

    void reset() {
        m_buffer.reset();
	v_zero(m_sortspace.data(), m_sortspace.size());
        m_fill = 0;
    }

    // Convenience function that applies a given filter to an array
    // in-place. Array has length n. Modifies both the filter and the
    // array.
    //
    static void filter(MovingMedian<T> &f, T *v, int n) {
        int flen = f.getSize();
        // Fast path for the 10-tap 50%-percentile vertical median used by BinClassifier:
        // uses a branchless 10-element sorting network (selecting index 4) and AVX2 SIMD
        if (flen == 10 && f.m_percentile == fifty && n >= 16) {
            std::vector<T> orig(v, v + n);
            const T *const R__ s = orig.data();

            // Head (0..3) via scalar push
            f.reset();
            for (int j = 0; j < 9; ++j) {
                f.push(s[j]);
                if (j >= 5) {
                    v[j - 5] = f.get();
                }
            }

            // Interior (4 .. n-6): branchless 10-element sorting network (sorted[4])
            int i = 4;
            const int endInterior = n - 5;
#ifdef __AVX2__
            if (sizeof(T) == sizeof(double)) {
                const double *ds = reinterpret_cast<const double *>(s);
                double *dv = reinterpret_cast<double *>(v);
                auto cs = [](__m256d &a, __m256d &b) {
                    __m256d lo = _mm256_min_pd(a, b);
                    __m256d hi = _mm256_max_pd(a, b);
                    a = lo; b = hi;
                };
                for (; i + 4 <= endInterior; i += 4) {
                    __m256d x0 = _mm256_loadu_pd(ds + i - 4);
                    __m256d x1 = _mm256_loadu_pd(ds + i - 3);
                    __m256d x2 = _mm256_loadu_pd(ds + i - 2);
                    __m256d x3 = _mm256_loadu_pd(ds + i - 1);
                    __m256d x4 = _mm256_loadu_pd(ds + i);
                    __m256d x5 = _mm256_loadu_pd(ds + i + 1);
                    __m256d x6 = _mm256_loadu_pd(ds + i + 2);
                    __m256d x7 = _mm256_loadu_pd(ds + i + 3);
                    __m256d x8 = _mm256_loadu_pd(ds + i + 4);
                    __m256d x9 = _mm256_loadu_pd(ds + i + 5);
                    cs(x4,x9); cs(x3,x8); cs(x2,x7); cs(x1,x6); cs(x0,x5);
                    cs(x1,x4); cs(x6,x9); cs(x0,x3); cs(x5,x8);
                    cs(x0,x2); cs(x3,x6); cs(x7,x9);
                    cs(x0,x1); cs(x2,x4); cs(x5,x7); cs(x8,x9);
                    cs(x1,x2); cs(x4,x6); cs(x7,x8); cs(x3,x5);
                    cs(x2,x5); cs(x6,x8); cs(x1,x3); cs(x4,x7);
                    cs(x2,x3); cs(x6,x7); cs(x4,x5);
                    cs(x3,x4);
                    _mm256_storeu_pd(dv + i, x4);
                }
            } else if (sizeof(T) == sizeof(float)) {
                const float *fs = reinterpret_cast<const float *>(s);
                float *fv = reinterpret_cast<float *>(v);
                auto cs = [](__m256 &a, __m256 &b) {
                    __m256 lo = _mm256_min_ps(a, b);
                    __m256 hi = _mm256_max_ps(a, b);
                    a = lo; b = hi;
                };
                for (; i + 8 <= endInterior; i += 8) {
                    __m256 x0 = _mm256_loadu_ps(fs + i - 4);
                    __m256 x1 = _mm256_loadu_ps(fs + i - 3);
                    __m256 x2 = _mm256_loadu_ps(fs + i - 2);
                    __m256 x3 = _mm256_loadu_ps(fs + i - 1);
                    __m256 x4 = _mm256_loadu_ps(fs + i);
                    __m256 x5 = _mm256_loadu_ps(fs + i + 1);
                    __m256 x6 = _mm256_loadu_ps(fs + i + 2);
                    __m256 x7 = _mm256_loadu_ps(fs + i + 3);
                    __m256 x8 = _mm256_loadu_ps(fs + i + 4);
                    __m256 x9 = _mm256_loadu_ps(fs + i + 5);
                    cs(x4,x9); cs(x3,x8); cs(x2,x7); cs(x1,x6); cs(x0,x5);
                    cs(x1,x4); cs(x6,x9); cs(x0,x3); cs(x5,x8);
                    cs(x0,x2); cs(x3,x6); cs(x7,x9);
                    cs(x0,x1); cs(x2,x4); cs(x5,x7); cs(x8,x9);
                    cs(x1,x2); cs(x4,x6); cs(x7,x8); cs(x3,x5);
                    cs(x2,x5); cs(x6,x8); cs(x1,x3); cs(x4,x7);
                    cs(x2,x3); cs(x6,x7); cs(x4,x5);
                    cs(x3,x4);
                    _mm256_storeu_ps(fv + i, x4);
                }
            }
#endif
            auto cswap = [](T &a, T &b) {
                if (a > b) { T t = a; a = b; b = t; }
            };
            for (; i < endInterior; ++i) {
                T x0 = s[i-4], x1 = s[i-3], x2 = s[i-2], x3 = s[i-1], x4 = s[i];
                T x5 = s[i+1], x6 = s[i+2], x7 = s[i+3], x8 = s[i+4], x9 = s[i+5];
                cswap(x4,x9); cswap(x3,x8); cswap(x2,x7); cswap(x1,x6); cswap(x0,x5);
                cswap(x1,x4); cswap(x6,x9); cswap(x0,x3); cswap(x5,x8);
                cswap(x0,x2); cswap(x3,x6); cswap(x7,x9);
                cswap(x0,x1); cswap(x2,x4); cswap(x5,x7); cswap(x8,x9);
                cswap(x1,x2); cswap(x4,x6); cswap(x7,x8); cswap(x3,x5);
                cswap(x2,x5); cswap(x6,x8); cswap(x1,x3); cswap(x4,x7);
                cswap(x2,x3); cswap(x6,x7); cswap(x4,x5);
                cswap(x3,x4);
                v[i] = x4;
            }

            // Tail (n-5 .. n-1)
            f.reset();
            for (int k = n - 10; k < n; ++k) {
                f.push(s[k]);
            }
            for (int t = n - 5; t < n; ++t) {
                f.drop();
                v[t] = f.get();
            }
            return;
        }

        f.reset();
        int i = -(flen / 2);
        int j = 0;
        while (i != n) {
            if (j < n) {
                f.push(v[j]);
            } else if (j >= flen) {
                f.drop();
            }
            if (i >= 0) {
                v[i] = f.get();
            }
            ++i;
            ++j;
        }
    }

    // As above but with a vector argument
    //
    static void filter(MovingMedian<T> &mm, std::vector<T> &v) {
        filter(mm, v.data(), v.size());
    }
    
private:
    SingleThreadRingBuffer<T> m_buffer;
    std::vector<T> m_sortspace;
    int m_fill;
    float m_percentile;

    void dropAndPut(const T &toDrop, const T &toPut) {
	// precondition: sorted contains getSize values, one of which is toDrop
	// postcondition: sorted contains getSize values, one of which is toPut
        // (and one instance of toDrop has been removed)

        // This implementation was timed for rather short filters (no
        // longer than maybe 16 items). Two binary searches plus a
        // memmove should be faster for longer ones.
        
        const int n = m_fill;
        T *sorted = m_sortspace.data();
        int dropIx;
        if (toDrop <= *sorted) {
            // this is quite a common short-circuit in situations
            // where many values can be (the equivalent of) 0
            dropIx = 0;
        } else {
            dropIx = std::lower_bound(sorted, sorted + n, toDrop) - sorted;
        }
        if (toPut > toDrop) {
            int i = dropIx;
            while (i+1 < n) {
                if (sorted[i+1] > toPut) {
                    break;
                }
                sorted[i] = sorted[i+1];
                ++i;
            }
            sorted[i] = toPut;
        } else if (toPut < toDrop) {
            int i = dropIx;
            while (true) {
                if (--i < 0 || sorted[i] < toPut) {
                    break;
                }
                sorted[i+1] = sorted[i];
            }
            sorted[i+1] = toPut;
        }
    }

    void put(const T &toPut) {
	// precondition: sorted contains m_fill values, m_fill < m_length,
	// packed at the start
	// postcondition: m_fill is incremented, sorted contains m_fill values,
        // packed at the start, one of which is toPut
        int n = m_fill;
        T *sorted = m_sortspace.data();
        int putIx = std::lower_bound(sorted, sorted + n, toPut) - sorted;
        if (putIx < n) {
            v_move(sorted + putIx + 1, sorted + putIx, n - putIx);
        }
        sorted[putIx] = toPut;
        ++m_fill;
    }

    void drop(const T &toDrop) {
	// precondition: sorted contains m_fill values, m_fill > 0, <= m_length,
	// packed at the start, one of which is toDrop
	// postcondition: m_fill decremented, sorted contains m_fill values,
        // packed at the start, none of which is toDrop
        int n = m_fill;
        T *sorted = m_sortspace.data();
        int dropIx = std::lower_bound(sorted, sorted + n, toDrop) - sorted;
        if (dropIx < n - 1) {
            v_move(sorted + dropIx, sorted + dropIx + 1, n - dropIx - 1);
        }
        --m_fill;
    }

};

template <typename T>
class MovingMedianStack
{
public:
    MovingMedianStack(int nfilters, int size) :
        m_nfilters(nfilters),
        m_size(size),
        m_ring(static_cast<size_t>(nfilters) * size, T(0)),
        m_sort(static_cast<size_t>(nfilters) * size, T(0)),
        m_fill(nfilters, 0),
        m_ringPos(nfilters, 0),
        m_transRing((size == 7 || size == 9) ? static_cast<size_t>(nfilters) * size : 0, T(0)),
        m_batchFill(0),
        m_batchPos(0)
    {
    }

    ~MovingMedianStack() {
    }

    int getSize() const {
        return m_size;
    }

    void push(int filter, T value) {
        const size_t base = static_cast<size_t>(filter) * m_size;
        T *const ring = m_ring.data() + base;
        T *const sorted = m_sort.data() + base;
        int n = m_fill[filter];
        int pos = m_ringPos[filter];

        if (n == m_size) {
            T toDrop = ring[pos];
            ring[pos] = value;
            pos = (pos + 1 == m_size) ? 0 : pos + 1;
            m_ringPos[filter] = static_cast<uint16_t>(pos);

            if (value == toDrop) {
                return;
            }
            int dropIx = (toDrop <= *sorted)
                ? 0
                : static_cast<int>(std::lower_bound(sorted, sorted + n, toDrop) - sorted);
            if (value > toDrop) {
                int i = dropIx;
                while (i + 1 < n && sorted[i + 1] <= value) {
                    sorted[i] = sorted[i + 1];
                    ++i;
                }
                sorted[i] = value;
            } else {
                int i = dropIx;
                while (i > 0 && sorted[i - 1] >= value) {
                    sorted[i] = sorted[i - 1];
                    --i;
                }
                sorted[i] = value;
            }
        } else {
            ring[pos] = value;
            pos = (pos + 1 == m_size) ? 0 : pos + 1;
            m_ringPos[filter] = static_cast<uint16_t>(pos);

            int putIx = static_cast<int>(std::lower_bound(sorted, sorted + n, value) - sorted);
            for (int i = n; i > putIx; --i) {
                sorted[i] = sorted[i - 1];
            }
            sorted[putIx] = value;
            m_fill[filter] = static_cast<uint16_t>(n + 1);
        }
    }

    T get(int filter) const {
        int n = m_fill[filter];
        if (n == 0) return T(0);
        return m_sort[static_cast<size_t>(filter) * m_size + (n >> 1)];
    }

    void pushAndGetAll(const T *const R__ in, T *const R__ out, int count) {
        // Fast path for 7-tap and 9-tap stacks: store history in transposed [slot][filter]
        // layout so median7All/median9All can vectorize across adjacent frequency bins with AVX2
        if ((m_size == 7 || m_size == 9) && count <= m_nfilters) {
            T *const R__ slot = m_transRing.data() + static_cast<size_t>(m_batchPos) * m_nfilters;
            for (int i = 0; i < count; ++i) {
                slot[i] = in[i];
            }
            m_batchPos = (m_batchPos + 1 == m_size) ? 0 : m_batchPos + 1;
            if (m_batchFill < m_size) {
                ++m_batchFill;
                for (int i = 0; i < count; ++i) {
                    push(i, in[i]);
                    out[i] = get(i);
                }
                return;
            }
            if (m_size == 7) {
                median7All(out, count);
            } else {
                median9All(out, count);
            }
            return;
        }
        for (int i = 0; i < count; ++i) {
            push(i, in[i]);
            out[i] = get(i);
        }
    }

    void reset() {
        std::fill(m_ring.begin(), m_ring.end(), T(0));
        std::fill(m_sort.begin(), m_sort.end(), T(0));
        std::fill(m_fill.begin(), m_fill.end(), 0);
        std::fill(m_ringPos.begin(), m_ringPos.end(), 0);
        if (!m_transRing.empty()) {
            std::fill(m_transRing.begin(), m_transRing.end(), T(0));
        }
        m_batchFill = 0;
        m_batchPos = 0;
    }

private:
    static inline void cswap(T &a, T &b) {
        if (a > b) {
            T t = a; a = b; b = t;
        }
    }

    static inline T median7Scalar(T v0, T v1, T v2, T v3, T v4, T v5, T v6) {
        cswap(v1, v2); cswap(v3, v4); cswap(v5, v6);
        cswap(v0, v2); cswap(v3, v5); cswap(v4, v6);
        cswap(v0, v1); cswap(v4, v5); cswap(v2, v6);
        cswap(v0, v4); cswap(v1, v5);
        cswap(v0, v3); cswap(v2, v5);
        cswap(v1, v3); cswap(v2, v4);
        cswap(v2, v3);
        return v3;
    }

    void median7All(T *const R__ out, int count) const {
        const T *const R__ r0 = m_transRing.data();
        const T *const R__ r1 = r0 + m_nfilters;
        const T *const R__ r2 = r1 + m_nfilters;
        const T *const R__ r3 = r2 + m_nfilters;
        const T *const R__ r4 = r3 + m_nfilters;
        const T *const R__ r5 = r4 + m_nfilters;
        const T *const R__ r6 = r5 + m_nfilters;
        int i = 0;
#ifdef __AVX2__
        if (sizeof(T) == sizeof(double)) {
            const double *d0 = reinterpret_cast<const double *>(r0);
            const double *d1 = reinterpret_cast<const double *>(r1);
            const double *d2 = reinterpret_cast<const double *>(r2);
            const double *d3 = reinterpret_cast<const double *>(r3);
            const double *d4 = reinterpret_cast<const double *>(r4);
            const double *d5 = reinterpret_cast<const double *>(r5);
            const double *d6 = reinterpret_cast<const double *>(r6);
            double *dout = reinterpret_cast<double *>(out);
            auto cswapPd = [](__m256d &a, __m256d &b) {
                __m256d lo = _mm256_min_pd(a, b);
                __m256d hi = _mm256_max_pd(a, b);
                a = lo; b = hi;
            };
            for (; i + 4 <= count; i += 4) {
                __m256d v0 = _mm256_loadu_pd(d0 + i);
                __m256d v1 = _mm256_loadu_pd(d1 + i);
                __m256d v2 = _mm256_loadu_pd(d2 + i);
                __m256d v3 = _mm256_loadu_pd(d3 + i);
                __m256d v4 = _mm256_loadu_pd(d4 + i);
                __m256d v5 = _mm256_loadu_pd(d5 + i);
                __m256d v6 = _mm256_loadu_pd(d6 + i);
                cswapPd(v1, v2); cswapPd(v3, v4); cswapPd(v5, v6);
                cswapPd(v0, v2); cswapPd(v3, v5); cswapPd(v4, v6);
                cswapPd(v0, v1); cswapPd(v4, v5); cswapPd(v2, v6);
                cswapPd(v0, v4); cswapPd(v1, v5);
                cswapPd(v0, v3); cswapPd(v2, v5);
                cswapPd(v1, v3); cswapPd(v2, v4);
                cswapPd(v2, v3);
                _mm256_storeu_pd(dout + i, v3);
            }
        } else if (sizeof(T) == sizeof(float)) {
            const float *f0 = reinterpret_cast<const float *>(r0);
            const float *f1 = reinterpret_cast<const float *>(r1);
            const float *f2 = reinterpret_cast<const float *>(r2);
            const float *f3 = reinterpret_cast<const float *>(r3);
            const float *f4 = reinterpret_cast<const float *>(r4);
            const float *f5 = reinterpret_cast<const float *>(r5);
            const float *f6 = reinterpret_cast<const float *>(r6);
            float *fout = reinterpret_cast<float *>(out);
            auto cswapPs = [](__m256 &a, __m256 &b) {
                __m256 lo = _mm256_min_ps(a, b);
                __m256 hi = _mm256_max_ps(a, b);
                a = lo; b = hi;
            };
            for (; i + 8 <= count; i += 8) {
                __m256 v0 = _mm256_loadu_ps(f0 + i);
                __m256 v1 = _mm256_loadu_ps(f1 + i);
                __m256 v2 = _mm256_loadu_ps(f2 + i);
                __m256 v3 = _mm256_loadu_ps(f3 + i);
                __m256 v4 = _mm256_loadu_ps(f4 + i);
                __m256 v5 = _mm256_loadu_ps(f5 + i);
                __m256 v6 = _mm256_loadu_ps(f6 + i);
                cswapPs(v1, v2); cswapPs(v3, v4); cswapPs(v5, v6);
                cswapPs(v0, v2); cswapPs(v3, v5); cswapPs(v4, v6);
                cswapPs(v0, v1); cswapPs(v4, v5); cswapPs(v2, v6);
                cswapPs(v0, v4); cswapPs(v1, v5);
                cswapPs(v0, v3); cswapPs(v2, v5);
                cswapPs(v1, v3); cswapPs(v2, v4);
                cswapPs(v2, v3);
                _mm256_storeu_ps(fout + i, v3);
            }
        }
#endif
        for (; i < count; ++i) {
            out[i] = median7Scalar(r0[i], r1[i], r2[i], r3[i], r4[i], r5[i], r6[i]);
        }
    }

    static inline T median9Scalar(T v0, T v1, T v2, T v3, T v4, T v5, T v6, T v7, T v8) {
        cswap(v1, v2); cswap(v4, v5); cswap(v7, v8);
        cswap(v0, v1); cswap(v3, v4); cswap(v6, v7);
        cswap(v1, v2); cswap(v4, v5); cswap(v7, v8);
        cswap(v0, v3); cswap(v3, v6);
        cswap(v5, v8); cswap(v2, v5);
        cswap(v1, v4); cswap(v4, v7); cswap(v1, v4);
        cswap(v2, v4); cswap(v4, v6); cswap(v2, v4);
        return v4;
    }

    void median9All(T *const R__ out, int count) const {
        const T *const R__ r0 = m_transRing.data();
        const T *const R__ r1 = r0 + m_nfilters;
        const T *const R__ r2 = r1 + m_nfilters;
        const T *const R__ r3 = r2 + m_nfilters;
        const T *const R__ r4 = r3 + m_nfilters;
        const T *const R__ r5 = r4 + m_nfilters;
        const T *const R__ r6 = r5 + m_nfilters;
        const T *const R__ r7 = r6 + m_nfilters;
        const T *const R__ r8 = r7 + m_nfilters;
        int i = 0;
#ifdef __AVX2__
        if (sizeof(T) == sizeof(double)) {
            const double *d0 = reinterpret_cast<const double *>(r0);
            const double *d1 = reinterpret_cast<const double *>(r1);
            const double *d2 = reinterpret_cast<const double *>(r2);
            const double *d3 = reinterpret_cast<const double *>(r3);
            const double *d4 = reinterpret_cast<const double *>(r4);
            const double *d5 = reinterpret_cast<const double *>(r5);
            const double *d6 = reinterpret_cast<const double *>(r6);
            const double *d7 = reinterpret_cast<const double *>(r7);
            const double *d8 = reinterpret_cast<const double *>(r8);
            double *dout = reinterpret_cast<double *>(out);
            auto cswapPd = [](__m256d &a, __m256d &b) {
                __m256d lo = _mm256_min_pd(a, b);
                __m256d hi = _mm256_max_pd(a, b);
                a = lo; b = hi;
            };
            for (; i + 4 <= count; i += 4) {
                __m256d v0 = _mm256_loadu_pd(d0 + i);
                __m256d v1 = _mm256_loadu_pd(d1 + i);
                __m256d v2 = _mm256_loadu_pd(d2 + i);
                __m256d v3 = _mm256_loadu_pd(d3 + i);
                __m256d v4 = _mm256_loadu_pd(d4 + i);
                __m256d v5 = _mm256_loadu_pd(d5 + i);
                __m256d v6 = _mm256_loadu_pd(d6 + i);
                __m256d v7 = _mm256_loadu_pd(d7 + i);
                __m256d v8 = _mm256_loadu_pd(d8 + i);
                cswapPd(v1, v2); cswapPd(v4, v5); cswapPd(v7, v8);
                cswapPd(v0, v1); cswapPd(v3, v4); cswapPd(v6, v7);
                cswapPd(v1, v2); cswapPd(v4, v5); cswapPd(v7, v8);
                cswapPd(v0, v3); cswapPd(v3, v6);
                cswapPd(v5, v8); cswapPd(v2, v5);
                cswapPd(v1, v4); cswapPd(v4, v7); cswapPd(v1, v4);
                cswapPd(v2, v4); cswapPd(v4, v6); cswapPd(v2, v4);
                _mm256_storeu_pd(dout + i, v4);
            }
        } else if (sizeof(T) == sizeof(float)) {
            const float *f0 = reinterpret_cast<const float *>(r0);
            const float *f1 = reinterpret_cast<const float *>(r1);
            const float *f2 = reinterpret_cast<const float *>(r2);
            const float *f3 = reinterpret_cast<const float *>(r3);
            const float *f4 = reinterpret_cast<const float *>(r4);
            const float *f5 = reinterpret_cast<const float *>(r5);
            const float *f6 = reinterpret_cast<const float *>(r6);
            const float *f7 = reinterpret_cast<const float *>(r7);
            const float *f8 = reinterpret_cast<const float *>(r8);
            float *fout = reinterpret_cast<float *>(out);
            auto cswapPs = [](__m256 &a, __m256 &b) {
                __m256 lo = _mm256_min_ps(a, b);
                __m256 hi = _mm256_max_ps(a, b);
                a = lo; b = hi;
            };
            for (; i + 8 <= count; i += 8) {
                __m256 v0 = _mm256_loadu_ps(f0 + i);
                __m256 v1 = _mm256_loadu_ps(f1 + i);
                __m256 v2 = _mm256_loadu_ps(f2 + i);
                __m256 v3 = _mm256_loadu_ps(f3 + i);
                __m256 v4 = _mm256_loadu_ps(f4 + i);
                __m256 v5 = _mm256_loadu_ps(f5 + i);
                __m256 v6 = _mm256_loadu_ps(f6 + i);
                __m256 v7 = _mm256_loadu_ps(f7 + i);
                __m256 v8 = _mm256_loadu_ps(f8 + i);
                cswapPs(v1, v2); cswapPs(v4, v5); cswapPs(v7, v8);
                cswapPs(v0, v1); cswapPs(v3, v4); cswapPs(v6, v7);
                cswapPs(v1, v2); cswapPs(v4, v5); cswapPs(v7, v8);
                cswapPs(v0, v3); cswapPs(v3, v6);
                cswapPs(v5, v8); cswapPs(v2, v5);
                cswapPs(v1, v4); cswapPs(v4, v7); cswapPs(v1, v4);
                cswapPs(v2, v4); cswapPs(v4, v6); cswapPs(v2, v4);
                _mm256_storeu_ps(fout + i, v4);
            }
        }
#endif
        for (; i < count; ++i) {
            out[i] = median9Scalar(r0[i], r1[i], r2[i], r3[i], r4[i], r5[i], r6[i], r7[i], r8[i]);
        }
    }

    // Flattened SoA storage across all filters (stride = m_size) for cache locality
    int m_nfilters;
    int m_size;
    std::vector<T> m_ring;
    std::vector<T> m_sort;
    std::vector<uint16_t> m_fill;
    std::vector<uint16_t> m_ringPos;
    // Transposed 7-frame ring buffer [7 * m_nfilters] for SIMD cross-bin median7All
    std::vector<T> m_transRing;
    int m_batchFill;
    int m_batchPos;
};

}

#endif

