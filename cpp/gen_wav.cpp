/** WAV 资源生成器 — tick 输出到 android/app/src/main/assets/sounds/default/，chime 输出到 android/app/src/main/assets/。
 *  编译运行：cd cpp && g++ -std=c++17 -O2 -I. -o gen_wav gen_wav.cpp && ./gen_wav */

#include "core/Constants.hpp"
#include "core/WavLoader.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {

std::vector<uint8_t> GenerateWav(const std::vector<float>& samples, int sampleRate) {
    std::vector<int16_t> pcm(samples.size());
    for (size_t i = 0; i < samples.size(); ++i) {
        float s = std::max(-1.0f, std::min(1.0f, samples[i]));
        pcm[i] = static_cast<int16_t>(s * 32767.0f);
    }

    uint32_t dataSize = static_cast<uint32_t>(pcm.size() * 2);
    uint32_t fileSize = 36 + dataSize;

    std::vector<uint8_t> wav(44 + dataSize);
    size_t pos = 0;

    auto write32 = [&](uint32_t v) {
        wav[pos++] = static_cast<uint8_t>(v);
        wav[pos++] = static_cast<uint8_t>(v >> 8);
        wav[pos++] = static_cast<uint8_t>(v >> 16);
        wav[pos++] = static_cast<uint8_t>(v >> 24);
    };
    auto write16 = [&](uint16_t v) {
        wav[pos++] = static_cast<uint8_t>(v);
        wav[pos++] = static_cast<uint8_t>(v >> 8);
    };

    write32(0x46464952); // "RIFF"
    write32(fileSize);
    write32(0x45564157); // "WAVE"
    write32(0x20746D66); // "fmt "
    write32(16);         // chunk size
    write16(1);          // PCM
    write16(1);          // mono
    write32(sampleRate);
    write32(sampleRate * 2); // byte rate
    write16(2);              // block align
    write16(16);             // bits per sample
    write32(0x61746164); // "data"
    write32(dataSize);

    for (size_t i = 0; i < pcm.size(); ++i) {
        write16(static_cast<uint16_t>(pcm[i]));
    }

    return wav;
}

}  // namespace

int main() {
    constexpr int kSampleRate = beat::kDefaultSampleRate;

    auto tickHi = WavGenerator::MakeWoodTick(kSampleRate, true);
    auto wavHi = GenerateWav(tickHi, kSampleRate);

    auto tickLo = WavGenerator::MakeWoodTick(kSampleRate, false);
    auto wavLo = GenerateWav(tickLo, kSampleRate);

    int chimeLen = static_cast<int>(kSampleRate * 0.15f);
    std::vector<float> chime(chimeLen);
    for (int i = 0; i < chimeLen; ++i) {
        float t = static_cast<float>(i) / kSampleRate;
        chime[i] = (std::sin(2.0f * 3.14159265f * 660.0f * t)
                  + std::sin(2.0f * 3.14159265f * 880.0f * t)) * 0.5f
                  * std::exp(-t * 15.0f);
    }
    auto wavChime = GenerateWav(chime, kSampleRate);

    auto writeFile = [](const std::string& path, const std::vector<uint8_t>& data) {
        std::ofstream f(path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(data.data()), data.size());
        f.close();
        if (!f) {
            fprintf(stderr, "Failed to write %s\n", path.c_str());
            return false;
        }
        printf("Wrote %s: %zu bytes\n", path.c_str(), data.size());
        return true;
    };

    std::string outDir = "../android/app/src/main/assets/sounds/default";
    const bool wroteHi = writeFile(outDir + "/tick_hi.wav", wavHi);
    const bool wroteLo = writeFile(outDir + "/tick_lo.wav", wavLo);
    const bool wroteChime = writeFile("../android/app/src/main/assets/chime.wav", wavChime);

    if (!wroteHi || !wroteLo || !wroteChime) return 1;

    printf("\nDone.\n");
    return 0;
}
