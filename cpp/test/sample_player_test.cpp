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
    for (int i = 0; i < 50; ++i) buf1[i] = player.ReadOne();
    bool allZero = true;
    for (int i = 0; i < 50; ++i) if (buf1[i] != 0.0f) allZero = false;
    printf("Test 1 (not playing → silence): %s\n", allZero ? "PASS" : "FAIL");

    player.Play();
    float buf2[50];
    for (int i = 0; i < 50; ++i) buf2[i] = player.ReadOne();
    bool hasSignal = false;
    for (int i = 0; i < 50; ++i) if (buf2[i] != 0.0f) hasSignal = true;
    printf("Test 2 (playing → has signal):  %s\n", hasSignal ? "PASS" : "FAIL");

    // Test 3：播放完毕后输出全零
    float buf3[100];
    for (int i = 0; i < 100; ++i) buf3[i] = player.ReadOne();
    // readPos=50：本次索引 0–49 仍有信号，索引 50–99 静音
    bool firstHalfSignal = false;
    bool secondHalfZero = true;
    for (int i = 0; i < 50; ++i) if (buf3[i] != 0.0f) firstHalfSignal = true;
    for (int i = 50; i < 100; ++i) if (buf3[i] != 0.0f) secondHalfZero = false;
    printf("Test 3 (end → auto silence):     %s\n",
           (firstHalfSignal && secondHalfZero) ? "PASS" : "FAIL");

    float buf4[10];
    for (int i = 0; i < 10; ++i) buf4[i] = player.ReadOne();
    bool finalZero = true;
    for (int i = 0; i < 10; ++i) if (buf4[i] != 0.0f) finalZero = false;
    printf("Test 4 (finished → silence):     %s\n", finalZero ? "PASS" : "FAIL");

    // Test 5：多 voice 叠加，Stop 清空所有 voice
    constexpr float kConstant[] = {1.0f, 0.0f};
    player.Load(kConstant, 2);
    player.Play();
    player.Play();
    const float mixed = player.ReadOne();
    const bool multiVoiceOk = (mixed == 2.0f);
    player.Stop();
    const float stopped = player.ReadOne();
    const bool stopOk = (stopped == 0.0f);
    printf("Test 5 (multi voice sum):        %s\n", multiVoiceOk ? "PASS" : "FAIL");
    printf("Test 6 (Stop clears voices):     %s\n", stopOk ? "PASS" : "FAIL");

    const bool allPass = allZero && hasSignal && firstHalfSignal && secondHalfZero &&
            finalZero && multiVoiceOk && stopOk;
    printf("\n=== %s ===\n", allPass ? "ALL PASS" : "FAILURES DETECTED");
    return allPass ? 0 : 1;
}
