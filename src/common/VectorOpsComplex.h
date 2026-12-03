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

#ifndef RUBBERBAND_VECTOR_OPS_COMPLEX_H
#define RUBBERBAND_VECTOR_OPS_COMPLEX_H

#include "VectorOps.h"

#ifdef __AVX2__
#include <immintrin.h>
#endif


namespace RubberBand {


template<typename T>
inline void c_phasor(T *real, T *imag, T phase)
{
#if defined HAVE_VDSP
    int one = 1;
    if (sizeof(T) == sizeof(float)) {
        vvsincosf((float *)imag, (float *)real, (const float *)&phase, &one);
    } else {
        vvsincos((double *)imag, (double *)real, (const double *)&phase, &one);
    }
#elif defined LACK_SINCOS
    if (sizeof(T) == sizeof(float)) {
        *real = cosf(phase);
        *imag = sinf(phase);
    } else {
        *real = cos(phase);
        *imag = sin(phase);
    }
#elif defined __GNUC__
    if (sizeof(T) == sizeof(float)) {
        sincosf(phase, (float *)imag, (float *)real);
    } else {
        sincos(phase, (double *)imag, (double *)real);
    }
#else
    if (sizeof(T) == sizeof(float)) {
        *real = cosf(phase);
        *imag = sinf(phase);
    } else {
        *real = cos(phase);
        *imag = sin(phase);
    }
#endif
}

template<typename T>
inline void c_magphase(T *mag, T *phase, T real, T imag)
{
    *mag = sqrt(real * real + imag * imag);
    *phase = atan2(imag, real);
}

#ifdef USE_APPROXIMATE_ATAN2
// NB arguments in opposite order from usual for atan2f
extern float approximate_atan2f(float real, float imag);
template<>
inline void c_magphase(float *mag, float *phase, float real, float imag)
{
    float atan = approximate_atan2f(real, imag);
    *phase = atan;
    *mag = sqrtf(real * real + imag * imag);
}
#else
template<>
inline void c_magphase(float *mag, float *phase, float real, float imag)
{
    *mag = sqrtf(real * real + imag * imag);
    *phase = atan2f(imag, real);
}
#endif


template<typename S, typename T> // S source, T target
void v_polar_to_cartesian(T *const R__ real,
                          T *const R__ imag,
                          const S *const R__ mag,
                          const S *const R__ phase,
                          const int count)
{
    for (int i = 0; i < count; ++i) {
        c_phasor<T>(real + i, imag + i, phase[i]);
    }
    v_multiply(real, mag, count);
    v_multiply(imag, mag, count);
}

// Fused v_scale(mag, scale) + v_polar_to_cartesian in a single pass
template<typename S, typename T> // S source, T target
void v_polar_to_cartesian_scaled(T *const R__ real,
                                 T *const R__ imag,
                                 const S *const R__ mag,
                                 const S *const R__ phase,
                                 const S scale,
                                 const int count)
{
    for (int i = 0; i < count; ++i) {
        T re, im;
        c_phasor<T>(&re, &im, T(phase[i]));
        const T m = T(mag[i]) * T(scale);
        real[i] = re * m;
        imag[i] = im * m;
    }
}

template<typename T>
void v_polar_interleaved_to_cartesian_inplace(T *const R__ srcdst,
                                              const int count)
{
    T real, imag;
    for (int i = 0; i < count*2; i += 2) {
        c_phasor(&real, &imag, srcdst[i+1]);
        real *= srcdst[i];
        imag *= srcdst[i];
        srcdst[i] = real;
        srcdst[i+1] = imag;
    }
}

template<typename S, typename T> // S source, T target
void v_polar_to_cartesian_interleaved(T *const R__ dst,
                                      const S *const R__ mag,
                                      const S *const R__ phase,
                                      const int count)
{
    T real, imag;
    for (int i = 0; i < count; ++i) {
        c_phasor<T>(&real, &imag, phase[i]);
        real *= mag[i];
        imag *= mag[i];
        dst[i*2] = real;
        dst[i*2+1] = imag;
    }
}    

#if defined USE_POMMIER_MATHFUN
void v_polar_to_cartesian_pommier(float *const R__ real,
                                  float *const R__ imag,
                                  const float *const R__ mag,
                                  const float *const R__ phase,
                                  const int count);
void v_polar_interleaved_to_cartesian_inplace_pommier(float *const R__ srcdst,
                                                      const int count);
void v_polar_to_cartesian_interleaved_pommier(float *const R__ dst,
                                              const float *const R__ mag,
                                              const float *const R__ phase,
                                              const int count);

template<>
inline void v_polar_to_cartesian(float *const R__ real,
                                 float *const R__ imag,
                                 const float *const R__ mag,
                                 const float *const R__ phase,
                                 const int count)
{
    v_polar_to_cartesian_pommier(real, imag, mag, phase, count);
}

template<>
inline void v_polar_interleaved_to_cartesian_inplace(float *const R__ srcdst,
                                                     const int count)
{
    v_polar_interleaved_to_cartesian_inplace_pommier(srcdst, count);
}

template<>
inline void v_polar_to_cartesian_interleaved(float *const R__ dst,
                                             const float *const R__ mag,
                                             const float *const R__ phase,
                                             const int count)
{
    v_polar_to_cartesian_interleaved_pommier(dst, mag, phase, count);
}

#endif

template<typename S, typename T> // S source, T target
void v_cartesian_to_polar(T *const R__ mag,
                          T *const R__ phase,
                          const S *const R__ real,
                          const S *const R__ imag,
                          const int count)
{
    for (int i = 0; i < count; ++i) {
        c_magphase<T>(mag + i, phase + i, real[i], imag[i]);
    }
}

template<typename S, typename T> // S source, T target
void v_cartesian_interleaved_to_polar(T *const R__ mag,
                                      T *const R__ phase,
                                      const S *const R__ src,
                                      const int count)
{
    for (int i = 0; i < count; ++i) {
        c_magphase<T>(mag + i, phase + i, src[i*2], src[i*2+1]);
    }
}

#ifdef HAVE_VDSP
template<>
inline void v_cartesian_to_polar(float *const R__ mag,
                                 float *const R__ phase,
                                 const float *const R__ real,
                                 const float *const R__ imag,
                                 const int count)
{
    DSPSplitComplex c;
    c.realp = const_cast<float *>(real);
    c.imagp = const_cast<float *>(imag);
    vDSP_zvmags(&c, 1, phase, 1, count); // using phase as a temporary dest
    vvsqrtf(mag, phase, &count); // using phase as the source
    vvatan2f(phase, imag, real, &count);
}
template<>
inline void v_cartesian_to_polar(double *const R__ mag,
                                 double *const R__ phase,
                                 const double *const R__ real,
                                 const double *const R__ imag,
                                 const int count)
{
    // double precision, this is significantly faster than using vDSP_polar
    DSPDoubleSplitComplex c;
    c.realp = const_cast<double *>(real);
    c.imagp = const_cast<double *>(imag);
    vDSP_zvmagsD(&c, 1, phase, 1, count); // using phase as a temporary dest
    vvsqrt(mag, phase, &count); // using phase as the source
    vvatan2(phase, imag, real, &count);
}
#endif

#ifdef __AVX2__

namespace detail {

static inline __m256 avx2_atan2_ps(__m256 y, __m256 x)
{
    const __m256 sign_mask = _mm256_set1_ps(-0.0f);
    const __m256 abs_x = _mm256_andnot_ps(sign_mask, x);
    const __m256 abs_y = _mm256_andnot_ps(sign_mask, y);

    const __m256 swap_mask = _mm256_cmp_ps(abs_y, abs_x, _CMP_GT_OQ);
    const __m256 num = _mm256_blendv_ps(abs_y, abs_x, swap_mask);
    const __m256 den = _mm256_blendv_ps(abs_x, abs_y, swap_mask);

    // Avoid 0/0 -> NaN when both x and y are zero
    const __m256 eps = _mm256_set1_ps(1e-30f);
    const __m256 safe_den = _mm256_max_ps(den, eps);
    const __m256 z = _mm256_div_ps(num, safe_den);
    const __m256 z2 = _mm256_mul_ps(z, z);

    // Fast minimax rational/polynomial approximation for atan(z) on [0, 1]
    // ~0.0015 rad max error (well below -80 dB)
    const __m256 c1 = _mm256_set1_ps(0.9998660f);
    const __m256 c3 = _mm256_set1_ps(-0.3302995f);
    const __m256 c5 = _mm256_set1_ps(0.1801410f);
    const __m256 c7 = _mm256_set1_ps(-0.0851330f);
    const __m256 c9 = _mm256_set1_ps(0.0208351f);

    __m256 poly = c9;
    poly = _mm256_fmadd_ps(poly, z2, c7);
    poly = _mm256_fmadd_ps(poly, z2, c5);
    poly = _mm256_fmadd_ps(poly, z2, c3);
    poly = _mm256_fmadd_ps(poly, z2, c1);
    __m256 angle = _mm256_mul_ps(poly, z);

    const __m256 pi_2 = _mm256_set1_ps(1.5707963267948966f);
    const __m256 pi   = _mm256_set1_ps(3.1415926535897932f);
    const __m256 zero = _mm256_setzero_ps();

    angle = _mm256_blendv_ps(angle, _mm256_sub_ps(pi_2, angle), swap_mask);
    const __m256 x_neg = _mm256_cmp_ps(x, zero, _CMP_LT_OQ);
    angle = _mm256_blendv_ps(angle, _mm256_sub_ps(pi, angle), x_neg);

    // Zero out exact (0,0) and apply sign of y
    const __m256 both_zero = _mm256_and_ps(_mm256_cmp_ps(x, zero, _CMP_EQ_OQ),
                                           _mm256_cmp_ps(y, zero, _CMP_EQ_OQ));
    angle = _mm256_andnot_ps(both_zero, angle);
    const __m256 y_sign = _mm256_and_ps(y, sign_mask);
    return _mm256_or_ps(angle, y_sign);
}

static inline void avx2_sincos_ps(__m256 x, __m256 &s, __m256 &c)
{
    const __m256 sign_mask = _mm256_set1_ps(-0.0f);
    const __m256 inv_pi_2 = _mm256_set1_ps(0.6366197723675814f); // 2/pi
    const __m256 pi_2_hi  = _mm256_set1_ps(-1.5707962512969971f);
    const __m256 pi_2_lo  = _mm256_set1_ps(-7.549789948768648e-8f);

    __m256 qf = _mm256_round_ps(_mm256_mul_ps(x, inv_pi_2), _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
    __m256i q = _mm256_cvtps_epi32(qf);

    // Cody-Waite range reduction to [-pi/4, pi/4]
    __m256 r = _mm256_fmadd_ps(qf, pi_2_hi, x);
    r = _mm256_fmadd_ps(qf, pi_2_lo, r);
    const __m256 r2 = _mm256_mul_ps(r, r);

    // sin(r) ~ r + s3*r^3 + s5*r^5 + s7*r^7
    const __m256 s3 = _mm256_set1_ps(-1.6666654611e-1f);
    const __m256 s5 = _mm256_set1_ps( 8.3321608736e-3f);
    const __m256 s7 = _mm256_set1_ps(-1.9515295891e-4f);
    __m256 sr = _mm256_fmadd_ps(s7, r2, s5);
    sr = _mm256_fmadd_ps(sr, r2, s3);
    sr = _mm256_fmadd_ps(_mm256_mul_ps(sr, r2), r, r);

    // cos(r) ~ 1 - 0.5*r^2 + c4*r^4 + c6*r^6
    const __m256 c2 = _mm256_set1_ps(-0.5f);
    const __m256 c4 = _mm256_set1_ps( 4.166664568298827e-2f);
    const __m256 c6 = _mm256_set1_ps(-1.388731625493765e-3f);
    const __m256 one = _mm256_set1_ps(1.0f);
    __m256 cr = _mm256_fmadd_ps(c6, r2, c4);
    cr = _mm256_fmadd_ps(cr, r2, c2);
    cr = _mm256_fmadd_ps(cr, r2, one);

    // Quadrant selection
    const __m256i one_i = _mm256_set1_epi32(1);
    const __m256i two_i = _mm256_set1_epi32(2);
    const __m256 swap_mask = _mm256_castsi256_ps(_mm256_cmpeq_epi32(_mm256_and_si256(q, one_i), one_i));

    __m256 sin_val = _mm256_blendv_ps(sr, cr, swap_mask);
    __m256 cos_val = _mm256_blendv_ps(cr, sr, swap_mask);

    // Sign flips: sin negated when (q & 2) != 0; cos negated when ((q + 1) & 2) != 0
    const __m256 sin_neg = _mm256_castsi256_ps(_mm256_slli_epi32(_mm256_and_si256(q, two_i), 30));
    const __m256 cos_neg = _mm256_castsi256_ps(_mm256_slli_epi32(_mm256_and_si256(_mm256_add_epi32(q, one_i), two_i), 30));

    s = _mm256_xor_ps(sin_val, _mm256_and_ps(sin_neg, sign_mask));
    c = _mm256_xor_ps(cos_val, _mm256_and_ps(cos_neg, sign_mask));
}

} // namespace detail

template<>
inline void v_polar_to_cartesian_scaled(float *const R__ real,
                                        float *const R__ imag,
                                        const float *const R__ mag,
                                        const float *const R__ phase,
                                        const float scale,
                                        const int count)
{
    int i = 0;
    const __m256 vscale = _mm256_set1_ps(scale);
    for (; i + 8 <= count; i += 8) {
        __m256 ph = _mm256_loadu_ps(phase + i);
        __m256 m  = _mm256_mul_ps(_mm256_loadu_ps(mag + i), vscale);
        __m256 s, c;
        detail::avx2_sincos_ps(ph, s, c);
        _mm256_storeu_ps(real + i, _mm256_mul_ps(c, m));
        _mm256_storeu_ps(imag + i, _mm256_mul_ps(s, m));
    }
    for (; i < count; ++i) {
        float re, im;
        c_phasor<float>(&re, &im, phase[i]);
        const float m = mag[i] * scale;
        real[i] = re * m;
        imag[i] = im * m;
    }
}

template<>
inline void v_cartesian_to_polar(float *const R__ mag,
                                 float *const R__ phase,
                                 const float *const R__ real,
                                 const float *const R__ imag,
                                 const int count)
{
    int i = 0;
    for (; i + 8 <= count; i += 8) {
        __m256 re = _mm256_loadu_ps(real + i);
        __m256 im = _mm256_loadu_ps(imag + i);
        __m256 m2 = _mm256_fmadd_ps(re, re, _mm256_mul_ps(im, im));
        _mm256_storeu_ps(mag + i, _mm256_sqrt_ps(m2));
        _mm256_storeu_ps(phase + i, detail::avx2_atan2_ps(im, re));
    }
    for (; i < count; ++i) {
        c_magphase<float>(mag + i, phase + i, real[i], imag[i]);
    }
}

#endif // __AVX2__

template<typename T>
void v_cartesian_to_polar_interleaved_inplace(T *const R__ srcdst,
                                              const int count)
{
    T mag, phase;
    for (int i = 0; i < count * 2; i += 2) {
        c_magphase(&mag, &phase, srcdst[i], srcdst[i+1]);
        srcdst[i] = mag;
        srcdst[i+1] = phase;
    }
}

template<typename S, typename T> // S source, T target
void v_cartesian_to_magnitudes(T *const R__ mag,
                               const S *const R__ real,
                               const S *const R__ imag,
                               const int count)
{
    for (int i = 0; i < count; ++i) {
        mag[i] = T(sqrt(real[i] * real[i] + imag[i] * imag[i]));
    }
}

template<typename S, typename T> // S source, T target
void v_cartesian_interleaved_to_magnitudes(T *const R__ mag,
                                           const S *const R__ src,
                                           const int count)
{
    for (int i = 0; i < count; ++i) {
        mag[i] = T(sqrt(src[i*2] * src[i*2] + src[i*2+1] * src[i*2+1]));
    }
}

#ifdef HAVE_IPP
template<>
inline void v_cartesian_to_magnitudes(float *const R__ mag,
                                      const float *const R__ real,
                                      const float *const R__ imag,
                                      const int count)
{
    ippsMagnitude_32f(real, imag, mag, count);
}

template<>
inline void v_cartesian_to_magnitudes(double *const R__ mag,
                                      const double *const R__ real,
                                      const double *const R__ imag,
                                      const int count)
{
    ippsMagnitude_64f(real, imag, mag, count);
}

template<>
inline void v_cartesian_interleaved_to_magnitudes(float *const R__ mag,
                                                  const float *const R__ src,
                                                  const int count)
{
    ippsMagnitude_32fc((const Ipp32fc *)src, mag, count);
}

template<>
inline void v_cartesian_interleaved_to_magnitudes(double *const R__ mag,
                                                  const double *const R__ src,
                                                  const int count)
{
    ippsMagnitude_64fc((const Ipp64fc *)src, mag, count);
}
#endif

}

#endif

