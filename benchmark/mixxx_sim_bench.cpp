#include "RubberBandStretcher.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string>
#include <sys/resource.h>
#include <vector>

using RubberBand::RubberBandStretcher;

namespace {

void deinterleave(const float *src,
                  std::vector<std::vector<float>> &dst,
                  size_t frames,
                  size_t channels) {
    for (size_t i = 0; i < frames; ++i) {
        for (size_t c = 0; c < channels; ++c) {
            dst[c][i] = src[i * channels + c];
        }
    }
}

bool writeWavFloat32(const std::string &path,
                     const std::vector<float> &interleaved,
                     uint32_t sampleRate,
                     uint16_t channels) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    uint32_t dataBytes = static_cast<uint32_t>(interleaved.size() * sizeof(float));
    uint32_t riffSize = 36 + dataBytes;
    uint16_t audioFormat = 3;
    uint16_t bitsPerSample = 32;
    uint16_t blockAlign = channels * (bitsPerSample / 8);
    uint32_t byteRate = sampleRate * blockAlign;
    uint32_t fmtSize = 16;
    auto writeU32 = [&](uint32_t v) { out.write(reinterpret_cast<const char *>(&v), 4); };
    auto writeU16 = [&](uint16_t v) { out.write(reinterpret_cast<const char *>(&v), 2); };
    out.write("RIFF", 4); writeU32(riffSize); out.write("WAVE", 4);
    out.write("fmt ", 4); writeU32(fmtSize); writeU16(audioFormat); writeU16(channels);
    writeU32(sampleRate); writeU32(byteRate); writeU16(blockAlign); writeU16(bitsPerSample);
    out.write("data", 4); writeU32(dataBytes);
    out.write(reinterpret_cast<const char *>(interleaved.data()), dataBytes);
    return out.good();
}

double percentile(const std::vector<double> &sorted, double p) {
    if (sorted.empty()) {
        return 0.0;
    }
    double idx = p * static_cast<double>(sorted.size() - 1);
    size_t lo = static_cast<size_t>(std::floor(idx));
    size_t hi = static_cast<size_t>(std::ceil(idx));
    double frac = idx - static_cast<double>(lo);
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 7 && argc != 8) {
        std::cerr << "Usage: " << argv[0]
                  << " <input.f32> <sample_rate> <channels> <tempo_mult> <buffer_frames> <r2|r3|r3-short> [output.wav]\n";
        return 1;
    }

    const std::string inputPath = argv[1];
    const uint32_t sampleRate = static_cast<uint32_t>(std::stoul(argv[2]));
    const uint16_t channels = static_cast<uint16_t>(std::stoul(argv[3]));
    const double tempoMult = std::stod(argv[4]);
    const size_t bufferFrames = static_cast<size_t>(std::stoul(argv[5]));
    const std::string engineArg = argv[6];
    const std::string outputWavPath = (argc == 8) ? argv[7] : "";

    const double timeRatio = 1.0 / tempoMult;
    const double pitchScale = 1.0; // keylock

    // Mixxx-like real-time configuration:
    // OptionProcessRealTime | (OptionEngineFaster or OptionEngineFiner) | OptionPitchHighConsistency | OptionChannelsTogether
    RubberBandStretcher::Options options =
        RubberBandStretcher::OptionProcessRealTime |
        RubberBandStretcher::OptionPitchHighConsistency |
        RubberBandStretcher::OptionChannelsTogether;

    if (engineArg == "r2") {
        options |= RubberBandStretcher::OptionEngineFaster;
    } else if (engineArg == "r3") {
        options |= RubberBandStretcher::OptionEngineFiner;
    } else if (engineArg == "r3-short") {
        options |= RubberBandStretcher::OptionEngineFiner |
                   RubberBandStretcher::OptionWindowShort;
    } else {
        std::cerr << "Invalid engine: " << engineArg << " (expected r2, r3, or r3-short)\n";
        return 1;
    }

    std::ifstream in(inputPath, std::ios::binary | std::ios::ate);
    if (!in) {
        std::cerr << "Failed to open input file: " << inputPath << "\n";
        return 1;
    }
    const std::streamsize fileBytes = in.tellg();
    in.seekg(0, std::ios::beg);

    const size_t totalSamples = static_cast<size_t>(fileBytes) / sizeof(float);
    const size_t totalFrames = totalSamples / channels;
    std::vector<float> inputInterleaved(totalSamples);
    if (!in.read(reinterpret_cast<char *>(inputInterleaved.data()), fileBytes)) {
        std::cerr << "Failed to read input PCM data\n";
        return 1;
    }

    RubberBandStretcher stretcher(sampleRate, channels, options, timeRatio, pitchScale);

    const size_t maxInputChunk = static_cast<size_t>(std::ceil(bufferFrames * tempoMult)) + 64;
    stretcher.setMaxProcessSize(std::max(bufferFrames, maxInputChunk));

    const size_t startPadSamples = stretcher.getPreferredStartPad();
    const size_t startDelaySamples = stretcher.getStartDelay();
    const double startPadMs = static_cast<double>(startPadSamples) * 1000.0 / sampleRate;
    const double startDelayMs = static_cast<double>(startDelaySamples) * 1000.0 / sampleRate;

    std::vector<std::vector<float>> inBuf(channels, std::vector<float>(std::max(bufferFrames, maxInputChunk), 0.0f));
    std::vector<std::vector<float>> outBuf(channels, std::vector<float>(bufferFrames, 0.0f));
    std::vector<const float *> inPtrs(channels);
    std::vector<float *> outPtrs(channels);
    for (size_t c = 0; c < channels; ++c) {
        inPtrs[c] = inBuf[c].data();
        outPtrs[c] = outBuf[c].data();
    }

    // Prime stretcher with preferred start pad (zeroes) before playback
    if (startPadSamples > 0) {
        std::vector<std::vector<float>> zeroBuf(channels, std::vector<float>(bufferFrames, 0.0f));
        std::vector<const float *> zeroPtrs(channels);
        for (size_t c = 0; c < channels; ++c) {
            zeroPtrs[c] = zeroBuf[c].data();
        }
        size_t rem = startPadSamples;
        while (rem > 0) {
            size_t chunk = std::min(bufferFrames, rem);
            stretcher.process(zeroPtrs.data(), chunk, false);
            rem -= chunk;
        }
    }

    // Discard initial start delay samples
    size_t delayToDiscard = startDelaySamples;
    while (delayToDiscard > 0 && stretcher.available() > 0) {
        size_t chunk = std::min(bufferFrames, delayToDiscard);
        size_t got = stretcher.retrieve(outPtrs.data(), chunk);
        if (got == 0) {
            break;
        }
        delayToDiscard -= got;
    }

    const size_t feedStep = static_cast<size_t>(std::ceil(bufferFrames * tempoMult));
    const double callbackBudgetMs = static_cast<double>(bufferFrames) * 1000.0 / sampleRate;

    std::vector<double> callbackTimesMs;
    callbackTimesMs.reserve(totalFrames / bufferFrames + 16);

    std::vector<float> outputInterleaved;
    if (!outputWavPath.empty()) {
        outputInterleaved.reserve(static_cast<size_t>(totalSamples * timeRatio) + 65536);
    }

    size_t inputOffset = 0;
    size_t outputFramesProduced = 0;
    size_t deadlineMisses = 0;

    while (inputOffset < totalFrames || stretcher.available() >= static_cast<int>(bufferFrames)) {
        const auto cbStart = std::chrono::steady_clock::now();

        // Mixxx-style pull loop: feed input until enough output frames are available
        while (stretcher.available() < static_cast<int>(bufferFrames) && inputOffset < totalFrames) {
            size_t count = std::min(feedStep, totalFrames - inputOffset);
            bool isFinal = (inputOffset + count >= totalFrames);
            deinterleave(&inputInterleaved[inputOffset * channels], inBuf, count, channels);
            stretcher.process(inPtrs.data(), count, isFinal);
            inputOffset += count;
        }

        int avail = stretcher.available();
        if (avail <= 0) {
            break;
        }
        size_t toRetrieve = std::min(bufferFrames, static_cast<size_t>(avail));
        size_t retrieved = stretcher.retrieve(outPtrs.data(), toRetrieve);
        outputFramesProduced += retrieved;

        const auto cbEnd = std::chrono::steady_clock::now();
        const double cbMs = std::chrono::duration<double, std::milli>(cbEnd - cbStart).count();
        callbackTimesMs.push_back(cbMs);
        if (cbMs > callbackBudgetMs) {
            ++deadlineMisses;
        }

        if (!outputWavPath.empty() && retrieved > 0) {
            size_t oldSz = outputInterleaved.size();
            outputInterleaved.resize(oldSz + retrieved * channels);
            for (size_t i = 0; i < retrieved; ++i) {
                for (size_t c = 0; c < channels; ++c) {
                    outputInterleaved[oldSz + i * channels + c] = outBuf[c][i];
                }
            }
        }

        if (retrieved < bufferFrames && inputOffset >= totalFrames) {
            break;
        }
    }

    if (!outputWavPath.empty()) {
        if (!writeWavFloat32(outputWavPath, outputInterleaved, sampleRate, channels)) {
            std::cerr << "Failed to write output WAV: " << outputWavPath << "\n";
            return 1;
        }
    }

    const double totalProcessingMs = std::accumulate(callbackTimesMs.begin(), callbackTimesMs.end(), 0.0);
    const double totalProcessingSec = totalProcessingMs / 1000.0;
    const double playbackDurationSec = static_cast<double>(outputFramesProduced) / sampleRate;
    const double avgCpuPct = (totalProcessingSec / playbackDurationSec) * 100.0;
    const double rtf = playbackDurationSec / totalProcessingSec;

    std::sort(callbackTimesMs.begin(), callbackTimesMs.end());
    const double minMs = callbackTimesMs.front();
    const double p50Ms = percentile(callbackTimesMs, 0.50);
    const double p95Ms = percentile(callbackTimesMs, 0.95);
    const double p99Ms = percentile(callbackTimesMs, 0.99);
    const double maxMs = callbackTimesMs.back();
    const double missPct = 100.0 * static_cast<double>(deadlineMisses) / callbackTimesMs.size();

    struct rusage ru {};
    getrusage(RUSAGE_SELF, &ru);
    const double maxRssMb = static_cast<double>(ru.ru_maxrss) / 1024.0;

    std::cout << std::fixed << std::setprecision(3)
              << "engine=" << engineArg
              << " buf=" << bufferFrames
              << " budget_ms=" << callbackBudgetMs
              << " start_delay_samples=" << startDelaySamples
              << " start_delay_ms=" << startDelayMs
              << " start_pad_ms=" << startPadMs
              << " callbacks=" << callbackTimesMs.size()
              << " total_s=" << totalProcessingSec
              << " playback_s=" << playbackDurationSec
              << " avg_cpu_pct=" << avgCpuPct
              << " rtf=" << rtf << "x"
              << " cb_min_ms=" << minMs
              << " cb_p50_ms=" << p50Ms
              << " cb_p95_ms=" << p95Ms
              << " cb_p99_ms=" << p99Ms
              << " cb_max_ms=" << maxMs
              << " misses=" << deadlineMisses
              << " miss_pct=" << missPct
              << " max_rss_mb=" << maxRssMb << "\n";

    return 0;
}
