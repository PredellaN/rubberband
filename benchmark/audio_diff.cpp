#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

namespace {

struct WavData {
    uint32_t sampleRate = 0;
    uint16_t channels = 0;
    std::vector<float> samples;
};

bool readWavFloat32(const std::string &path, WavData &out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;

    char riff[4];
    uint32_t riffSize = 0;
    char wave[4];
    in.read(riff, 4);
    in.read(reinterpret_cast<char *>(&riffSize), 4);
    in.read(wave, 4);
    if (!in || std::string(riff, 4) != "RIFF" || std::string(wave, 4) != "WAVE") {
        return false;
    }

    uint16_t audioFormat = 0;
    uint16_t bitsPerSample = 0;
    while (in) {
        char id[4];
        uint32_t sz = 0;
        in.read(id, 4);
        in.read(reinterpret_cast<char *>(&sz), 4);
        if (!in) break;
        std::string chunkId(id, 4);
        if (chunkId == "fmt ") {
            uint32_t byteRate = 0;
            uint16_t blockAlign = 0;
            in.read(reinterpret_cast<char *>(&audioFormat), 2);
            in.read(reinterpret_cast<char *>(&out.channels), 2);
            in.read(reinterpret_cast<char *>(&out.sampleRate), 4);
            in.read(reinterpret_cast<char *>(&byteRate), 4);
            in.read(reinterpret_cast<char *>(&blockAlign), 2);
            in.read(reinterpret_cast<char *>(&bitsPerSample), 2);
            if (sz > 16) in.seekg(sz - 16, std::ios::cur);
        } else if (chunkId == "data") {
            if (audioFormat != 3 || bitsPerSample != 32) return false;
            out.samples.resize(sz / sizeof(float));
            in.read(reinterpret_cast<char *>(out.samples.data()), sz);
            return in.good();
        } else {
            in.seekg(sz, std::ios::cur);
        }
    }
    return false;
}

double toDb(double v) {
    return 20.0 * std::log10(std::max(v, 1e-12));
}

void fftInPlace(std::vector<std::complex<double>> &a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    const double pi = 3.14159265358979323846;
    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = -2.0 * pi / static_cast<double>(len);
        std::complex<double> wlen(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (size_t j = 0; j < len / 2; ++j) {
                std::complex<double> u = a[i + j];
                std::complex<double> v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

struct Bucket {
    double tSec;
    double refPeak;
    double diffRmsDb;
    double diffMaxDb;
    double envDiffDb;
    double barkLsdDb;
};

} // namespace

int main(int argc, char **argv) {
    if (argc != 3) {
        std::cerr << "Usage: " << argv[0] << " <baseline.wav> <target.wav>\n";
        return 1;
    }

    WavData ref, tgt;
    if (!readWavFloat32(argv[1], ref) || !readWavFloat32(argv[2], tgt)) {
        std::cerr << "Failed to read WAV files\n";
        return 1;
    }

    const size_t ch = ref.channels;
    const size_t frames = std::min(ref.samples.size(), tgt.samples.size()) / ch;
    const size_t nSamples = frames * ch;

    double sumRef2 = 0.0;
    double sumDiff2 = 0.0;
    double maxAbsDiff = 0.0;

    for (size_t i = 0; i < nSamples; ++i) {
        double r = ref.samples[i];
        double d = static_cast<double>(tgt.samples[i]) - r;
        sumRef2 += r * r;
        sumDiff2 += d * d;
        maxAbsDiff = std::max(maxAbsDiff, std::abs(d));
    }

    const double refRms = std::sqrt(sumRef2 / std::max<size_t>(nSamples, 1));
    const double diffRms = std::sqrt(sumDiff2 / std::max<size_t>(nSamples, 1));
    const double snrDb = (sumDiff2 > 0.0) ? (10.0 * std::log10(sumRef2 / sumDiff2)) : 140.0;

    const size_t numBuckets = 400;
    const size_t framesPerBucket = std::max<size_t>(1, frames / numBuckets);
    std::vector<Bucket> buckets;
    buckets.reserve(numBuckets);

    for (size_t b = 0; b < numBuckets; ++b) {
        size_t f0 = b * framesPerBucket;
        size_t f1 = (b + 1 == numBuckets) ? frames : std::min(frames, f0 + framesPerBucket);
        if (f0 >= f1) break;
        double bRefPeak = 0.0;
        double bDiff2 = 0.0;
        double bDiffMax = 0.0;
        size_t cnt = (f1 - f0) * ch;
        for (size_t f = f0; f < f1; ++f) {
            for (size_t c = 0; c < ch; ++c) {
                size_t idx = f * ch + c;
                double r = ref.samples[idx];
                double d = std::abs(static_cast<double>(tgt.samples[idx]) - r);
                bRefPeak = std::max(bRefPeak, std::abs(r));
                bDiff2 += d * d;
                bDiffMax = std::max(bDiffMax, d);
            }
        }
        Bucket bk;
        bk.tSec = static_cast<double>(f0) / ref.sampleRate;
        bk.refPeak = bRefPeak;
        bk.diffRmsDb = toDb(std::sqrt(bDiff2 / std::max<size_t>(cnt, 1)));
        bk.diffMaxDb = toDb(bDiffMax);
        buckets.push_back(bk);
    }

    std::vector<Bucket> sortedBuckets = buckets;
    std::sort(sortedBuckets.begin(), sortedBuckets.end(), [](const Bucket &a, const Bucket &b) {
        return a.diffRmsDb > b.diffRmsDb;
    });

    // Envelope-based lag alignment (5 ms frames, search +/-100 ms) + dynamics correlation
    const size_t envHop = std::max<size_t>(1, ref.sampleRate / 200); // 5 ms
    const size_t nEnv = frames / envHop;
    std::vector<double> envRef(nEnv, 0.0), envTgt(nEnv, 0.0);
    for (size_t e = 0; e < nEnv; ++e) {
        double sr = 0.0, st = 0.0;
        const size_t f0 = e * envHop;
        for (size_t i = 0; i < envHop; ++i) {
            const size_t idx = (f0 + i) * ch;
            double rm = 0.0, tm = 0.0;
            for (size_t c = 0; c < ch; ++c) {
                rm += ref.samples[idx + c];
                tm += tgt.samples[idx + c];
            }
            rm /= ch;
            tm /= ch;
            sr += rm * rm;
            st += tm * tm;
        }
        envRef[e] = std::sqrt(sr / envHop);
        envTgt[e] = std::sqrt(st / envHop);
    }

    const int maxLagEnv = 20; // +/-100 ms at 5 ms/frame
    int bestLagEnv = 0;
    double bestEnvCorr = -1.0;
    for (int lag = -maxLagEnv; lag <= maxLagEnv; ++lag) {
        size_t s0 = (lag < 0) ? static_cast<size_t>(-lag) : 0;
        size_t s1 = (lag > 0) ? (nEnv > static_cast<size_t>(lag) ? nEnv - lag : 0) : nEnv;
        if (s1 <= s0 + 10) continue;
        double mR = 0.0, mT = 0.0;
        size_t cnt = s1 - s0;
        for (size_t i = s0; i < s1; ++i) {
            mR += envRef[i];
            mT += envTgt[i + lag];
        }
        mR /= cnt;
        mT /= cnt;
        double num = 0.0, dR = 0.0, dT = 0.0;
        for (size_t i = s0; i < s1; ++i) {
            double xr = envRef[i] - mR;
            double xt = envTgt[i + lag] - mT;
            num += xr * xt;
            dR += xr * xr;
            dT += xt * xt;
        }
        double corr = (dR > 0.0 && dT > 0.0) ? (num / std::sqrt(dR * dT)) : 0.0;
        if (corr > bestEnvCorr) {
            bestEnvCorr = corr;
            bestLagEnv = lag;
        }
    }

    double envDiffDb2 = 0.0;
    size_t envDiffCnt = 0;
    {
        size_t s0 = (bestLagEnv < 0) ? static_cast<size_t>(-bestLagEnv) : 0;
        size_t s1 = (bestLagEnv > 0) ? (nEnv > static_cast<size_t>(bestLagEnv) ? nEnv - bestLagEnv : 0) : nEnv;
        for (size_t i = s0; i < s1; ++i) {
            double rDb = toDb(envRef[i]);
            double tDb = toDb(envTgt[i + bestLagEnv]);
            if (rDb > -60.0) {
                double d = tDb - rDb;
                envDiffDb2 += d * d;
                ++envDiffCnt;
            }
        }
    }
    const double envDiffDb = std::sqrt(envDiffDb2 / std::max<size_t>(envDiffCnt, 1));
    const double envLagMs = static_cast<double>(bestLagEnv) * (1000.0 * envHop / ref.sampleRate);
    const int64_t sampleLag = static_cast<int64_t>(bestLagEnv) * static_cast<int64_t>(envHop);

    // Populate per-bucket aligned envelope diff (dB) and Bark LSD (dB)
    const size_t bucketFftN = 1024;
    const double pi = 3.14159265358979323846;
    const double barkEdges[25] = {
        20, 100, 200, 300, 400, 510, 630, 770, 920, 1080, 1270, 1480, 1720,
        2000, 2320, 2700, 3150, 3700, 4400, 5300, 6400, 7700, 9500, 12000, 15500
    };
    std::vector<double> bHann(bucketFftN);
    for (size_t i = 0; i < bucketFftN; ++i) {
        bHann[i] = 0.5 * (1.0 - std::cos(2.0 * pi * i / (bucketFftN - 1)));
    }
    std::vector<std::complex<double>> bfRef(bucketFftN), bfTgt(bucketFftN);
    for (size_t b = 0; b < buckets.size(); ++b) {
        size_t f0 = b * framesPerBucket;
        size_t f1 = (b + 1 == numBuckets) ? frames : std::min(frames, f0 + framesPerBucket);
        size_t e0 = f0 / envHop;
        size_t e1 = std::min(nEnv, f1 / envHop);
        double ed2 = 0.0;
        size_t edCnt = 0;
        for (size_t e = e0; e < e1; ++e) {
            int64_t te = static_cast<int64_t>(e) + bestLagEnv;
            if (te < 0 || te >= static_cast<int64_t>(nEnv)) continue;
            double rDb = toDb(envRef[e]);
            if (rDb > -60.0) {
                double d = toDb(envTgt[te]) - rDb;
                ed2 += d * d;
                ++edCnt;
            }
        }
        buckets[b].envDiffDb = edCnt > 0 ? std::sqrt(ed2 / edCnt) : 0.0;

        double lsd2 = 0.0;
        size_t lsdCnt = 0;
        size_t midF = f0 + (f1 - f0) / 2;
        int64_t tgtMidF = static_cast<int64_t>(midF) + sampleLag;
        if (midF + bucketFftN <= frames && tgtMidF >= 0 &&
            static_cast<size_t>(tgtMidF) + bucketFftN <= frames) {
            double frameE = 0.0;
            for (size_t i = 0; i < bucketFftN; ++i) {
                size_t idxR = (midF + i) * ch;
                size_t idxT = (static_cast<size_t>(tgtMidF) + i) * ch;
                double rm = 0.0, tm = 0.0;
                for (size_t c = 0; c < ch; ++c) {
                    rm += ref.samples[idxR + c];
                    tm += tgt.samples[idxT + c];
                }
                rm /= ch; tm /= ch;
                frameE += rm * rm;
                bfRef[i] = std::complex<double>(rm * bHann[i], 0.0);
                bfTgt[i] = std::complex<double>(tm * bHann[i], 0.0);
            }
            if (toDb(std::sqrt(frameE / bucketFftN)) > -60.0) {
                fftInPlace(bfRef);
                fftInPlace(bfTgt);
                double barkR[24] = {}, barkT[24] = {};
                for (size_t k = 1; k <= bucketFftN / 2; ++k) {
                    double freq = static_cast<double>(k) * ref.sampleRate / bucketFftN;
                    double mr = std::abs(bfRef[k]);
                    double mt = std::abs(bfTgt[k]);
                    for (int bk = 0; bk < 24; ++bk) {
                        if (freq >= barkEdges[bk] && freq < barkEdges[bk + 1]) {
                            barkR[bk] += mr * mr;
                            barkT[bk] += mt * mt;
                            break;
                        }
                    }
                }
                for (int bk = 0; bk < 24; ++bk) {
                    double dbR = 10.0 * std::log10(std::max(barkR[bk] / bucketFftN, 1e-12));
                    double dbT = 10.0 * std::log10(std::max(barkT[bk] / bucketFftN, 1e-12));
                    double d = dbT - dbR;
                    lsd2 += d * d;
                    ++lsdCnt;
                }
            }
        }
        buckets[b].barkLsdDb = lsdCnt > 0 ? std::sqrt(lsd2 / lsdCnt) : 0.0;
    }

    std::vector<Bucket> sortedPerceptual = buckets;
    std::sort(sortedPerceptual.begin(), sortedPerceptual.end(), [](const Bucket &a, const Bucket &b) {
        return a.barkLsdDb > b.barkLsdDb;
    });

    // Spectral error across 4 bands + 24-band Bark Log-Spectral Distance (LSD) on 120 aligned frames
    const size_t fftN = 2048;
    const size_t nFramesSpec = 120;
    std::vector<double> hann(fftN);
    for (size_t i = 0; i < fftN; ++i) {
        hann[i] = 0.5 * (1.0 - std::cos(2.0 * pi * i / (fftN - 1)));
    }

    struct BandAcc {
        const char *name;
        double f0, f1;
        double ref2;
        double diff2;
    };
    std::vector<BandAcc> bands = {
        {"Sub-Bass (20-80 Hz)", 20.0, 80.0, 0.0, 0.0},
        {"Bass / Low-Mid (80-500 Hz)", 80.0, 500.0, 0.0, 0.0},
        {"Mid (500-4000 Hz)", 500.0, 4000.0, 0.0, 0.0},
        {"High (4-20 kHz)", 4000.0, 20000.0, 0.0, 0.0}
    };

    // 24 Bark critical-band edges (Hz)
    double lsdSum2 = 0.0;
    size_t lsdCount = 0;
    double specNum = 0.0, specDenR = 0.0, specDenT = 0.0;

    if (frames > fftN + static_cast<size_t>(std::abs(sampleLag))) {
        const size_t minStart = (sampleLag < 0) ? static_cast<size_t>(-sampleLag) : 0;
        const size_t maxStart = frames - fftN - (sampleLag > 0 ? static_cast<size_t>(sampleLag) : 0);
        std::vector<std::complex<double>> fRef(fftN), fTgt(fftN);
        for (size_t s = 0; s < nFramesSpec; ++s) {
            size_t startF = minStart + (s * (maxStart - minStart)) / std::max<size_t>(1, nFramesSpec - 1);
            size_t tgtStartF = static_cast<size_t>(static_cast<int64_t>(startF) + sampleLag);
            double frameE = 0.0;
            for (size_t i = 0; i < fftN; ++i) {
                size_t idxR = (startF + i) * ch;
                size_t idxT = (tgtStartF + i) * ch;
                double rMono = 0.0, tMono = 0.0;
                for (size_t c = 0; c < ch; ++c) {
                    rMono += ref.samples[idxR + c];
                    tMono += tgt.samples[idxT + c];
                }
                rMono /= ch;
                tMono /= ch;
                frameE += rMono * rMono;
                fRef[i] = std::complex<double>(rMono * hann[i], 0.0);
                fTgt[i] = std::complex<double>(tMono * hann[i], 0.0);
            }
            if (toDb(std::sqrt(frameE / fftN)) < -60.0) continue; // skip silence
            fftInPlace(fRef);
            fftInPlace(fTgt);

            double barkR[24] = {}, barkT[24] = {};
            for (size_t k = 1; k <= fftN / 2; ++k) {
                double freq = static_cast<double>(k) * ref.sampleRate / fftN;
                double mr = std::abs(fRef[k]);
                double mt = std::abs(fTgt[k]);
                double md = mt - mr;
                for (auto &bd : bands) {
                    if (freq >= bd.f0 && freq < bd.f1) {
                        bd.ref2 += mr * mr;
                        bd.diff2 += md * md;
                        break;
                    }
                }
                for (int b = 0; b < 24; ++b) {
                    if (freq >= barkEdges[b] && freq < barkEdges[b + 1]) {
                        barkR[b] += mr * mr;
                        barkT[b] += mt * mt;
                        break;
                    }
                }
            }
            for (int b = 0; b < 24; ++b) {
                double dbR = 10.0 * std::log10(std::max(barkR[b] / fftN, 1e-12));
                double dbT = 10.0 * std::log10(std::max(barkT[b] / fftN, 1e-12));
                double d = dbT - dbR;
                lsdSum2 += d * d;
                ++lsdCount;
                specNum += dbR * dbT;
                specDenR += dbR * dbR;
                specDenT += dbT * dbT;
            }
        }
    }
    const double barkLsdDb = std::sqrt(lsdSum2 / std::max<size_t>(lsdCount, 1));
    const double specCorr = (specDenR > 0.0 && specDenT > 0.0)
        ? (specNum / std::sqrt(specDenR * specDenT))
        : 1.0;

    std::cout << std::fixed << std::setprecision(4)
              << "{\n"
              << "  \"sample_rate\": " << ref.sampleRate << ",\n"
              << "  \"duration_s\": " << (static_cast<double>(frames) / ref.sampleRate) << ",\n"
              << "  \"snr_db\": " << snrDb << ",\n"
              << "  \"ref_rms_db\": " << toDb(refRms) << ",\n"
              << "  \"rms_diff_db\": " << toDb(diffRms) << ",\n"
              << "  \"max_abs_diff_db\": " << toDb(maxAbsDiff) << ",\n"
              << "  \"bark_lsd_db\": " << barkLsdDb << ",\n"
              << "  \"spectral_corr\": " << specCorr << ",\n"
              << "  \"env_corr\": " << bestEnvCorr << ",\n"
              << "  \"env_diff_db\": " << envDiffDb << ",\n"
              << "  \"env_lag_ms\": " << envLagMs << ",\n"
              << "  \"bands\": [\n";
    for (size_t i = 0; i < bands.size(); ++i) {
        double bandErrDb = (bands[i].ref2 > 0.0 && bands[i].diff2 > 0.0)
            ? 10.0 * std::log10(bands[i].diff2 / bands[i].ref2)
            : -140.0;
        std::cout << "    {\"name\": \"" << bands[i].name << "\", \"rel_err_db\": " << bandErrDb << "}"
                  << (i + 1 < bands.size() ? "," : "") << "\n";
    }
    std::cout << "  ],\n"
              << "  \"top_peaks\": [\n";
    size_t topN = std::min<size_t>(10, sortedBuckets.size());
    for (size_t i = 0; i < topN; ++i) {
        std::cout << "    {\"t_s\": " << sortedBuckets[i].tSec
                  << ", \"diff_rms_db\": " << sortedBuckets[i].diffRmsDb
                  << ", \"diff_max_db\": " << sortedBuckets[i].diffMaxDb << "}"
                  << (i + 1 < topN ? "," : "") << "\n";
    }
    std::cout << "  ],\n"
              << "  \"top_perceptual_peaks\": [\n";
    size_t topNP = std::min<size_t>(10, sortedPerceptual.size());
    for (size_t i = 0; i < topNP; ++i) {
        std::cout << "    {\"t_s\": " << sortedPerceptual[i].tSec
                  << ", \"bark_lsd_db\": " << sortedPerceptual[i].barkLsdDb
                  << ", \"env_diff_db\": " << sortedPerceptual[i].envDiffDb << "}"
                  << (i + 1 < topNP ? "," : "") << "\n";
    }
    std::cout << "  ],\n"
              << "  \"buckets\": [\n";
    for (size_t i = 0; i < buckets.size(); ++i) {
        std::cout << "    [" << buckets[i].tSec << ", " << buckets[i].refPeak
                  << ", " << buckets[i].diffRmsDb << ", " << buckets[i].diffMaxDb
                  << ", " << buckets[i].envDiffDb << ", " << buckets[i].barkLsdDb << "]"
                  << (i + 1 < buckets.size() ? "," : "") << "\n";
    }
    std::cout << "  ]\n}\n";
    return 0;
}
