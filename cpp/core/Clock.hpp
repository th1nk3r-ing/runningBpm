#pragma once

#include <algorithm>

#include "Constants.hpp"

/** 倒计数等价于相位累加器：误差只在单个 tick 内，不跨 tick 累积；framesPerTick_ ≥ 1。 */
class Clock {
public:
    explicit Clock(int sampleRate = beat::kDefaultSampleRate) noexcept
        : sampleRate_(beat::IsValidSampleRate(sampleRate) ? sampleRate : beat::kDefaultSampleRate) {
        UpdateFramesPerTick();
    }

    /** 音频路由变更时按旧相位比例重算剩余帧，避免下一拍提前/推迟；非法值忽略。 */
    void SetSampleRate(int sr) noexcept {
        if (!beat::IsValidSampleRate(sr)) return;
        if (sampleRate_ == sr) return;
        double ratio = std::clamp(framesToNextTick_ / framesPerTick_, 0.0, 1.0);
        sampleRate_ = sr;
        UpdateFramesPerTick();
        framesToNextTick_ = framesPerTick_ * ratio;
    }

    /** 设置 BPM 并重置相位（初始化 / Stop 后重启）；运行中调整请用 SetBPMPreservePhase。 */
    void SetBPM(double bpm) noexcept {
        bpm_ = bpm;
        UpdateFramesPerTick();
    }

    void SetBPMPreservePhase(double bpm) noexcept {
        // ratio 理论上 ∈ [0,1]；夹取兜住历史异常状态（例如曾出现负剩余帧）。
        const double ratio = std::clamp(framesToNextTick_ / framesPerTick_, 0.0, 1.0);
        bpm_ = bpm;
        UpdateFramesPerTick();
        framesToNextTick_ = framesPerTick_ * ratio;
    }

    [[nodiscard]] double GetBPM() const noexcept { return bpm_; }

    /** test-only：仅 clock_preserve_phase_test 用它断言相位状态。 */
    [[nodiscard]] double GetFramesToNextTick() const noexcept { return framesToNextTick_; }

    /** 实时安全；返回本帧是否触发 tick。 */
    bool Advance() noexcept {
        framesToNextTick_ -= 1.0;
        if (framesToNextTick_ <= 0.0) {
            framesToNextTick_ += framesPerTick_;
            return true;
        }
        return false;
    }

private:
    void UpdateFramesPerTick() noexcept {
        bpm_ = beat::SanitizeBpm(bpm_);
        framesPerTick_ = std::max(1.0, static_cast<double>(sampleRate_) * 60.0 / bpm_);
        framesToNextTick_ = framesPerTick_;
    }

    double framesPerTick_ = 0.0;
    double framesToNextTick_ = 0.0;
    double bpm_ = beat::kDefaultBpm;
    int sampleRate_ = beat::kDefaultSampleRate;
};
