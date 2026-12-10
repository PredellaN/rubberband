#include "signalsmith-stretch/signalsmith-stretch.h"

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

namespace {

// Constant +8% tempo with keylock (matches Mixxx +8% deck speed)
double tempoBendMult(double /*tSec*/) {
    return 1.08;
}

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

} // namespace

int main(int argc, char **argv) {
    if (argc != 7) {
        std::cerr << "Usage: " << argv[0]
                  << " <input.f32> <sample_rate> <channels> <buffer_frames> <signalsmith|signalsmith-cheap> <output.wav>\n";
        return 1;
    }

    const std::string inputPath = argv[1];
    const uint32_t sampleRate = static_cast<uint32_t>(std::stoul(argv[2]));
    const uint16_t channels = static_cast<uint16_t>(std::stoul(argv[3]));
    const size_t bufferFrames = static_cast<size_t>(std::stoul(argv[4]));
    const std::string engineArg = argv[5];
    const std::string outputWavPath = argv[6];

    bool useCheaper = false;
    if (engineArg == "signalsmith-cheap") {
        useCheaper = true;
    } else if (engineArg != "signalsmith") {
        std::cerr << "Invalid engine: " << engineArg
                  << " (expected signalsmith or signalsmith-cheap)\n";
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

    signalsmith::stretch::SignalsmithStretch<float> stretch;
    if (useCheaper) {
        stretch.presetCheaper(channels, static_cast<float>(sampleRate));
    } else {
        stretch.presetDefault(channels, static_cast<float>(sampleRate), false);
    }

    const int inLat = stretch.inputLatency();
    const int outLat = stretch.outputLatency();

    const size_t maxInputChunk = static_cast<size_t>(std::ceil(bufferFrames * 1.15)) + 64;
    std::vector<std::vector<float>> inBuf(channels, std::vector<float>(std::max(bufferFrames, maxInputChunk), 0.0f));
    std::vector<std::vector<float>> outBuf(channels, std::vector<float>(bufferFrames, 0.0f));
    std::vector<float *> inPtrs(channels);
    std::vector<float *> outPtrs(channels);
    for (size_t c = 0; c < channels; ++c) {
        inPtrs[c] = inBuf[c].data();
        outPtrs[c] = outBuf[c].data();
    }

    // Prime stretcher with inputLatency zeroes so processing time starts at sample 0
    if (inLat > 0) {
        std::vector<std::vector<float>> zeroBuf(channels, std::vector<float>(static_cast<size_t>(inLat), 0.0f));
        std::vector<float *> zeroPtrs(channels);
        for (size_t c = 0; c < channels; ++c) {
            zeroPtrs[c] = zeroBuf[c].data();
        }
        stretch.process(zeroPtrs.data(), inLat, outPtrs.data(), 0);
    }

    const double callbackBudgetMs = static_cast<double>(bufferFrames) * 1000.0 / sampleRate;
    std::vector<double> callbackTimesMs;
    callbackTimesMs.reserve((totalFrames + outLat) / bufferFrames + 16);

    std::vector<float> outputInterleaved;
    outputInterleaved.reserve(totalSamples + 65536);

    const size_t targetOutputFrames = static_cast<size_t>(std::floor(static_cast<double>(totalFrames) / 1.08));
    size_t inputOffset = 0;
    size_t discardRemaining = static_cast<size_t>(outLat);
    size_t outputFramesProduced = 0;
    size_t deadlineMisses = 0;
    double inputAccum = 0.0;

    while (outputFramesProduced < targetOutputFrames) {
        const auto cbStart = std::chrono::steady_clock::now();

        double tOutSec = (static_cast<double>(outputFramesProduced) + 0.5 * static_cast<double>(bufferFrames)) / sampleRate;
        double tempoMult = tempoBendMult(tOutSec);
        inputAccum += static_cast<double>(bufferFrames) * tempoMult;
        size_t inputCount = static_cast<size_t>(std::floor(inputAccum));
        inputAccum -= static_cast<double>(inputCount);

        size_t availInput = (inputOffset < totalFrames) ? (totalFrames - inputOffset) : 0;
        size_t toCopy = std::min(inputCount, availInput);
        if (toCopy > 0) {
            deinterleave(&inputInterleaved[inputOffset * channels], inBuf, toCopy, channels);
        }
        if (toCopy < inputCount) {
            for (size_t c = 0; c < channels; ++c) {
                std::fill(inBuf[c].begin() + toCopy, inBuf[c].begin() + inputCount, 0.0f);
            }
        }

        stretch.process(inPtrs.data(), static_cast<int>(inputCount),
                        outPtrs.data(), static_cast<int>(bufferFrames));

        inputOffset += toCopy;

        const auto cbEnd = std::chrono::steady_clock::now();
        const double cbMs = std::chrono::duration<double, std::milli>(cbEnd - cbStart).count();
        callbackTimesMs.push_back(cbMs);
        if (cbMs > callbackBudgetMs) ++deadlineMisses;

        size_t startIdx = 0;
        if (discardRemaining > 0) {
            size_t skip = std::min(discardRemaining, bufferFrames);
            discardRemaining -= skip;
            startIdx = skip;
        }
        size_t keep = std::min(bufferFrames - startIdx, targetOutputFrames - outputFramesProduced);
        if (keep > 0) {
            size_t oldSz = outputInterleaved.size();
            outputInterleaved.resize(oldSz + keep * channels);
            for (size_t i = 0; i < keep; ++i) {
                for (size_t c = 0; c < channels; ++c) {
                    outputInterleaved[oldSz + i * channels + c] = outBuf[c][startIdx + i];
                }
            }
            outputFramesProduced += keep;
        }
    }

    if (!writeWavFloat32(outputWavPath, outputInterleaved, sampleRate, channels)) {
        std::cerr << "Failed to write output WAV: " << outputWavPath << "\n";
        return 1;
    }

    const double totalProcessingMs = std::accumulate(callbackTimesMs.begin(), callbackTimesMs.end(), 0.0);
    const double totalProcessingSec = totalProcessingMs / 1000.0;
    const double playbackDurationSec = static_cast<double>(outputFramesProduced) / sampleRate;
    const double avgCpuPct = (totalProcessingSec / playbackDurationSec) * 100.0;
    const double maxMs = *std::max_element(callbackTimesMs.begin(), callbackTimesMs.end());

    struct rusage ru {};
    getrusage(RUSAGE_SELF, &ru);
    const double maxRssMb = static_cast<double>(ru.ru_maxrss) / 1024.0;

    std::cout << std::fixed << std::setprecision(3)
              << "engine=" << engineArg
              << " buf=" << bufferFrames
              << " budget_ms=" << callbackBudgetMs
              << " avg_cpu_pct=" << avgCpuPct
              << " cb_max_ms=" << maxMs
              << " misses=" << deadlineMisses
              << " callbacks=" << callbackTimesMs.size()
              << " max_rss_mb=" << maxRssMb << "\n";

    return 0;
}
