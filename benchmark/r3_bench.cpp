#include "RubberBandStretcher.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

using RubberBand::RubberBandStretcher;

namespace {

/**
 * Write interleaved float32 samples to a standard 32-bit IEEE float WAV file.
 */
bool writeWavFloat32(const std::string &path,
                     const std::vector<float> &interleaved,
                     uint32_t sampleRate,
                     uint16_t channels) {
    std::ofstream out(path, std::ios::binary);
    if (!out) {
        return false;
    }

    uint32_t dataBytes = static_cast<uint32_t>(interleaved.size() * sizeof(float));
    uint32_t riffSize = 36 + dataBytes;
    uint16_t audioFormat = 3; // IEEE float
    uint16_t bitsPerSample = 32;
    uint16_t blockAlign = channels * (bitsPerSample / 8);
    uint32_t byteRate = sampleRate * blockAlign;
    uint32_t fmtSize = 16;

    auto writeU32 = [&](uint32_t v) { out.write(reinterpret_cast<const char *>(&v), 4); };
    auto writeU16 = [&](uint16_t v) { out.write(reinterpret_cast<const char *>(&v), 2); };

    out.write("RIFF", 4);
    writeU32(riffSize);
    out.write("WAVE", 4);

    out.write("fmt ", 4);
    writeU32(fmtSize);
    writeU16(audioFormat);
    writeU16(channels);
    writeU32(sampleRate);
    writeU32(byteRate);
    writeU16(blockAlign);
    writeU16(bitsPerSample);

    out.write("data", 4);
    writeU32(dataBytes);
    out.write(reinterpret_cast<const char *>(interleaved.data()), dataBytes);

    return out.good();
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

void appendInterleaved(const std::vector<std::vector<float>> &src,
                       size_t frames,
                       size_t channels,
                       std::vector<float> &out) {
    size_t oldSize = out.size();
    out.resize(oldSize + frames * channels);
    for (size_t i = 0; i < frames; ++i) {
        for (size_t c = 0; c < channels; ++c) {
            out[oldSize + i * channels + c] = src[c][i];
        }
    }
}

void drainAvailable(RubberBandStretcher &stretcher,
                    size_t channels,
                    std::vector<std::vector<float>> &outBuf,
                    std::vector<float *> &outPtrs,
                    std::vector<float> &outInterleaved) {
    int avail = stretcher.available();
    while (avail > 0) {
        size_t chunk = static_cast<size_t>(avail);
        if (chunk > outBuf[0].size()) {
            for (size_t c = 0; c < channels; ++c) {
                outBuf[c].resize(chunk);
                outPtrs[c] = outBuf[c].data();
            }
        }
        size_t retrieved = stretcher.retrieve(outPtrs.data(), chunk);
        if (retrieved == 0) {
            break;
        }
        appendInterleaved(outBuf, retrieved, channels, outInterleaved);
        avail = stretcher.available();
    }
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 8) {
        std::cerr << "Usage: " << argv[0]
                  << " <input.f32> <output.wav> <sample_rate> <channels> <tempo_mult> <r3|r3-short> <offline|realtime>\n";
        return 1;
    }

    const std::string inputPath = argv[1];
    const std::string outputPath = argv[2];
    const uint32_t sampleRate = static_cast<uint32_t>(std::stoul(argv[3]));
    const uint16_t channels = static_cast<uint16_t>(std::stoul(argv[4]));
    const double tempoMult = std::stod(argv[5]);
    const std::string engineArg = argv[6];
    const std::string modeArg = argv[7];

    const double timeRatio = 1.0 / tempoMult;
    const double pitchScale = 1.0; // keylock enabled

    RubberBandStretcher::Options options = RubberBandStretcher::OptionEngineFiner;
    if (engineArg == "r3-short") {
        options |= RubberBandStretcher::OptionWindowShort;
    } else if (engineArg != "r3") {
        std::cerr << "Invalid engine: " << engineArg << " (expected r3 or r3-short)\n";
        return 1;
    }

    const bool realtime = (modeArg == "realtime");
    if (realtime) {
        options |= RubberBandStretcher::OptionProcessRealTime;
    } else if (modeArg != "offline") {
        std::cerr << "Invalid mode: " << modeArg << " (expected offline or realtime)\n";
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

    const size_t blockSize = 1024;
    std::vector<std::vector<float>> inBuf(channels, std::vector<float>(blockSize, 0.0f));
    std::vector<std::vector<float>> outBuf(channels, std::vector<float>(blockSize * 4, 0.0f));
    std::vector<const float *> inPtrs(channels);
    std::vector<float *> outPtrs(channels);
    for (size_t c = 0; c < channels; ++c) {
        inPtrs[c] = inBuf[c].data();
        outPtrs[c] = outBuf[c].data();
    }

    std::vector<float> outputInterleaved;
    outputInterleaved.reserve(static_cast<size_t>(totalSamples * timeRatio) + 65536);

    const auto startTime = std::chrono::steady_clock::now();

    RubberBandStretcher stretcher(sampleRate, channels, options, timeRatio, pitchScale);
    stretcher.setMaxProcessSize(blockSize);

    if (!realtime) {
        // Offline pass 1: study
        for (size_t offset = 0; offset < totalFrames; offset += blockSize) {
            size_t count = std::min(blockSize, totalFrames - offset);
            bool isFinal = (offset + count >= totalFrames);
            deinterleave(&inputInterleaved[offset * channels], inBuf, count, channels);
            stretcher.study(inPtrs.data(), count, isFinal);
        }

        // Offline pass 2: process
        for (size_t offset = 0; offset < totalFrames; offset += blockSize) {
            size_t count = std::min(blockSize, totalFrames - offset);
            bool isFinal = (offset + count >= totalFrames);
            deinterleave(&inputInterleaved[offset * channels], inBuf, count, channels);
            stretcher.process(inPtrs.data(), count, isFinal);
            drainAvailable(stretcher, channels, outBuf, outPtrs, outputInterleaved);
        }
        drainAvailable(stretcher, channels, outBuf, outPtrs, outputInterleaved);
    } else {
        // Real-time mode: feed preferred start pad, then process blocks
        size_t pad = stretcher.getPreferredStartPad();
        if (pad > 0) {
            std::vector<std::vector<float>> padBuf(channels, std::vector<float>(blockSize, 0.0f));
            std::vector<const float *> padPtrs(channels);
            for (size_t c = 0; c < channels; ++c) {
                padPtrs[c] = padBuf[c].data();
            }
            size_t remaining = pad;
            while (remaining > 0) {
                size_t chunk = std::min(blockSize, remaining);
                stretcher.process(padPtrs.data(), chunk, false);
                drainAvailable(stretcher, channels, outBuf, outPtrs, outputInterleaved);
                remaining -= chunk;
            }
        }

        for (size_t offset = 0; offset < totalFrames; offset += blockSize) {
            size_t count = std::min(blockSize, totalFrames - offset);
            bool isFinal = (offset + count >= totalFrames);
            deinterleave(&inputInterleaved[offset * channels], inBuf, count, channels);
            stretcher.process(inPtrs.data(), count, isFinal);
            drainAvailable(stretcher, channels, outBuf, outPtrs, outputInterleaved);
        }
        drainAvailable(stretcher, channels, outBuf, outPtrs, outputInterleaved);
    }

    const auto endTime = std::chrono::steady_clock::now();
    const double elapsedSec = std::chrono::duration<double>(endTime - startTime).count();

    if (!writeWavFloat32(outputPath, outputInterleaved, sampleRate, channels)) {
        std::cerr << "Failed to write output WAV: " << outputPath << "\n";
        return 1;
    }

    const double inputDurationSec = static_cast<double>(totalFrames) / sampleRate;
    const double outputDurationSec = static_cast<double>(outputInterleaved.size() / channels) / sampleRate;
    const double realtimeFactor = inputDurationSec / elapsedSec;

    std::cout << std::fixed << std::setprecision(3)
              << "engine=" << engineArg
              << " mode=" << modeArg
              << " input_s=" << inputDurationSec
              << " output_s=" << outputDurationSec
              << " elapsed_s=" << elapsedSec
              << " elapsed_ms=" << (elapsedSec * 1000.0)
              << " rtf=" << realtimeFactor << "x\n";

    return 0;
}
