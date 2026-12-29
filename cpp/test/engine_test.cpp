// 编译：g++ -std=c++17 -O2 -I. -o engine_test engine_test.cpp && ./engine_test

#include "../core/AudioEngine.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>


int FirstSignalFrame(const std::vector<float>& audio) {
    for (size_t i = 0; i < audio.size(); ++i) {
        if (audio[i] != 0.0f) return static_cast<int>(i);
    }
    return -1;
}


std::vector<float> GenerateTickSample(int sampleRate, float durationSec = 0.05f) {
    int length = static_cast<int>(sampleRate * durationSec);
    std::vector<float> data(length);
    for (int i = 0; i < length; ++i) {
        float t = static_cast<float>(i) / sampleRate;
        float envelope = std::exp(-t * 60.0f);
        data[i] = std::sin(2.0f * 3.14159f * 880.0f * t) * envelope;
    }
    return data;
}


struct TickAnalysis {
    std::vector<int> tickFrames;
    double meanInterval = 0;
    double maxJitter = 0;
    int totalTicks = 0;
    int expectedTicks = 0;
};

TickAnalysis AnalyzeTicks(const float* audio, int numFrames, int sampleRate,
                          double bpm) {
    TickAnalysis result;

    // 计算 RMS 包络（窗口 2ms）
    int windowSize = sampleRate / 500;  // 2ms
    if (windowSize < 1) windowSize = 1;
    std::vector<float> envelope(numFrames, 0.0f);
    for (int i = 0; i < numFrames; ++i) {
        float sq = audio[i] * audio[i];
        // 滑动均值
        if (i == 0) {
            envelope[i] = sq;
        } else {
            envelope[i] = envelope[i-1] + (sq - envelope[i-1]) / windowSize;
        }
    }

    float envMax = 0.0f;
    for (int i = 0; i < numFrames; ++i)
        if (envelope[i] > envMax) envMax = envelope[i];
    float threshold = envMax * 0.01f;

    // 保守固定最小间隔，不按已知 BPM 的 1/4 拍长收紧
    int minGap = sampleRate / 100;  // 10ms

    bool inOnset = false;
    for (int i = windowSize; i < numFrames; ++i) {
        float rise = envelope[i] - envelope[i - windowSize];
        if (rise > threshold && !inOnset) {
            if (result.tickFrames.empty() ||
                i - result.tickFrames.back() >= minGap) {
                result.tickFrames.push_back(i);
            }
            inOnset = true;
        } else if (rise < threshold * 0.1f) {
            inOnset = false;
        }
    }

    result.totalTicks = static_cast<int>(result.tickFrames.size());
    result.expectedTicks = static_cast<int>(bpm * numFrames / (60.0 * sampleRate));

    if (result.tickFrames.size() > 1) {
        double sum = 0;
        double minInt = 1e9, maxInt = 0;
        for (size_t i = 1; i < result.tickFrames.size(); ++i) {
            double interval = result.tickFrames[i] - result.tickFrames[i - 1];
            sum += interval;
            if (interval < minInt) minInt = interval;
            if (interval > maxInt) maxInt = interval;
        }
        result.meanInterval = sum / (result.tickFrames.size() - 1);
        result.maxJitter = std::max(std::abs(result.meanInterval - minInt),
                                    std::abs(result.meanInterval - maxInt));
    }

    return result;
}

// 确定性检查不能证明线程归属，并发测试需在 TSan 下运行
bool TestDeferredClockUpdates() {
    constexpr float kImpulse[] = {1.0f};
    AudioEngine engine;
    engine.LoadSoundPack(kImpulse, 1, kImpulse, 0);
    engine.SetTickVolume(1.0);
    engine.SetSampleRate(24000);

    std::vector<float> firstBeat(24000, 0.0f);
    engine.Start(60.0);
    engine.OnAudioCallback(firstBeat.data(), static_cast<int>(firstBeat.size()));
    const int firstStartFrame = FirstSignalFrame(firstBeat);

    engine.Stop();
    std::vector<float> restartedBeat(12000, 0.0f);
    engine.Start(120.0);
    engine.OnAudioCallback(restartedBeat.data(), static_cast<int>(restartedBeat.size()));
    const int restartFrame = FirstSignalFrame(restartedBeat);
    engine.Stop();

    const bool passed = firstStartFrame == 23999 && restartFrame == 11999;
    printf("Deferred clock updates: first=%d (expected 23999), restart=%d (expected 11999): %s\n",
           firstStartFrame, restartFrame, passed ? "PASS" : "FAIL");
    return passed;
}

// 需在 TSan 下运行以验证 Clock 仍归回调线程所有
bool TestConcurrentClockControl() {
    AudioEngine engine;
    constexpr float tickA[] = {0.2f, -0.1f, 0.05f, 0.0f};
    constexpr float tickB[] = {0.3f, -0.2f, 0.1f, 0.0f, 0.05f, 0.0f};
    constexpr float chime[] = {0.1f, 0.05f, 0.0f, -0.02f};
    std::atomic<bool> render{true};
    std::atomic<bool> finiteOutput{true};
    std::atomic<int> callbackCount{0};
    engine.LoadSoundPack(tickA, 4, tickB, 6);
    engine.LoadChimeSamples(chime, 4);

    std::thread callbackThread([&] {
        float output[128];
        while (render.load(std::memory_order_relaxed)) {
            engine.OnAudioCallback(output, 128);
            for (float sample : output) {
                if (!std::isfinite(sample)) {
                    finiteOutput.store(false, std::memory_order_relaxed);
                }
            }
            callbackCount.fetch_add(1, std::memory_order_relaxed);
        }
    });

    while (callbackCount.load(std::memory_order_relaxed) == 0) {
        std::this_thread::yield();
    }

    for (int i = 0; i < 20000; ++i) {
        engine.SetSampleRate((i & 1) ? 44100 : 48000);
        engine.Start(120.0 + static_cast<double>(i % 61));
        if (i % 100 == 0) {
            engine.LoadSoundPack(tickB, 6, tickA, 4);
        }
        if (i % 7 == 0) engine.TriggerChime();
        if (i % 3 == 0) {
            engine.Pause();
            engine.Resume();
        } else {
            engine.Stop();
        }
    }

    render.store(false, std::memory_order_relaxed);
    callbackThread.join();
    engine.Stop();
    engine.SetSampleRate(24000);
    engine.Start(60.0);
    std::vector<float> finalBeat(24000, 0.0f);
    engine.OnAudioCallback(finalBeat.data(), static_cast<int>(finalBeat.size()));
    const int firstTick = FirstSignalFrame(finalBeat);
    engine.Stop();

    const bool finalSettingsApplied = firstTick == 23999;
    const bool passed = finiteOutput.load(std::memory_order_relaxed) && finalSettingsApplied;
    printf("Concurrent clock control: callbacks=%d, finite output=%s, final tick=%d (expected 23999): %s\n",
           callbackCount.load(std::memory_order_relaxed),
           finiteOutput.load(std::memory_order_relaxed) ? "yes" : "no",
           firstTick, passed ? "PASS" : "FAIL");
    return passed;
}

bool TestPauseDropsPendingChime() {
    AudioEngine engine;
    constexpr float chime[] = {0.5f, 0.25f, 0.0f};
    engine.LoadChimeSamples(chime, 3);
    engine.SetChimeVolume(1.0);
    engine.Start(120.0);
    engine.TriggerChime();
    engine.Pause();
    engine.TriggerChime();  // Triggers while paused are ignored.
    engine.Resume();

    float output[8]{};
    engine.OnAudioCallback(output, 8);
    bool silent = true;
    for (float sample : output) silent = silent && sample == 0.0f;
    engine.Stop();
    printf("Pause drops pending chime: %s\n", silent ? "PASS" : "FAIL");
    return silent;
}


struct LoadingTimelineContext {
    AudioEngine* engine = nullptr;
    std::uint64_t bufferStart = 0;
    std::vector<std::uint64_t> beatSeqs;
    std::vector<std::uint64_t> beatFrames;
    std::atomic<bool> inFirstBeat{false};
    std::atomic<bool> loaderStarted{false};
};

void RecordBeatAndBlockFirst(void* userData, std::uint64_t beatSeq,
                             std::uint64_t framePos, int /*sampleRate*/) {
    auto* ctx = static_cast<LoadingTimelineContext*>(userData);
    ctx->beatSeqs.push_back(beatSeq);
    ctx->beatFrames.push_back(framePos);
    if (beatSeq == 1) {
        ctx->inFirstBeat.store(true, std::memory_order_release);
        while (!ctx->loaderStarted.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        // 等 loader 真正进入 BeginSampleUpdate 置 loading_（此时它在等本回调退出）
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!ctx->engine->IsLoading() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::yield();
        }
    }
}

bool TestLoadingPreservesTimeline() {
    constexpr int kSampleRate = 24000;
    constexpr double kBpm = 60.0;
    constexpr int kBeatFrames = 24000;
    constexpr int kSkipFrames = 36000;  // 1.5 拍：加载静音期间越过一拍

    AudioEngine engine;
    constexpr float kTick[] = {1.0f};
    engine.LoadSoundPack(kTick, 1, kTick, 1);
    engine.SetTickVolume(1.0);
    engine.SetOutputGain(1.0);
    engine.SetSampleRate(kSampleRate);

    LoadingTimelineContext ctx;
    ctx.engine = &engine;
    engine.SetTickCallback(&RecordBeatAndBlockFirst, &ctx);

    // 大样本让加载窗口足够长，确保后续回调命中 TryEnter 拒绝路径
    std::vector<float> huge(2000000, 0.25f);
    std::vector<float> hugeLo(2000000, 0.25f);
    std::atomic<bool> loaderDone{false};
    std::thread loader([&] {
        while (!ctx.inFirstBeat.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        ctx.loaderStarted.store(true, std::memory_order_release);
        engine.LoadSoundPack(huge.data(), huge.size(), hugeLo.data(), hugeLo.size());
        loaderDone.store(true, std::memory_order_release);
    });

    engine.Start(kBpm);

    std::vector<float> firstChunk(kBeatFrames, 0.0f);
    std::vector<float> skipped(kSkipFrames, 0.0f);
    std::vector<float> afterLoad(kBeatFrames, 0.0f);
    ctx.bufferStart = 0;
    engine.OnAudioCallback(firstChunk.data(), kBeatFrames);

    ctx.bufferStart = kBeatFrames;
    engine.OnAudioCallback(skipped.data(), kSkipFrames);
    bool skippedSilent = true;
    for (float sample : skipped) skippedSilent = skippedSilent && sample == 0.0f;
    const bool noBeatWhileLoading = ctx.beatFrames.size() == 1;

    while (!loaderDone.load(std::memory_order_acquire)) std::this_thread::yield();
    loader.join();

    ctx.bufferStart = kBeatFrames + kSkipFrames;
    engine.OnAudioCallback(afterLoad.data(), kBeatFrames);
    const int firstSignalAfterLoad = FirstSignalFrame(afterLoad);

    const bool beatGridOk =
            ctx.beatFrames.size() == 2 &&
            ctx.beatSeqs[0] == 1 && ctx.beatFrames[0] == kBeatFrames - 1 &&
            ctx.beatSeqs[1] == 3 && ctx.beatFrames[1] == 3 * kBeatFrames - 1 &&
            ctx.beatFrames[1] >= ctx.bufferStart &&
            ctx.beatFrames[1] < ctx.bufferStart + kBeatFrames &&
            firstSignalAfterLoad == kBeatFrames * 3 - 1 - static_cast<int>(ctx.bufferStart);
    // 加载后原子 BPM 仍应在后续正常回调生效（保持相位：半拍处换速 → 剩余半拍按新拍长）
    engine.SetBpm(120.0);
    std::vector<float> faster(12000, 0.0f);
    ctx.bufferStart = kBeatFrames + kSkipFrames + kBeatFrames;
    engine.OnAudioCallback(faster.data(), 12000);
    const bool bpmApplied = ctx.beatFrames.size() == 3 &&
            ctx.beatSeqs[2] == 4 && ctx.beatFrames[2] == 89999;
    engine.Stop();

    const bool passed = skippedSilent && noBeatWhileLoading && beatGridOk && bpmApplied;
    printf("Loading preserves timeline: skippedSilent=%s noBeatWhileLoading=%s "
           "beatGrid=%s (beats=%zu, frames=[%llu,%llu]) bpmApplied=%s: %s\n",
           skippedSilent ? "yes" : "no", noBeatWhileLoading ? "yes" : "no",
           beatGridOk ? "yes" : "no", ctx.beatFrames.size(),
           ctx.beatFrames.size() > 0 ? static_cast<unsigned long long>(ctx.beatFrames[0]) : 0ULL,
           ctx.beatFrames.size() > 1 ? static_cast<unsigned long long>(ctx.beatFrames[1]) : 0ULL,
           bpmApplied ? "yes" : "no", passed ? "PASS" : "FAIL");
    return passed;
}

bool TestPauseStopsVoices() {
    constexpr int kSampleRate = 48000;
    constexpr int kBeatFrames = 48000;
    std::vector<float> longTick(200000, 0.5f);

    AudioEngine engine;
    engine.LoadSoundPack(longTick.data(), longTick.size(), longTick.data(), longTick.size());
    engine.SetTickVolume(1.0);
    engine.SetOutputGain(1.0);
    engine.SetSampleRate(kSampleRate);
    engine.Start(60.0);

    std::vector<float> beat1(kBeatFrames, 0.0f);
    engine.OnAudioCallback(beat1.data(), kBeatFrames);
    std::vector<float> tail(100, 0.0f);
    engine.OnAudioCallback(tail.data(), 100);
    const bool played = FirstSignalFrame(beat1) == kBeatFrames - 1 &&
                        FirstSignalFrame(tail) == 0;

    engine.Pause();
    std::vector<float> paused1(256, 0.0f);
    std::vector<float> paused2(128, 0.0f);
    engine.OnAudioCallback(paused1.data(), 256);
    engine.OnAudioCallback(paused2.data(), 128);
    bool pausedSilent = true;
    for (float sample : paused1) pausedSilent = pausedSilent && sample == 0.0f;
    for (float sample : paused2) pausedSilent = pausedSilent && sample == 0.0f;

    engine.Resume();
    std::vector<float> afterResume(100, 0.0f);
    engine.OnAudioCallback(afterResume.data(), 100);
    bool resumeSilent = true;
    for (float sample : afterResume) resumeSilent = resumeSilent && sample == 0.0f;

    // 走到第 2 拍触发新样本（当前已成功渲染 48000+100+100 帧）
    const int toBeat2 = 2 * kBeatFrames - (kBeatFrames + 100 + 100);
    std::vector<float> secondBeat(toBeat2, 0.0f);
    engine.OnAudioCallback(secondBeat.data(), toBeat2);
    const bool secondBeatPlays = FirstSignalFrame(secondBeat) == toBeat2 - 1;

    // 无回调的暂停（流直接停止）后 Resume 首帧仍必须清掉旧 voice
    std::vector<float> tail2(50, 0.0f);
    engine.OnAudioCallback(tail2.data(), 50);
    engine.Pause();
    engine.Resume();
    std::vector<float> afterSilentPause(64, 0.0f);
    engine.OnAudioCallback(afterSilentPause.data(), 64);
    bool silentPauseOk = true;
    for (float sample : afterSilentPause) silentPauseOk = silentPauseOk && sample == 0.0f;

    // 再验证下一拍仍能正常出声（已成功渲染 96000+50+64 帧）
    const int toBeat3 = 3 * kBeatFrames - (2 * kBeatFrames + 50 + 64);
    std::vector<float> thirdBeat(toBeat3, 0.0f);
    engine.OnAudioCallback(thirdBeat.data(), toBeat3);
    const bool thirdBeatPlays = FirstSignalFrame(thirdBeat) == toBeat3 - 1;
    engine.Stop();

    const bool passed = played && pausedSilent && resumeSilent &&
                        secondBeatPlays && silentPauseOk && thirdBeatPlays;
    printf("Pause stops voices: played=%s pausedSilent=%s resumeSilent=%s "
           "secondBeat=%s silentPause=%s thirdBeat=%s: %s\n",
           played ? "yes" : "no", pausedSilent ? "yes" : "no",
           resumeSilent ? "yes" : "no", secondBeatPlays ? "yes" : "no",
           silentPauseOk ? "yes" : "no", thirdBeatPlays ? "yes" : "no",
           passed ? "PASS" : "FAIL");
    return passed;
}


struct BeatFrames {
    std::vector<std::uint64_t> frames;
};

void RecordBeat(void* userData, std::uint64_t /*beatSeq*/,
                std::uint64_t framePos, int /*sampleRate*/) {
    static_cast<BeatFrames*>(userData)->frames.push_back(framePos);
}

/** hi/lo 用符号相反的常量样本，按拍首帧的正负号判定这一拍是重还是轻。 */
bool TestAccentPattern() {
    constexpr int kSampleRate = 48000;
    constexpr double kBPM = 300.0;
    constexpr int kBeatFrames = 9600;
    constexpr int kBeats = 8;
    constexpr int kFrames = kBeatFrames * kBeats;
    const char* expected[] = {"HHHHHHHH", "LLLLLLLL", "HLHLHLHL",
                              "LHLHLHLH", "HLLLHLLL", "LHHHLHHH"};

    std::vector<float> hi(kBeatFrames, 0.5f);
    std::vector<float> lo(kBeatFrames, -0.5f);

    AudioEngine engine;
    engine.LoadSoundPack(hi.data(), hi.size(), lo.data(), lo.size());
    engine.SetTickVolume(1.0);
    engine.SetOutputGain(1.0);

    bool ok = true;
    for (int mode = 0; mode < 6; ++mode) {
        BeatFrames beats;
        engine.SetAccentMode(mode);
        engine.SetTickCallback(&RecordBeat, &beats);
        engine.Start(kBPM);

        std::vector<float> audio(kFrames, 0.0f);
        engine.OnAudioCallback(audio.data(), kFrames);
        engine.Stop();
        engine.SetTickCallback(nullptr, nullptr);

        std::string got;
        for (std::uint64_t frame : beats.frames) {
            got.push_back(audio[frame] > 0.0f ? 'H' : 'L');
        }
        const bool pass = got == expected[mode];
        printf("Accent mode %d: %s (expect %s, got %s)\n",
               mode, pass ? "PASS" : "FAIL", expected[mode], got.c_str());
        ok = ok && pass;
    }
    return ok;
}


int main() {
    const bool clockUpdatesOk = TestDeferredClockUpdates();
    const bool concurrentClockControlOk = TestConcurrentClockControl();
    const bool pauseDropsChimeOk = TestPauseDropsPendingChime();
    const bool loadingTimelineOk = TestLoadingPreservesTimeline();
    const bool pauseStopsVoicesOk = TestPauseStopsVoices();
    const bool accentPatternOk = TestAccentPattern();
    constexpr int kSampleRate = 48000;
    constexpr double kBPM = 150.0;
    constexpr int kDurationSec = 10;
    constexpr int kNumFrames = kSampleRate * kDurationSec;
    constexpr int kBufferSize = 256;

    auto tickData = GenerateTickSample(kSampleRate);
    printf("Tick sample: %zu frames (%.1f ms)\n",
           tickData.size(), tickData.size() * 1000.0 / kSampleRate);

    AudioEngine engine;
    engine.LoadSoundPack(tickData.data(), tickData.size(), tickData.data(), 0);
    engine.Start(kBPM);

    std::vector<float> audio(kNumFrames);
    int framesGenerated = 0;

    while (framesGenerated < kNumFrames) {
        int chunk = std::min(kBufferSize, kNumFrames - framesGenerated);
        engine.OnAudioCallback(audio.data() + framesGenerated, chunk);
        framesGenerated += chunk;
    }

    engine.Stop();

    auto analysis = AnalyzeTicks(audio.data(), kNumFrames, kSampleRate, kBPM);

    printf("\n--- Tick Analysis ---\n");
    printf("BPM:                %.1f\n", kBPM);
    printf("Duration:           %d seconds\n", kDurationSec);
    printf("Expected ticks:     %d\n", analysis.expectedTicks);
    printf("Detected ticks:     %d\n", analysis.totalTicks);
    printf("Mean interval:      %.2f samples (%.4f sec)\n",
           analysis.meanInterval, analysis.meanInterval / kSampleRate);
    printf("Expected interval:  %.2f samples\n", 60.0 * kSampleRate / kBPM);

    // 打印前几个和间隔信息
    printf("\nFirst 5 tick frames:\n");
    for (int i = 0; i < std::min(5, analysis.totalTicks); ++i) {
        double sec = analysis.tickFrames[i] / static_cast<double>(kSampleRate);
        printf("  tick %d: frame %d (%.3fs)\n", i + 1, analysis.tickFrames[i], sec);
    }

    int tickDiff = std::abs(analysis.totalTicks - analysis.expectedTicks);
    bool countOk = tickDiff <= 1;
    bool jitterOk = analysis.maxJitter < 2.0;

    printf("\nTick count: %d (expected %d), diff=%d (≤1: %s)\n",
           analysis.totalTicks, analysis.expectedTicks,
           tickDiff, countOk ? "OK" : "FAIL");
    printf("Max jitter: %.4f samples (< 2: %s)\n",
           analysis.maxJitter, jitterOk ? "PASS" : "FAIL");

    const bool allPass = countOk && jitterOk && clockUpdatesOk &&
                         concurrentClockControlOk && pauseDropsChimeOk &&
                         loadingTimelineOk && pauseStopsVoicesOk && accentPatternOk;
    printf("\n=== %s ===\n", allPass ? "ALL PASS" : "FAILURES DETECTED");
    return allPass ? 0 : 1;
}
