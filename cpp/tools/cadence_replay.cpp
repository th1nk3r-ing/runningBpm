#include "../core/CadenceDetector.hpp"

#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>

namespace {

constexpr char kUsage[] = "usage: cadence_replay <runbeat.log> [--target <spm>]\n";
constexpr char kRawTag[] = "[RunBeat-Cadence] cadence_raw ";
constexpr char kUiTag[] = "[RunBeat-UI] ";
constexpr char kNativeInitTag[] = "[RunBeat-Native] nativeInit";
constexpr char kSensorSessionStartTag[] = "[RunBeat-Cadence] sensor session start";
constexpr char kSensorStartedTag[] = "[RunBeat-Cadence] sensor started";
constexpr char kSensorStoppedTag[] = "[RunBeat-Cadence] sensor stopped";
constexpr char kSessionTag[] = "[RunBeat-Cadence] session avg=";

struct RateCalibration {
    static constexpr double kRequestedHz = 200.0;
    static constexpr double kMinHz = 50.0;
    static constexpr double kMaxHz = 2000.0;
    static constexpr double kTolerance = 0.02;
    static constexpr std::int64_t kNanosPerSec = 1000000000LL;

    double calibratedHz = kRequestedHz;
    double actualHz = 0.0;
    std::int64_t windowStartNs = 0;
    std::int64_t lastSampleNs = 0;
    int samples = 0;
    bool rateCalibrated = false;

    void Track(cadence::CadenceDetector& detector, std::int64_t ts) {
        if (windowStartNs == 0 || ts <= windowStartNs) {
            windowStartNs = ts;
            lastSampleNs = ts;
            samples = 0;
            return;
        }
        if (ts - lastSampleNs > 3.0 * kNanosPerSec / calibratedHz) {
            // 采集断档会拉低窗口均值，丢弃窗口避免误校准。
            windowStartNs = ts;
            lastSampleNs = ts;
            samples = 0;
            return;
        }
        lastSampleNs = ts;
        ++samples;
        const std::int64_t span = ts - windowStartNs;
        if (span < kNanosPerSec) return;
        actualHz = static_cast<double>(samples) * kNanosPerSec / static_cast<double>(span);
        const bool inRange = actualHz >= kMinHz && actualHz <= kMaxHz;
        if (!rateCalibrated) {
            if (!inRange) {
                std::printf("rate ignored out of range actual=%.1f\n", actualHz);
            } else {
                rateCalibrated = true;
                const double requestedHz = calibratedHz;
                if (std::fabs(actualHz - calibratedHz) > calibratedHz * kTolerance) {
                    detector.SetSampleRate(actualHz);
                    calibratedHz = actualHz;
                }
                std::printf("rate calibrated requested=%.1f actual=%.1f\n", requestedHz, actualHz);
            }
        } else if (inRange && std::fabs(actualHz - calibratedHz) > calibratedHz * kTolerance) {
            detector.SetSampleRate(actualHz);
            std::printf("rate rebalanced calibrated=%.1f actual=%.1f\n", calibratedHz, actualHz);
            calibratedHz = actualHz;
        } else if (!inRange) {
            std::printf("rate ignored out of range actual=%.1f\n", actualHz);
        }
        windowStartNs = ts;
        samples = 0;
    }
};

struct ReplayState {
    cadence::CadenceDetector detector;
    RateCalibration rate;
    bool lastTracking = false;
    std::int64_t lastLogNs = 0;
    bool hasNativeInit = false;

    void ResetStreamState() {
        rate.windowStartNs = 0;
        rate.lastSampleNs = 0;
        rate.samples = 0;
        rate.actualHz = 0.0;
        lastTracking = false;
        lastLogNs = 0;
    }

    void OnNativeInit() {
        detector.Reset();
        detector.SetSampleRate(RateCalibration::kRequestedHz);
        rate = RateCalibration{};
        ResetStreamState();
    }

    void OnSensorSessionStart() {
        // 无 nativeInit 边界日志的旧文件沿用旧语义，在 session start 重置检测会话
        if (!hasNativeInit) detector.Reset();
        detector.SetSampleRate(RateCalibration::kRequestedHz);
        rate = RateCalibration{};
        ResetStreamState();
    }

    void OnSensorStarted() { ResetStreamState(); }

    void OnSensorStopped() { lastTracking = false; }

    void OnSessionEnd() {
        const cadence::Snapshot s = detector.GetSnapshot();
        if (s.steps > 0) {
            std::printf("session avg=%.1f max=%.1f acc=%.2f steps=%lld sec=%.0f\n", s.avgSpm,
                        s.maxSpm, s.accuracy, static_cast<long long>(s.steps), s.activeSec);
        }
        detector.Reset();
        ResetStreamState();
    }

    void PushSample(std::int64_t ts, float x, float y, float z) {
        detector.Push(x, y, z, ts);
        rate.Track(detector, ts);
        const bool tracking = detector.GetSnapshot().tracking;

        cadence::Snapshot s;
        bool hasSnapshot = false;
        if (tracking != lastTracking) {
            lastTracking = tracking;
            s = detector.GetSnapshot();
            hasSnapshot = true;
            if (tracking) {
                std::printf("tracking acquired spm=%.1f steps=%lld\n", s.cadenceSpm,
                            static_cast<long long>(s.steps));
            } else {
                std::printf("tracking lost steps=%lld sec=%.0f\n", static_cast<long long>(s.steps),
                            s.activeSec);
            }
        }

        const std::int64_t interval = tracking ? 1000000000LL : 5000000000LL;
        if (lastLogNs != 0 && ts - lastLogNs < interval) return;
        lastLogNs = ts;
        if (!hasSnapshot) s = detector.GetSnapshot();
        std::printf(
                "cadence=%.1f avg=%.1f max=%.1f acc=%.2f steps=%lld env=%.2f tracking=%d "
                "requestedHz=%.0f actualHz=%.0f trackedSteps=%lld\n",
                s.cadenceSpm, s.avgSpm, s.maxSpm, s.accuracy, static_cast<long long>(s.steps),
                s.envelope, tracking ? 1 : 0, RateCalibration::kRequestedHz, rate.actualHz,
                static_cast<long long>(s.trackedSteps));
    }
};

bool ParseRawPayload(const char* begin, const char* end, ReplayState& state) {
    if (begin >= end) return false;
    const char* p = begin;
    while (p < end) {
        errno = 0;
        char* next = nullptr;
        const long long ts = std::strtoll(p, &next, 10);
        if (errno == ERANGE || next == p || next >= end || *next != ',') return false;
        p = next + 1;

        auto parseComponent = [&p, end](char delim, float& out) -> bool {
            if (p >= end) return false;
            errno = 0;
            char* n = nullptr;
            const double v = std::strtod(p, &n);
            if (errno == ERANGE || n == p || n >= end || *n != delim ||
                (std::isfinite(v) && std::fabs(v) > std::numeric_limits<float>::max())) {
                return false;
            }
            out = static_cast<float>(v);
            p = n + 1;
            return true;
        };
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        if (!parseComponent(',', x) || !parseComponent(',', y) || !parseComponent(';', z)) {
            return false;
        }
        if (ts > 0) state.PushSample(static_cast<std::int64_t>(ts), x, y, z);
    }
    return true;
}

bool ParseUiBpm(const std::string& line, double& out) {
    if (line.find(kUiTag) == std::string::npos) return false;
    const std::size_t pos = line.find("bpm=");
    if (pos == std::string::npos) return false;
    char* end = nullptr;
    errno = 0;
    const double value = std::strtod(line.c_str() + pos + 4, &end);
    if (end == line.c_str() + pos + 4 || errno == ERANGE || !std::isfinite(value) || value <= 0.0) {
        return false;
    }
    out = value;
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2 && argc != 4) {
        std::fputs(kUsage, stderr);
        return 1;
    }
    double target = 180.0;
    const bool explicitTarget = argc == 4;
    if (explicitTarget) {
        if (std::strcmp(argv[2], "--target") != 0) {
            std::fputs(kUsage, stderr);
            return 1;
        }
        errno = 0;
        char* end = nullptr;
        target = std::strtod(argv[3], &end);
        if (errno == ERANGE || end == argv[3] || *end != '\0' || !std::isfinite(target) ||
            target <= 0.0) {
            std::fputs(kUsage, stderr);
            return 1;
        }
    }

    std::ifstream file(argv[1]);
    if (!file) {
        std::fprintf(stderr, "cannot open %s\n", argv[1]);
        return 1;
    }

    bool hasNativeInit = false;
    std::string line;
    while (std::getline(file, line)) {
        if (line.find(kNativeInitTag) != std::string::npos) {
            hasNativeInit = true;
            break;
        }
    }
    file.clear();
    file.seekg(0);

    ReplayState state;
    state.hasNativeInit = hasNativeInit;
    state.detector.Reset();
    state.detector.SetTarget(target);

    std::size_t lineNo = 0;
    int rawLines = 0;
    while (std::getline(file, line)) {
        ++lineNo;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find(kNativeInitTag) != std::string::npos) {
            state.OnNativeInit();
            continue;
        }
        const std::size_t tagPos = line.find(kRawTag);
        if (tagPos != std::string::npos) {
            ++rawLines;
            const char* begin = line.c_str() + tagPos + sizeof(kRawTag) - 1;
            const char* end = line.c_str() + line.size();
            if (!ParseRawPayload(begin, end, state)) {
                std::fprintf(stderr, "invalid cadence_raw line at line %zu\n", lineNo);
            }
            continue;
        }
        if (!explicitTarget) {
            double bpm = 0.0;
            if (ParseUiBpm(line, bpm)) state.detector.SetTarget(bpm);
        }
        if (line.find(kSensorSessionStartTag) != std::string::npos) {
            state.OnSensorSessionStart();
        } else if (line.find(kSensorStartedTag) != std::string::npos) {
            state.OnSensorStarted();
        } else if (line.find(kSensorStoppedTag) != std::string::npos) {
            state.OnSensorStopped();
        } else if (line.find(kSessionTag) != std::string::npos) {
            state.OnSessionEnd();
        }
    }

    if (rawLines == 0) {
        std::fputs("no cadence_raw lines found\n", stderr);
        return 1;
    }

    const cadence::Snapshot s = state.detector.GetSnapshot();
    if (s.steps > 0) {
        std::printf("session avg=%.1f max=%.1f acc=%.2f steps=%lld sec=%.0f\n", s.avgSpm, s.maxSpm,
                    s.accuracy, static_cast<long long>(s.steps), s.activeSec);
    }
    return 0;
}
