// 编译：g++ -std=c++17 -O2 -I../.. -o cadence_detector_test cadence_detector_test.cpp

#include "../core/CadenceDetector.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <limits>
#include <random>
#include <vector>

namespace {

int g_failures = 0;

struct HistorySnapshot {
    std::array<float, cadence::CadenceDetector::kHistorySize> values{};
    int valid = 0;
};

HistorySnapshot TakeHistory(const cadence::CadenceDetector& detector) {
    HistorySnapshot snapshot;
    snapshot.valid = detector.CopyHistory(snapshot.values.data(),
                                          cadence::CadenceDetector::kHistorySize);
    return snapshot;
}

bool SameHistory(const HistorySnapshot& a, const HistorySnapshot& b) {
    return a.values == b.values && a.valid == b.valid;
}

void Check(const char* name, bool ok, const char* detail = "") {
    std::printf("[%s] %s %s\n", ok ? "PASS" : "FAIL", name, detail);
    if (!ok) ++g_failures;
}

constexpr double kTwoPi = 6.28318530717958647692;
constexpr std::int64_t kSecondNs = 1000000000LL;

struct Signal {
    double spmStart = 180.0;
    double spmEnd = -1.0;          // <0 表示不变速
    double rampStartSec = 0.0;
    double rampEndSec = 0.0;
    double impactAmp = 6.0;
    double swingAmp = 2.0;
    double noiseAmp = 0.15;
    double skipAtSec = -1.0;       // 该时刻所在的一拍不产生冲击
    double spuriousDelaySec = -1.0; // 相对步点的额外冲击时刻
    int spuriousEvery = 0; // 每 N 拍注入一次
    std::mt19937 rng{2024};

    double SpmAt(double t) const {
        if (spmEnd <= 0.0) return spmStart;
        double u = (t - rampStartSec) / std::max(1e-6, rampEndSec - rampStartSec);
        u = std::clamp(u, 0.0, 1.0);
        return spmStart + (spmEnd - spmStart) * u;
    }

    double Sample(double t, double ageSec, bool isSpuriousCycle, bool skipImpact) {
        const double swing = swingAmp * std::sin(kTwoPi * 1.5 * t);
        const double drift = 0.5 * std::sin(kTwoPi * 0.5 * t);

        double impact = 0.0;
        if (!skipImpact && ageSec < 0.10) {
            impact += impactAmp * std::exp(-ageSec / 0.02) * std::sin(kTwoPi * 12.0 * ageSec);
        }
        if (spuriousDelaySec > 0.0 && isSpuriousCycle) {
            const double age = ageSec - spuriousDelaySec;
            if (age >= 0.0 && age < 0.10) {
                impact += impactAmp * 0.9 * std::exp(-age / 0.02) * std::sin(kTwoPi * 12.0 * age);
            }
        }
        std::uniform_real_distribution<double> noise(-noiseAmp, noiseAmp);
        return 9.81 + swing + drift + impact + noise(rng);
    }
};

struct Runner {
    cadence::CadenceDetector detector;
    std::mt19937 jitterRng{99};
    std::int64_t ts = kSecondNs;
    double sampleRate = 200.0;
    double t = 0.0;
    double age = 0.0;
    long cycle = 0;
    double cycleStart = 0.0;

    void Start(double targetSpm, double rateHz = 200.0) {
        detector.Reset();
        sampleRate = rateHz;
        detector.SetSampleRate(rateHz);
        detector.SetTarget(targetSpm);
        ts = kSecondNs;
        t = 0.0;
        age = 0.0;
        cycle = 0;
        cycleStart = 0.0;
    }

    void Feed(double seconds, Signal& signal, bool jitter = false) {
        const double dt = 1.0 / sampleRate;
        const int samples = static_cast<int>(seconds * sampleRate);
        std::uniform_real_distribution<double> jitterDist(-0.0025, 0.0025);
        for (int i = 0; i < samples; ++i) {
            const double spm = signal.SpmAt(t);
            const double period = 60.0 / spm;
            age += dt;
            if (age >= period) {
                age -= period;
                ++cycle;
                cycleStart = t;
            }
            const bool skip = signal.skipAtSec >= 0.0 &&
                              cycleStart >= signal.skipAtSec &&
                              cycleStart < signal.skipAtSec + period;
            const bool spurious = signal.spuriousEvery > 0 && cycle % signal.spuriousEvery == 0;

            const double magnitude = signal.Sample(t, age, spurious, skip);
            std::int64_t delta = static_cast<std::int64_t>(dt * kSecondNs);
            if (jitter) delta += static_cast<std::int64_t>(jitterDist(jitterRng) * kSecondNs);
            if (delta <= 0) delta = 1;
            ts += delta;
            t += dt;
            detector.Push(0.0f, 0.0f, static_cast<float>(magnitude), ts);
        }
    }
};

void TestSteadyCadence() {
    const double cases[] = {120.0, 150.0, 180.0, 210.0};
    for (double spm : cases) {
        Runner runner;
        Signal signal;
        signal.spmStart = spm;
        runner.Start(spm);
        runner.Feed(12.0, signal);

        const auto snapshot = runner.detector.GetSnapshot();
        char detail[128];
        std::snprintf(detail, sizeof(detail), "spm=%.0f cadence=%.1f steps=%lld env=%.2f",
                      spm, snapshot.cadenceSpm, snapshot.steps, snapshot.envelope);
        Check("steady cadence", snapshot.tracking && std::abs(snapshot.cadenceSpm - spm) <= 2.0, detail);
    }
}

void TestStationary() {
    Runner runner;
    Signal signal;
    signal.impactAmp = 0.0;
    signal.swingAmp = 0.6;
    signal.noiseAmp = 0.3;
    runner.Start(180.0);
    runner.Feed(10.0, signal);

    const auto snapshot = runner.detector.GetSnapshot();
    char detail[128];
    std::snprintf(detail, sizeof(detail), "cadence=%.1f steps=%lld env=%.2f",
                  snapshot.cadenceSpm, snapshot.steps, snapshot.envelope);
    Check("stationary rejected", !snapshot.tracking && snapshot.cadenceSpm == 0.0, detail);
    Check("stationary no steps", snapshot.steps == 0, detail);
}

void TestGapRecovery() {
    Runner runner;
    Signal running;
    running.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(6.0, running);
    const auto before = runner.detector.GetSnapshot();
    const HistorySnapshot historyBefore = TakeHistory(runner.detector);

    // 仅推进时间戳、不 Push，制造 2s 真实断流（>100ms）；t/age 不动以保持恢复期信号相位连续
    runner.ts += 2 * kSecondNs;
    runner.detector.Push(0.0f, 0.0f, 9.81f, runner.ts);
    const auto during = runner.detector.GetSnapshot();
    const HistorySnapshot historyDuring = TakeHistory(runner.detector);

    runner.Feed(5.0, running);
    const auto after = runner.detector.GetSnapshot();
    const HistorySnapshot historyAfter = TakeHistory(runner.detector);

    const bool statsFrozen = during.steps == before.steps && during.activeSec == before.activeSec;
    const bool historyFrozen = historyBefore.valid > 0 && SameHistory(historyBefore, historyDuring);
    const bool statsResumed = after.steps > before.steps && after.activeSec > before.activeSec;
    const bool historyResumed = historyAfter.valid > historyBefore.valid;
    const bool recovered = after.tracking && std::abs(after.cadenceSpm - 180.0) <= 3.0;

    char detail[220];
    std::snprintf(detail, sizeof(detail),
                  "steps=%lld->%lld->%lld active=%.3f->%.3f->%.3f hist=%d->%d->%d cadence=%.1f",
                  before.steps, during.steps, after.steps, before.activeSec, during.activeSec,
                  after.activeSec, historyBefore.valid, historyDuring.valid, historyAfter.valid,
                  after.cadenceSpm);
    Check("gap keeps stats", before.tracking && statsFrozen && historyFrozen, detail);
    Check("gap recovers cadence", recovered && statsResumed && historyResumed, detail);
}

void TestReset() {
    Runner runner;
    Signal signal;
    runner.Start(180.0);
    runner.Feed(6.0, signal);
    runner.detector.Reset();

    const auto snapshot = runner.detector.GetSnapshot();
    float history[cadence::CadenceDetector::kHistorySize];
    std::fill(std::begin(history), std::end(history), -1.0f);
    const int valid = runner.detector.CopyHistory(history, cadence::CadenceDetector::kHistorySize);
    const bool allZero = std::all_of(std::begin(history), std::end(history), [](float v) { return v == 0.0f; });
    Check("reset clears", !snapshot.tracking && snapshot.steps == 0 && snapshot.activeSec == 0.0 && valid == 0 &&
                                  allZero);

    cadence::CadenceDetector empty;
    float emptyHistory[cadence::CadenceDetector::kHistorySize];
    std::fill(std::begin(emptyHistory), std::end(emptyHistory), -1.0f);
    const int emptyValid = empty.CopyHistory(emptyHistory, cadence::CadenceDetector::kHistorySize);
    const bool emptyZero =
            std::all_of(std::begin(emptyHistory), std::end(emptyHistory), [](float v) { return v == 0.0f; });
    char detail[160];
    std::snprintf(detail, sizeof(detail), "resetValid=%d resetZero=%d emptyValid=%d emptyZero=%d", valid,
                  allZero ? 1 : 0, emptyValid, emptyZero ? 1 : 0);
    Check("empty history zeroed", valid == 0 && allZero && emptyValid == 0 && emptyZero, detail);

    Runner preserved;
    preserved.Start(180.0, 100.0);
    preserved.detector.SetTarget(150.0);
    preserved.detector.Reset();
    const auto preservedReset = preserved.detector.GetSnapshot();
    Signal preservedSignal;
    preservedSignal.spmStart = 180.0;
    preserved.Feed(6.0, preservedSignal);
    const auto preservedAfter = preserved.detector.GetSnapshot();
    char preserveDetail[160];
    std::snprintf(preserveDetail, sizeof(preserveDetail), "target=%.1f tracking=%d cadence=%.1f",
                  preservedReset.targetSpm, preservedAfter.tracking ? 1 : 0, preservedAfter.cadenceSpm);
    Check("reset preserves target and rate",
          preservedReset.targetSpm == 150.0 && preservedAfter.tracking &&
                  std::abs(preservedAfter.cadenceSpm - 180.0) <= 3.0,
          preserveDetail);
}

void TestTimestampJitter() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(12.0, signal, /*jitter=*/true);

    const auto snapshot = runner.detector.GetSnapshot();
    char detail[128];
    std::snprintf(detail, sizeof(detail), "cadence=%.1f", snapshot.cadenceSpm);
    Check("jitter tolerated", snapshot.tracking && std::abs(snapshot.cadenceSpm - 180.0) <= 3.0, detail);
}

void TestTargetSwitch() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(6.0, signal);
    const auto matched = runner.detector.GetSnapshot();

    runner.detector.SetTarget(150.0);
    runner.Feed(4.0, signal);
    const auto shifted = runner.detector.GetSnapshot();

    char detail[160];
    std::snprintf(detail, sizeof(detail), "matched=%.2f shifted=%.2f target=%.1f",
                  matched.accuracy, shifted.accuracy, shifted.targetSpm);
    Check("accuracy follows target", matched.accuracy > 0.9 && shifted.accuracy > 0.4 && shifted.accuracy < 0.8,
          detail);
}

void TestMissedStep() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    signal.skipAtSec = 6.0;
    runner.Start(180.0);
    runner.Feed(12.0, signal);

    const auto snapshot = runner.detector.GetSnapshot();
    const long long expected = static_cast<long long>(12.0 * 180.0 / 60.0);
    char detail[160];
    std::snprintf(detail, sizeof(detail), "cadence=%.1f steps=%lld expected~%lld",
                  snapshot.cadenceSpm, snapshot.steps, expected);
    Check("missed step ignored", snapshot.tracking && std::abs(snapshot.cadenceSpm - 180.0) <= 3.0, detail);
    Check("missed step counted", snapshot.steps >= expected - 2, detail);
}

void TestLowerSampleRate() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    runner.Start(180.0, 100.0);
    runner.Feed(12.0, signal);

    const auto snapshot = runner.detector.GetSnapshot();
    char detail[128];
    std::snprintf(detail, sizeof(detail), "cadence=%.1f", snapshot.cadenceSpm);
    Check("100Hz input", snapshot.tracking && std::abs(snapshot.cadenceSpm - 180.0) <= 3.0, detail);
}

void TestHistory() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(10.0, signal);

    float history[cadence::CadenceDetector::kHistorySize] = {};
    const int valid = runner.detector.CopyHistory(history, cadence::CadenceDetector::kHistorySize);
    bool newestValid = history[cadence::CadenceDetector::kHistorySize - 1] > 150.0f;
    char detail[128];
    std::snprintf(detail, sizeof(detail), "valid=%d newest=%.1f", valid, history[59]);
    Check("history filled", valid >= 9 && newestValid, detail);

    std::array<float, cadence::CadenceDetector::kHistorySize> padded;
    padded.fill(-1.0f);
    const int paddedValid = runner.detector.CopyHistory(padded.data(), cadence::CadenceDetector::kHistorySize);
    const int leadingZeros = cadence::CadenceDetector::kHistorySize - paddedValid;
    const bool zerosOk = std::all_of(padded.begin(), padded.begin() + leadingZeros,
                                     [](float v) { return v == 0.0f; });
    bool copiedMatches = paddedValid == valid;
    const int historyStart = cadence::CadenceDetector::kHistorySize - valid;
    for (int i = 0; i < valid && copiedMatches; ++i) {
        if (padded[leadingZeros + i] != history[historyStart + i]) copiedMatches = false;
    }
    char padDetail[160];
    std::snprintf(padDetail, sizeof(padDetail), "valid=%d paddedValid=%d newest=%.1f", valid, paddedValid,
                  padded[59]);
    Check("history pads short with zeros",
          paddedValid == valid && paddedValid < cadence::CadenceDetector::kHistorySize && zerosOk &&
                  copiedMatches && padded.back() > 150.0f,
          padDetail);

    Runner wrapped;
    Signal slow;
    slow.spmStart = 160.0;
    Signal fast;
    fast.spmStart = 190.0;
    wrapped.Start(160.0);
    wrapped.Feed(30.0, slow);
    wrapped.Feed(35.0, fast);

    std::array<float, cadence::CadenceDetector::kHistorySize> ring;
    ring.fill(-1.0f);
    const int ringValid = wrapped.detector.CopyHistory(ring.data(), cadence::CadenceDetector::kHistorySize);
    const bool ringInRange =
            std::all_of(ring.begin(), ring.end(), [](float v) { return v > 150.0f && v < 210.0f; });
    const bool ringOrdered = ring.front() > 150.0f && ring.front() < 175.0f && ring.back() > 180.0f &&
                             ring.back() < 200.0f && ring.front() < ring.back();
    char ringDetail[220];
    std::snprintf(ringDetail, sizeof(ringDetail), "valid=%d first=%.1f last=%.1f inRange=%d ordered=%d",
                  ringValid, ring.front(), ring.back(), ringInRange ? 1 : 0, ringOrdered ? 1 : 0);
    Check("history ring wraps old to new", ringValid == 60 && ringInRange && ringOrdered, ringDetail);
}

void TestOutOfOrderIgnored() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(6.0, signal);
    const auto before = runner.detector.GetSnapshot();
    runner.detector.Push(0.0f, 0.0f, 9.81f, 1);
    const auto after = runner.detector.GetSnapshot();
    Check("out of order ignored", before.steps == after.steps && before.cadenceSpm == after.cadenceSpm);
}

/** 冲刺：3s 内 180→240，上升有界、峰值 ≤245、不超调。 */
void TestSprintAcceleration() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    signal.spmEnd = 240.0;
    signal.rampStartSec = 2.0;
    signal.rampEndSec = 5.0;
    runner.Start(200.0);

    std::vector<double> samples;
    for (int i = 0; i < 24; ++i) {
        runner.Feed(0.5, signal);
        samples.push_back(runner.detector.GetSnapshot().cadenceSpm);
    }

    double maxUp = 0.0;
    double peak = 0.0;
    for (size_t i = 1; i < samples.size(); ++i) {
        if (samples[i] > 0 && samples[i - 1] > 0) {
            maxUp = std::max(maxUp, samples[i] - samples[i - 1]);
        }
        peak = std::max(peak, samples[i]);
    }
    const double finalValue = samples.back();
    char detail[160];
    std::snprintf(detail, sizeof(detail), "final=%.1f peak=%.1f maxUp=%.1f/0.5s", finalValue, peak, maxUp);
    Check("sprint follows", std::abs(finalValue - 240.0) <= 4.0, detail);
    Check("sprint bounded", peak <= 245.0 && maxUp <= 12.0, detail);
}

void TestSpuriousArtifacts() {
    Runner runner;
    Signal signal;
    signal.spmStart = 170.0;
    signal.spuriousDelaySec = 0.25;
    signal.spuriousEvery = 3;
    runner.Start(170.0);

    double peak = 0.0;
    for (int i = 0; i < 30; ++i) {
        runner.Feed(0.5, signal);
        peak = std::max(peak, runner.detector.GetSnapshot().cadenceSpm);
    }
    const double finalValue = runner.detector.GetSnapshot().cadenceSpm;
    char detail[160];
    std::snprintf(detail, sizeof(detail), "final=%.1f peak=%.1f", finalValue, peak);
    Check("artifact rejected", std::abs(finalValue - 170.0) <= 6.0 && peak <= 190.0, detail);
}

void TestWalkCadence() {
    Runner runner;
    Signal signal;
    signal.spmStart = 110.0;
    signal.swingAmp = 1.5;
    runner.Start(120.0);
    runner.Feed(12.0, signal);

    const auto snapshot = runner.detector.GetSnapshot();
    char detail[128];
    std::snprintf(detail, sizeof(detail), "cadence=%.1f", snapshot.cadenceSpm);
    Check("walk cadence", snapshot.tracking && std::abs(snapshot.cadenceSpm - 110.0) <= 4.0, detail);
}

void TestCadenceRamp() {
    Runner runner;
    Signal signal;
    signal.spmStart = 150.0;
    signal.spmEnd = 190.0;
    signal.rampStartSec = 2.0;
    signal.rampEndSec = 10.0;
    runner.Start(170.0);
    runner.Feed(14.0, signal);

    const auto snapshot = runner.detector.GetSnapshot();
    char detail[128];
    std::snprintf(detail, sizeof(detail), "cadence=%.1f expected=190", snapshot.cadenceSpm);
    Check("ramp follows", snapshot.tracking && std::abs(snapshot.cadenceSpm - 190.0) <= 4.0, detail);
}

void TestDeceleration() {
    Runner runner;
    Signal signal;
    signal.spmStart = 190.0;
    signal.spmEnd = 160.0;
    signal.rampStartSec = 2.0;
    signal.rampEndSec = 7.0;
    runner.Start(190.0);
    runner.Feed(2.5, signal);
    const auto early = runner.detector.GetSnapshot();
    runner.Feed(11.5, signal);
    const auto finalSnapshot = runner.detector.GetSnapshot();

    char detail[200];
    std::snprintf(detail, sizeof(detail), "early=%.1f final=%.1f tracking=%d steps=%lld",
                  early.cadenceSpm, finalSnapshot.cadenceSpm, finalSnapshot.tracking ? 1 : 0,
                  finalSnapshot.steps);
    Check("decel follows", finalSnapshot.tracking && std::abs(finalSnapshot.cadenceSpm - 160.0) <= 4.0, detail);
    Check("decel direction", early.tracking && early.cadenceSpm > finalSnapshot.cadenceSpm + 10.0, detail);
}

void TestStartFromStanding() {
    Runner runner;
    Signal signal;
    signal.spmStart = 170.0;
    runner.Start(170.0);
    const auto idle = runner.detector.GetSnapshot();
    runner.Feed(1.5, signal);
    const auto before2 = runner.detector.GetSnapshot();
    runner.Feed(0.5, signal);
    const auto at2 = runner.detector.GetSnapshot();
    runner.Feed(1.0, signal);
    const auto after2 = runner.detector.GetSnapshot();

    char detail[220];
    std::snprintf(detail, sizeof(detail), "idle=%.1f/%d before2=%.1f/%d at2=%.1f/%d after2=%.1f/%d",
                  idle.cadenceSpm, idle.tracking ? 1 : 0, before2.cadenceSpm, before2.tracking ? 1 : 0,
                  at2.cadenceSpm, at2.tracking ? 1 : 0, after2.cadenceSpm, after2.tracking ? 1 : 0);
    Check("standing starts idle", !idle.tracking && idle.cadenceSpm == 0.0, detail);
    Check("start reaches 170 by 2s",
          before2.cadenceSpm > 0.0 && at2.tracking && at2.cadenceSpm > 0.0 &&
                  std::abs(at2.cadenceSpm - 170.0) <= 5.0 && after2.tracking && after2.cadenceSpm > 0.0,
          detail);
}

void TestHighCadenceRange() {
    const double cases[] = {240.0, 250.0, 260.0};
    for (double spm : cases) {
        Runner runner;
        Signal signal;
        signal.spmStart = spm;
        runner.Start(spm);
        runner.Feed(12.0, signal);

        const auto snapshot = runner.detector.GetSnapshot();
        char detail[128];
        std::snprintf(detail, sizeof(detail), "spm=%.0f cadence=%.1f steps=%lld",
                      spm, snapshot.cadenceSpm, snapshot.steps);
        Check("high cadence steady", snapshot.tracking && std::abs(snapshot.cadenceSpm - spm) <= 3.0, detail);
    }

    Runner runner;
    Signal signal;
    signal.spmStart = 240.0;
    runner.Start(240.0);
    runner.Feed(12.0, signal, /*jitter=*/true);
    const auto snapshot = runner.detector.GetSnapshot();
    char detail[128];
    std::snprintf(detail, sizeof(detail), "cadence=%.1f", snapshot.cadenceSpm);
    Check("240 jitter", snapshot.tracking && std::abs(snapshot.cadenceSpm - 240.0) <= 4.0, detail);
}

void TestMissedStartStep() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    signal.skipAtSec = 0.30;   // 跳过第 2 拍
    runner.Start(180.0);
    runner.Feed(3.0, signal);

    const auto snapshot = runner.detector.GetSnapshot();
    char detail[128];
    std::snprintf(detail, sizeof(detail), "cadence=%.1f tracking=%d steps=%lld",
                  snapshot.cadenceSpm, snapshot.tracking ? 1 : 0, snapshot.steps);
    Check("missed second step converges", snapshot.tracking && std::abs(snapshot.cadenceSpm - 180.0) <= 5.0,
          detail);
}

void TestSparseStepsTimeout() {
    Runner runner;
    Signal running;
    running.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(6.0, running);
    const auto before = runner.detector.GetSnapshot();

    Signal sparse;
    sparse.spmStart = 30.0;   // 每 2s 一拍
    sparse.swingAmp = 0.5;
    sparse.noiseAmp = 0.1;
    runner.Feed(10.0, sparse);
    const auto after = runner.detector.GetSnapshot();

    char detail[160];
    std::snprintf(detail, sizeof(detail), "beforeTracking=%d tracking=%d cadence=%.1f steps=%lld",
                  before.tracking ? 1 : 0, after.tracking ? 1 : 0, after.cadenceSpm, after.steps);
    Check("sparse steps leave tracking", !after.tracking && after.cadenceSpm == 0.0, detail);
}

void TestShortIntervalsRejected() {
    Runner runner;
    Signal running;
    running.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(6.0, running);
    const auto before = runner.detector.GetSnapshot();

    Signal artifacts;
    artifacts.spmStart = 180.0;
    artifacts.spuriousDelaySec = 0.16;
    artifacts.spuriousEvery = 1;
    runner.Feed(4.0, artifacts);
    const auto after = runner.detector.GetSnapshot();
    const long long addedSteps = after.steps - before.steps;
    const double activeDelta = after.activeSec - before.activeSec;
    char detail[200];
    std::snprintf(detail, sizeof(detail),
                  "before=%d after=%d cadence=%.1f addedSteps=%lld activeDelta=%.2f",
                  before.tracking ? 1 : 0, after.tracking ? 1 : 0, after.cadenceSpm, addedSteps, activeDelta);
    Check("short intervals rejected",
          before.tracking && after.tracking && std::abs(after.cadenceSpm - 180.0) <= 3.0 &&
                  addedSteps == 12 && activeDelta >= 3.5,
          detail);
}

void TestHighCadenceShortArtifacts() {
    Runner runner;
    Signal signal;
    signal.spmStart = 260.0;
    signal.spuriousDelaySec = 0.16;
    signal.spuriousEvery = 1;
    runner.Start(260.0);
    runner.Feed(12.0, signal);

    const auto snapshot = runner.detector.GetSnapshot();
    const long long expected = 12 * 260 / 60;
    char detail[200];
    std::snprintf(detail, sizeof(detail), "tracking=%d cadence=%.1f steps=%lld expected=%lld",
                  snapshot.tracking ? 1 : 0, snapshot.cadenceSpm, snapshot.steps, expected);
    Check("high cadence short artifacts",
          snapshot.tracking && std::abs(snapshot.cadenceSpm - 260.0) <= 4.0 &&
                  snapshot.steps >= expected - 2 && snapshot.steps <= expected + 1,
          detail);
}

void TestResetDirtyFirstStep() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(6.0, signal);
    runner.detector.Reset();
    runner.Feed(3.0, signal);

    const auto snapshot = runner.detector.GetSnapshot();
    char detail[160];
    std::snprintf(detail, sizeof(detail), "tracking=%d cadence=%.1f steps=%lld",
                  snapshot.tracking ? 1 : 0, snapshot.cadenceSpm, snapshot.steps);
    Check("reset dirty first step",
          snapshot.tracking && std::abs(snapshot.cadenceSpm - 180.0) <= 4.0 &&
                  snapshot.steps >= 8 && snapshot.steps <= 10,
          detail);
}

void TestStopThenNewCadence() {
    Runner runner;
    Signal fast;
    fast.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(6.0, fast);

    Signal idle;
    idle.impactAmp = 0.0;
    idle.swingAmp = 0.3;
    idle.noiseAmp = 0.08;
    runner.Feed(3.0, idle);
    const auto stopped = runner.detector.GetSnapshot();

    Signal slow;
    slow.spmStart = 120.0;
    double firstTracking = 0.0;
    for (int i = 0; i < 20; ++i) {
        runner.Feed(0.5, slow);
        const auto snapshot = runner.detector.GetSnapshot();
        if (snapshot.tracking && firstTracking == 0.0) firstTracking = snapshot.cadenceSpm;
    }
    const auto finalSnapshot = runner.detector.GetSnapshot();

    char detail[200];
    std::snprintf(detail, sizeof(detail), "stopped=%d first=%.1f final=%.1f",
                  stopped.tracking ? 1 : 0, firstTracking, finalSnapshot.cadenceSpm);
    Check("stop clears old cadence",
          !stopped.tracking && stopped.cadenceSpm == 0.0 && firstTracking > 0.0 &&
                  std::abs(firstTracking - 180.0) > 10.0,
          detail);
    Check("stop converges new cadence",
          finalSnapshot.tracking && std::abs(finalSnapshot.cadenceSpm - 120.0) <= 5.0, detail);
}

void TestIdleSwitchToFaster() {
    Runner runner;
    Signal walk;
    walk.spmStart = 110.0;
    walk.swingAmp = 1.5;
    runner.Start(110.0);
    runner.Feed(8.0, walk);
    const auto before = runner.detector.GetSnapshot();

    Signal idle;
    idle.impactAmp = 0.0;
    idle.swingAmp = 0.3;
    idle.noiseAmp = 0.08;
    runner.Feed(3.5, idle);
    const auto stopped = runner.detector.GetSnapshot();

    Signal fast;
    fast.spmStart = 240.0;
    double firstTracking = 0.0;
    for (int i = 0; i < 40 && firstTracking == 0.0; ++i) {
        runner.Feed(0.1, fast);
        const auto snapshot = runner.detector.GetSnapshot();
        if (snapshot.tracking) firstTracking = snapshot.cadenceSpm;
    }
    char detail[200];
    std::snprintf(detail, sizeof(detail), "before=%.1f stopped=%d first=%.1f",
                  before.cadenceSpm, stopped.tracking ? 1 : 0, firstTracking);
    Check("idle switch first tracking aligned",
          before.tracking && !stopped.tracking && firstTracking > 0.0 &&
                  std::abs(firstTracking - 240.0) <= 8.0,
          detail);
}

void TestPauseWithoutPush() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(10.0, signal);
    const auto before = runner.detector.GetSnapshot();
    const HistorySnapshot histBefore = TakeHistory(runner.detector);

    runner.ts += kSecondNs;
    const bool trackingAfter = runner.detector.Push(0.0f, 0.0f, 9.81f, runner.ts);
    const auto after = runner.detector.GetSnapshot();
    const HistorySnapshot histAfter = TakeHistory(runner.detector);
    const bool historySame = SameHistory(histBefore, histAfter);
    char detail[200];
    std::snprintf(detail, sizeof(detail), "active %.3f->%.3f avg %.3f->%.3f acc %.3f->%.3f valid %d->%d",
                  before.activeSec, after.activeSec, before.avgSpm, after.avgSpm,
                  before.accuracy, after.accuracy, histBefore.valid, histAfter.valid);
    Check("pause keeps stats", before.tracking && trackingAfter && after.tracking &&
                                      after.activeSec == before.activeSec &&
                                      after.avgSpm == before.avgSpm &&
                                      after.accuracy == before.accuracy &&
                                      after.accuracyValid == before.accuracyValid,
          detail);
    Check("pause keeps history", historySame && histAfter.valid <= cadence::CadenceDetector::kHistorySize, detail);
}

void TestContinuousNan() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(6.0, signal);
    const auto before = runner.detector.GetSnapshot();

    const float nan = std::numeric_limits<float>::quiet_NaN();
    bool tracking = true;
    for (int i = 0; i < 600; ++i) {
        runner.ts += 5 * 1000000LL;
        tracking = runner.detector.Push(nan, 0.0f, 0.0f, runner.ts);
    }
    const auto after = runner.detector.GetSnapshot();
    char detail[160];
    std::snprintf(detail, sizeof(detail), "beforeTracking=%d ret=%d tracking=%d cadence=%.1f",
                  before.tracking ? 1 : 0, tracking ? 1 : 0, after.tracking ? 1 : 0, after.cadenceSpm);
    Check("continuous NaN clears tracking", before.tracking && !tracking && !after.tracking &&
                                                   after.cadenceSpm == 0.0,
          detail);
}

void TestSampleRateChange() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    runner.Start(180.0, 200.0);
    runner.Feed(6.0, signal);
    const auto before = runner.detector.GetSnapshot();

    runner.detector.SetSampleRate(100.0);
    runner.sampleRate = 100.0;
    runner.Feed(6.0, signal);
    const auto after = runner.detector.GetSnapshot();
    const long long added = after.steps - before.steps;
    char detail[200];
    std::snprintf(detail, sizeof(detail), "before=%.1f after=%.1f addedSteps=%lld",
                  before.cadenceSpm, after.cadenceSpm, added);
    Check("sample rate change stable",
          after.tracking && std::abs(after.cadenceSpm - 180.0) <= 3.0 &&
                  added >= 16 && added <= 19,
          detail);

    Runner rejected;
    Signal signal2;
    signal2.spmStart = 180.0;
    rejected.Start(180.0, 200.0);
    rejected.detector.SetSampleRate(24.0);
    rejected.Feed(6.0, signal2);
    const auto rejectedSnapshot = rejected.detector.GetSnapshot();
    char detail2[160];
    std::snprintf(detail2, sizeof(detail2), "cadence=%.1f steps=%lld",
                  rejectedSnapshot.cadenceSpm, rejectedSnapshot.steps);
    Check("invalid sample rate rejected",
          rejectedSnapshot.tracking && std::abs(rejectedSnapshot.cadenceSpm - 180.0) <= 3.0,
          detail2);
}

void TestHistoryCapacity() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(12.0, signal);

    float history[10];
    std::fill(std::begin(history), std::end(history), -1.0f);
    const int valid = runner.detector.CopyHistory(history, 10);
    char detail[128];
    std::snprintf(detail, sizeof(detail), "valid=%d newest=%.1f", valid, history[9]);
    Check("history capacity slice", valid == 10 && history[9] > 150.0f, detail);
}

void TestAccuracyValid() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(3.4, signal);
    const auto early = runner.detector.GetSnapshot();
    char earlyDetail[200];
    std::snprintf(earlyDetail, sizeof(earlyDetail), "tracking=%d active=%.2f acc=%.2f valid=%d",
                  early.tracking ? 1 : 0, early.activeSec, early.accuracy, early.accuracyValid ? 1 : 0);
    Check("accuracy invalid before settle",
          early.tracking && early.activeSec >= 0.5 && !early.accuracyValid && early.accuracy == 0.0,
          earlyDetail);

    runner.Feed(0.8, signal);
    const auto stable = runner.detector.GetSnapshot();
    char stableDetail[200];
    std::snprintf(stableDetail, sizeof(stableDetail), "tracking=%d active=%.2f acc=%.2f valid=%d",
                  stable.tracking ? 1 : 0, stable.activeSec, stable.accuracy, stable.accuracyValid ? 1 : 0);
    Check("accuracy valid after settle",
          stable.tracking && stable.accuracyValid && stable.accuracy > 0.5, stableDetail);
}

void TestLargeTimestampJump() {
    Runner runner;
    Signal signal;
    signal.spmStart = 180.0;
    runner.Start(180.0);
    runner.Feed(10.0, signal);
    const auto before = runner.detector.GetSnapshot();
    const HistorySnapshot histBefore = TakeHistory(runner.detector);

    runner.ts += 3600LL * kSecondNs;
    runner.detector.Push(0.0f, 0.0f, 9.81f, runner.ts);
    const auto after = runner.detector.GetSnapshot();
    const HistorySnapshot histAfter = TakeHistory(runner.detector);
    const bool historySame = SameHistory(histBefore, histAfter);
    char detail[200];
    std::snprintf(detail, sizeof(detail), "tracking=%d cadence=%.1f valid=%d->%d steps=%lld",
                  after.tracking ? 1 : 0, after.cadenceSpm, histBefore.valid, histAfter.valid, after.steps);
    Check("large timestamp jump bounded",
          !after.tracking && after.cadenceSpm == 0.0 &&
                  after.steps == before.steps && historySame &&
                  histAfter.valid <= cadence::CadenceDetector::kHistorySize,
          detail);
}

}

int main() {
    TestSteadyCadence();
    TestStationary();
    TestGapRecovery();
    TestReset();
    TestTimestampJitter();
    TestTargetSwitch();
    TestMissedStep();
    TestLowerSampleRate();
    TestHistory();
    TestOutOfOrderIgnored();
    TestSprintAcceleration();
    TestSpuriousArtifacts();
    TestWalkCadence();
    TestCadenceRamp();
    TestDeceleration();
    TestStartFromStanding();
    TestHighCadenceRange();
    TestMissedStartStep();
    TestSparseStepsTimeout();
    TestShortIntervalsRejected();
    TestHighCadenceShortArtifacts();
    TestResetDirtyFirstStep();
    TestStopThenNewCadence();
    TestIdleSwitchToFaster();
    TestPauseWithoutPush();
    TestContinuousNan();
    TestSampleRateChange();
    TestHistoryCapacity();
    TestAccuracyValid();
    TestLargeTimestampJump();

    if (g_failures == 0) {
        std::printf("\nALL PASS\n");
        return 0;
    }
    std::printf("\n%d FAILURE(S)\n", g_failures);
    return 1;
}
