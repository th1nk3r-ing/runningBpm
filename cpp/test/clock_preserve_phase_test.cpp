// 编译：g++ -std=c++17 -O2 -o clock_preserve_phase_test clock_preserve_phase_test.cpp

#include "../core/Clock.hpp"
#include <cstdio>
#include <cmath>

static int gFails = 0;

#define EXPECT_NEAR(a, b, eps, label) do { \
    double _a = (a), _b = (b); \
    bool ok = std::abs(_a - _b) < (eps); \
    printf("  %s: %s (got %.6f, expected %.6f)\n", label, ok ? "PASS" : "FAIL", _a, _b); \
    if (!ok) gFails++; \
} while (0)

int main() {
    constexpr int kSR = 48000;

    printf("[Test 1] PreservePhase keeps phase percentage during BPM change\n");
    {
        Clock c(kSR);
        c.SetBPM(120.0);
        for (int i = 0; i < 12000; ++i) c.Advance();
        double beforeRemaining = c.GetFramesToNextTick();
        EXPECT_NEAR(beforeRemaining, 12000.0, 1e-9, "before: remaining=12000");

        c.SetBPMPreservePhase(100.0);
        double afterRemaining = c.GetFramesToNextTick();
        EXPECT_NEAR(afterRemaining, 14400.0, 1e-6, "after: remaining=14400 (50% of 28800)");
    }

    printf("[Test 2] SetBPM resets phase to full framesPerTick\n");
    {
        Clock c(kSR);
        c.SetBPM(120.0);
        for (int i = 0; i < 12000; ++i) c.Advance();
        c.SetBPM(100.0);
        double remaining = c.GetFramesToNextTick();
        EXPECT_NEAR(remaining, 28800.0, 1e-6, "after SetBPM: remaining=28800");
    }

    // 100 秒里每 100ms 步进 0.5 BPM（在 119~121 间往返，模拟用户长按 + 控件回调），
    // 总 tick 数应接近 mean BPM * 100 / 60，误差 < 0.5%
    printf("[Test 3] Frequent micro-adjust (preserve-phase) keeps tick rate stable\n");
    {
        Clock c(kSR);
        c.SetBPM(120.0);
        int totalFrames = kSR * 100;
        int adjustEveryN = kSR / 10;
        int tickCount = 0;
        double bpm = 120.0;
        int sign = 1;
        for (int i = 0; i < totalFrames; ++i) {
            if (i > 0 && i % adjustEveryN == 0) {
                bpm += 0.5 * sign;
                if (bpm > 121.0 || bpm < 119.0) sign = -sign;
                c.SetBPMPreservePhase(bpm);
            }
            if (c.Advance()) tickCount++;
        }
        // 平均 BPM ≈ 120，100 秒应有 ~200 ticks
        double expected = 200.0;
        double err = std::abs(tickCount - expected) / expected;
        printf("  ticks=%d (expected ~200), error=%.2f%% : %s\n",
               tickCount, err * 100.0,
               err < 0.005 ? "PASS" : "FAIL");
        if (err >= 0.005) gFails++;
    }

    printf("[Test 4] Clock(0) falls back to default sample rate\n");
    {
        Clock c(0);
        EXPECT_NEAR(c.GetFramesToNextTick(), 16000.0, 1e-6, "fallback 48000/180 -> fpt=16000");
        c.SetBPMPreservePhase(120.0);
        EXPECT_NEAR(c.GetFramesToNextTick(), 24000.0, 1e-6, "preserve-phase from 100% remaining");
    }

    printf("[Test 5] SetSampleRate keeps phase ratio\n");
    {
        Clock c(kSR);
        c.SetBPM(120.0);
        for (int i = 0; i < 12000; ++i) c.Advance();
        EXPECT_NEAR(c.GetFramesToNextTick(), 12000.0, 1e-6, "before: remaining=12000 (50%)");

        c.SetSampleRate(96000);
        EXPECT_NEAR(c.GetFramesToNextTick(), 24000.0, 1e-6, "after 48k->96k: remaining=24000 (50% of 48000)");

        c.SetSampleRate(0);
        EXPECT_NEAR(c.GetFramesToNextTick(), 24000.0, 1e-6, "invalid sample rate ignored");
    }

    printf("\n=== %s (%d failures) ===\n", gFails == 0 ? "PASS" : "FAIL", gFails);
    return gFails == 0 ? 0 : 1;
}
