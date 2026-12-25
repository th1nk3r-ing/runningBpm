// 编译：g++ -std=c++17 -O2 -I. -o sample_player_test sample_player_test.cpp && ./sample_player_test

#include "../core/SamplePlayer.hpp"
#include <cstdio>
#include <cmath>

int main() {
    constexpr int kSampleLen = 100;
    float pulse[kSampleLen];
    for (int i = 0; i < kSampleLen; ++i) {
        pulse[i] = std::sin(2.0f * 3.14159f * 440.0f * i / 48000.0f);
    }

    SamplePlayer player;
    player.Load(pulse, kSampleLen);

    float buf1[50] = {1.0f};
    player.Render(buf1, 50, 1.0f);
    bool allZero = true;
    for (int i = 0; i < 50; ++i) if (buf1[i] != 0.0f) allZero = false;
    printf("Test 1 (not playing → silence): %s\n", allZero ? "PASS" : "FAIL");

    player.Play();
    float buf2[50];
    player.Render(buf2, 50, 1.0f);
    bool hasSignal = false;
    for (int i = 0; i < 50; ++i) if (buf2[i] != 0.0f) hasSignal = true;
    printf("Test 2 (playing → has signal):  %s\n", hasSignal ? "PASS" : "FAIL");

    // Test 3：播放完毕后 Render 输出全零
    float buf3[100];
    player.Render(buf3, 100, 1.0f);
    // readPos=50：本次索引 0–49 仍有信号，索引 50–99 静音
    bool firstHalfSignal = false;
    bool secondHalfZero = true;
    for (int i = 0; i < 50; ++i) if (buf3[i] != 0.0f) firstHalfSignal = true;
    for (int i = 50; i < 100; ++i) if (buf3[i] != 0.0f) secondHalfZero = false;
    printf("Test 3 (end → auto silence):     %s\n",
           (firstHalfSignal && secondHalfZero) ? "PASS" : "FAIL");

    float buf4[10];
    player.Render(buf4, 10, 1.0f);
    bool finalZero = true;
    for (int i = 0; i < 10; ++i) if (buf4[i] != 0.0f) finalZero = false;
    printf("Test 4 (finished → silence):     %s\n", finalZero ? "PASS" : "FAIL");

    // 用两个独立 SamplePlayer 对比 gain，避免复音叠加干扰线性比较
    SamplePlayer unitGainPlayer;
    SamplePlayer halfGainPlayer;
    unitGainPlayer.Load(pulse, kSampleLen);
    halfGainPlayer.Load(pulse, kSampleLen);
    unitGainPlayer.Play();
    halfGainPlayer.Play();
    float buf5a[10], buf5b[10];
    unitGainPlayer.Render(buf5a, 10, 1.0f);
    halfGainPlayer.Render(buf5b, 10, 0.5f);
    bool gainWorks = true;
    for (int i = 0; i < 10; ++i) {
        if (std::abs(buf5b[i] - buf5a[i] * 0.5f) > 1e-7f) gainWorks = false;
    }
    printf("Test 5 (gain scaling):           %s\n", gainWorks ? "PASS" : "FAIL");

    const bool allPass = allZero && hasSignal && firstHalfSignal && secondHalfZero &&
            finalZero && gainWorks;
    printf("\n=== %s ===\n", allPass ? "ALL PASS" : "FAILURES DETECTED");
    return allPass ? 0 : 1;
}
