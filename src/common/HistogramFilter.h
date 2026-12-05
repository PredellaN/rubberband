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

#ifndef RUBBERBAND_HISTOGRAM_FILTER_H
#define RUBBERBAND_HISTOGRAM_FILTER_H

#include "SingleThreadRingBuffer.h"

#include <vector>
#include <iostream>

namespace RubberBand {

/**
 * A median or modal filter implemented using a histogram. The values
 * must come from a compact set of integers within [0,n) where n is
 * specified in the constructor. Pushing a value updates the
 * histogram, after which you can get either the median or the mode.
 * You can call drop() to drop the oldest value without pushing a new
 * one, for example to drain the filter at the tail of the sequence.
 */
class HistogramFilter
{
public:
    HistogramFilter(int nValues, int filterLength) :
        m_ring(filterLength, 0),
        m_ringSize(filterLength),
        m_ringHead(0),
        m_ringCount(0),
        m_histogram(nValues, 0),
        m_mode(-1) { }
    ~HistogramFilter() { }

    int getFilterLength() const {
        return m_ringSize;
    }

    int getNValues() const {
        return int(m_histogram.size());
    }
    
    void reset() {
        m_ringHead = 0;
        m_ringCount = 0;
        for (int i = 0; i < getNValues(); ++i) {
            m_histogram[i] = 0;
        }
    }
    
    void push(int value) {
        if (m_ringCount == m_ringSize) {
            int toDrop = m_ring[m_ringHead];
            --m_histogram[toDrop];
        } else {
            ++m_ringCount;
        }
        m_ring[m_ringHead] = value;
        m_ringHead = (m_ringHead + 1 == m_ringSize) ? 0 : m_ringHead + 1;
        int height = ++m_histogram[value];
        if (m_mode >= 0 && height >= m_histogram[m_mode]) {
            if (height > m_histogram[m_mode] || value < m_mode) {
                m_mode = value;
            }
        }
    }

    void drop() {
        if (m_ringCount > 0) {
            int tail = m_ringHead - m_ringCount;
            if (tail < 0) tail += m_ringSize;
            int toDrop = m_ring[tail];
            --m_ringCount;
            --m_histogram[toDrop];
            if (toDrop == m_mode) {
                m_mode = -1;
            }
        }
    }

    /** Return the median of the values in the filter currently. If
     *  the median lies between two values, return the first of them.
     */
    int getMedian() const {
        int half = (m_ringCount + 1) / 2;
        int acc = 0;
        int nvalues = getNValues();
        for (int i = 0; i < nvalues; ++i) {
            acc += m_histogram[i];
            if (acc >= half) {
                return i;
            }
        }
        return 0;
    }

    /** Return the modal value, that is, the value that occurs the
     *  most often in the filter currently. If multiple values occur
     *  an equal number of times, return the smallest of them.
     */
    int getMode() const {
        if (m_mode >= 0) {
            return m_mode;
        }
        int nvalues = getNValues();
        // Fast unrolled path for 3-class histograms (Harmonic/Percussive/Residual)
        if (nvalues == 3) {
            const int h0 = m_histogram[0];
            const int h1 = m_histogram[1];
            const int h2 = m_histogram[2];
            int mode = (h1 > h0) ? 1 : 0;
            int maxh = (h1 > h0) ? h1 : h0;
            if (h2 > maxh) mode = 2;
            m_mode = mode;
            return mode;
        }
        int max = 0;
        int mode = 0;
        for (int i = 0; i < nvalues; ++i) {
            int h = m_histogram[i];
            if (i == 0 || h > max) {
                max = h;
                mode = i;
            }
        }
        m_mode = mode;
        return mode;
    }

    // Convenience function that filters an array in-place. Filter is
    // a median filter unless modal is true. Array has length n.
    // Modifies both the filter and the array.
    //
    template <typename T>
    static void filter(HistogramFilter &f, T *v, int n, bool modal = false) {
        const int flen = f.m_ringSize;
        if (modal && f.m_histogram.size() == 3 && flen > 1 && n >= flen) {
            int *const ring = f.m_ring.data();
            int h[3] = { 0, 0, 0 };
            int head = 0;
            int count = 0;
            int mode = f.m_mode;
            const int half = flen / 2;

            auto computeMode3 = [&h]() -> int {
                int m = (h[1] > h[0]) ? 1 : 0;
                int maxh = (h[1] > h[0]) ? h[1] : h[0];
                if (h[2] > maxh) m = 2;
                return m;
            };

            // Phase 1: fill initial half-window [0 .. half - 1]
            for (int j = 0; j < half; ++j) {
                int val = static_cast<int>(v[j]);
                ring[head] = val;
                head = (head + 1 == flen) ? 0 : head + 1;
                ++count;
                int height = ++h[val];
                if (mode >= 0 && height >= h[mode]) {
                    if (height > h[mode] || val < mode) {
                        mode = val;
                    }
                }
            }

            // Phase 2: ramp up [half .. flen - 1]
            for (int j = half; j < flen; ++j) {
                int val = static_cast<int>(v[j]);
                ring[head] = val;
                head = (head + 1 == flen) ? 0 : head + 1;
                ++count;
                int height = ++h[val];
                if (mode >= 0 && height >= h[mode]) {
                    if (height > h[mode] || val < mode) {
                        mode = val;
                    }
                }
                if (mode < 0) {
                    mode = computeMode3();
                }
                v[j - half] = static_cast<T>(mode);
            }

            // Phase 3: steady state [flen .. n - 1]
            for (int j = flen; j < n; ++j) {
                int toDrop = ring[head];
                --h[toDrop];
                int val = static_cast<int>(v[j]);
                ring[head] = val;
                head = (head + 1 == flen) ? 0 : head + 1;
                int height = ++h[val];
                if (mode >= 0 && height >= h[mode]) {
                    if (height > h[mode] || val < mode) {
                        mode = val;
                    }
                }
                if (mode < 0) {
                    mode = computeMode3();
                }
                v[j - half] = static_cast<T>(mode);
            }

            // Phase 4: drain tail [n - half .. n - 1]
            for (int i = n - half; i < n; ++i) {
                if (count > 0) {
                    int tail = head - count;
                    if (tail < 0) tail += flen;
                    int toDrop = ring[tail];
                    --count;
                    --h[toDrop];
                    if (toDrop == mode) {
                        mode = -1;
                    }
                }
                if (mode < 0) {
                    mode = computeMode3();
                }
                v[i] = static_cast<T>(mode);
            }

            f.m_ringHead = head;
            f.m_ringCount = count;
            f.m_histogram[0] = h[0];
            f.m_histogram[1] = h[1];
            f.m_histogram[2] = h[2];
            f.m_mode = mode;
            return;
        }

        f.reset();
        int i = -(flen / 2);
        int j = 0;
        while (i != n) {
            if (j < n) {
                f.push(static_cast<int>(v[j]));
            } else if (j >= flen) {
                f.drop();
            }
            if (i >= 0) {
                int m = modal ? f.getMode() : f.getMedian();
                v[i] = static_cast<T>(m);
            }
            ++i;
            ++j;
        }
    }

    // As above but with a vector argument
    //
    template <typename T>
    static void filter(HistogramFilter &f, std::vector<T> &v, bool modal = false) {
        filter(f, v.data(), static_cast<int>(v.size()), modal);
    }

    // Convenience function that median-filters an array
    // in-place. Array has length n. Modifies both the filter and the
    // array.
    //
    template <typename T>
    static void medianFilter(HistogramFilter &f, T *v, int n) {
        filter(f, v, n, false);
    }

    // As above but with a vector argument
    //
    template <typename T>
    static void medianFilter(HistogramFilter &f, std::vector<T> &v) {
        medianFilter(f, v.data(), static_cast<int>(v.size()));
    }

    // Convenience function that modal-filters an array
    // in-place. Array has length n. Modifies both the filter and the
    // array.
    //
    template <typename T>
    static void modalFilter(HistogramFilter &f, T *v, int n) {
        filter(f, v, n, true);
    }

    // As above but with a vector argument
    //
    template <typename T>
    static void modalFilter(HistogramFilter &f, std::vector<T> &v) {
        modalFilter(f, v.data(), static_cast<int>(v.size()));
    }
    
private:
    std::vector<int> m_ring;
    int m_ringSize;
    int m_ringHead;
    int m_ringCount;
    std::vector<int> m_histogram;
    mutable int m_mode;
};

}

#endif
