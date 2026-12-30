#pragma once

#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <thread>

#include "Clock.hpp"
#include "Constants.hpp"
#include "SamplePlayer.hpp"
#include "Limiter.hpp"

static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "Audio callback requires lock-free 64-bit atomics");
static_assert(std::atomic<double>::is_always_lock_free,
              "Audio callback requires lock-free double atomics");

inline void WriteSilence(float* out, int numFrames) noexcept {
    for (int i = 0; i < numFrames; ++i) out[i] = 0.0f;
}

/**
 * RAII 守卫：把 OnAudioCallback 注册为"活跃 callback"，供 BeginSampleUpdate 等待。
 * 入口两次 seq_cst 检查 loading_，关闭"更新在首次检查与发布计数之间开始"的竞争窗口。
 */
class RealtimeSection {
public:
    RealtimeSection() = default;
    // 裸 atomic 指针 + 析构 fetch_sub：拷贝会双重减计数使 activeCallbacks_ 下溢、永久自旋
    RealtimeSection(const RealtimeSection&) = delete;
    RealtimeSection& operator=(const RealtimeSection&) = delete;
    RealtimeSection(RealtimeSection&&) = delete;
    RealtimeSection& operator=(RealtimeSection&&) = delete;

    [[nodiscard]] bool TryEnter(std::atomic<bool>& loading,
                                std::atomic<unsigned>& active) noexcept {
        loading_ = &loading;
        active_ = &active;
        if (loading_->load(std::memory_order_seq_cst)) {  // seq_cst 确保看到最新值
            return false;
        }
        active_->fetch_add(1, std::memory_order_seq_cst);
        if (loading_->load(std::memory_order_seq_cst)) {
            active_->fetch_sub(1, std::memory_order_seq_cst);
            return false;
        }
        entered_ = true;
        return true;
    }

    ~RealtimeSection() noexcept {
        if (entered_) active_->fetch_sub(1, std::memory_order_seq_cst);
    }

private:
    std::atomic<bool>* loading_ = nullptr;
    std::atomic<unsigned>* active_ = nullptr;
    bool entered_ = false;
};

/** 音频回调为单一串行线程，禁止锁/分配/日志（每拍打点日志例外）；控制线程参数经 std::atomic 交换、在 callback 入口一次性加载；Clock 仅 callback 线程访问；样本更新等待在途 callback。 */
class AudioEngine {
public:
    enum class State : int { Idle = 0, Running = 1, Paused = 2 };
    enum class AccentMode : int {
        AllHeavy = 0, AllLight = 1, Every2 = 2, Every2Light = 3, Every4 = 4, Every4Light = 5
    };

    AudioEngine() = default;
    ~AudioEngine() { Stop(); }

    void Start(double bpm) noexcept {
        if (IsAudioCallbackThread()) return;
        std::lock_guard<std::mutex> controlLock(controlMutex_);
        state_.store(State::Idle, std::memory_order_release);
        {
            SampleUpdateScope scope(*this);
            while (callbacksInFlight_.load(std::memory_order_seq_cst) != 0) {
                std::this_thread::yield();
            }
            bpm_.store(beat::SanitizeBpm(bpm), std::memory_order_relaxed);
            beatSeq_.store(0, std::memory_order_relaxed);
            framesRendered_.store(0, std::memory_order_relaxed);
            pendingChimeTriggers_.store(0, std::memory_order_relaxed);
            tickPlayer_.Stop();
            tickLoPlayer_.Stop();
            chimePlayer_.Stop();
            currentHeavy_ = true;
            pauseVoiceResetPending_.store(false, std::memory_order_release);
            // generation 合并请求：callback 应用最新 BPM 并重置相位
            startGeneration_.fetch_add(1, std::memory_order_release);
        }
        // 等加载期间被拒绝的回调退出后再发布 Running，避免其随后看到 Running 而静音推进时间轴
        while (callbacksInFlight_.load(std::memory_order_seq_cst) != 0) {
            std::this_thread::yield();
        }
        state_.store(State::Running, std::memory_order_release);
    }

    void Stop() noexcept {
        if (IsAudioCallbackThread()) {
            state_.store(State::Idle, std::memory_order_release);
            pendingChimeTriggers_.store(0, std::memory_order_relaxed);
            return;
        }
        std::lock_guard<std::mutex> controlLock(controlMutex_);
        state_.store(State::Idle, std::memory_order_release);
        pendingChimeTriggers_.store(0, std::memory_order_relaxed);
        SampleUpdateScope scope(*this);
        // 加载拒绝回调不进入 activeCallbacks_，但可能仍在推进时钟/帧轴；等它们全部退出再返回。
        while (callbacksInFlight_.load(std::memory_order_seq_cst) != 0) {
            std::this_thread::yield();
        }
        tickPlayer_.Stop();
        tickLoPlayer_.Stop();
        chimePlayer_.Stop();
        pauseVoiceResetPending_.store(false, std::memory_order_release);
    }

    void Pause() noexcept {
        std::unique_lock<std::mutex> controlLock(controlMutex_, std::defer_lock);
        if (!IsAudioCallbackThread()) controlLock.lock();
        state_.store(State::Paused, std::memory_order_release);
        pendingChimeTriggers_.store(0, std::memory_order_relaxed);
        // 流可能暂停后不再回调，由下一次音频回调（含 Resume 后首个）停止并清空 voice
        pauseVoiceResetPending_.store(true, std::memory_order_release);
    }

    void Resume() noexcept {
        std::unique_lock<std::mutex> controlLock(controlMutex_, std::defer_lock);
        if (!IsAudioCallbackThread()) controlLock.lock();
        State expected = State::Paused;
        state_.compare_exchange_strong(expected, State::Running,
                                       std::memory_order_release,
                                       std::memory_order_acquire);
    }

    void SetBpm(double bpm) noexcept {
        // 非有限 BPM 回落默认值、越界夹取，避免 framesPerTick 退化。
        bpm_.store(beat::SanitizeBpm(bpm), std::memory_order_relaxed);
    }

    void SetTickVolume(double vol) noexcept {
        tickGain_.store(vol, std::memory_order_relaxed);
    }

    void SetChimeVolume(double vol) noexcept {
        chimeGain_.store(vol, std::memory_order_relaxed);
    }

    void SetAccentMode(int mode) noexcept {
        if (mode < static_cast<int>(AccentMode::AllHeavy) ||
            mode > static_cast<int>(AccentMode::Every4Light)) {
            mode = static_cast<int>(AccentMode::AllHeavy);
        }
        accentMode_.store(mode, std::memory_order_relaxed);
    }

    /** 输出总增益（x1/x2/x3）：混音时乘入 tick/chime，末级由 Limiter 限幅兜底。 */
    void SetOutputGain(double gain) noexcept {
        outputGain_.store(gain, std::memory_order_relaxed);
    }

    /** 请求更新采样率，由下一次 callback 应用；非法值（含 0）丢弃。 */
    void SetSampleRate(int sr) noexcept {
        if (!beat::IsValidSampleRate(sr)) return;
        requestedSampleRate_.store(sr, std::memory_order_relaxed);
    }

    void TriggerChime() noexcept {
        std::unique_lock<std::mutex> controlLock(controlMutex_, std::defer_lock);
        if (!IsAudioCallbackThread()) controlLock.lock();
        if (state_.load(std::memory_order_acquire) != State::Running) return;
        // Voice 由 callback 线程独占，控制线程只排队有界请求
        unsigned pending = pendingChimeTriggers_.load(std::memory_order_relaxed);
        while (pending < SamplePlayer::kVoices &&
               !pendingChimeTriggers_.compare_exchange_weak(
                       pending, pending + 1,
                       std::memory_order_release,
                       std::memory_order_relaxed)) {
        }
    }

    [[nodiscard]] State GetState() const noexcept {
        return state_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::uint64_t GetBeatSeq() const noexcept {
        return beatSeq_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] bool IsLoading() const noexcept {
        return loading_.load(std::memory_order_acquire);
    }

    /** 每拍回调（音频线程内同步调用，beatSeq 从 1 起）。注册信息用 seqlock 发布：
     *  奇数→写字段→偶数，读侧校验前后序号一致，避免指针成对性被撕裂；写侧无互斥，调用方需保证单线程。 */
    using TickCallback = void (*)(void* userData, std::uint64_t beatSeq,
                                  std::uint64_t framePos, int sampleRate);
    void SetTickCallback(TickCallback cb, void* userData) noexcept {
        tickCallbackSeq_.fetch_add(1, std::memory_order_acq_rel);
        tickCallback_.store(cb, std::memory_order_relaxed);
        tickCallbackUserData_.store(userData, std::memory_order_relaxed);
        tickCallbackSeq_.fetch_add(1, std::memory_order_release);
    }

    void LoadChimeSamples(const float* data, size_t length) noexcept {
        SampleUpdateScope scope(*this);
        if (!scope.Entered()) return;
        chimePlayer_.Load(data, length);
    }

    /** 运行时替换 tick 样本：更新期间 callback 输出静音；音频线程内调用会被拒绝。 */
    void LoadSoundPack(const float* tickHi, size_t tickHiLen,
                        const float* tickLo, size_t tickLoLen) noexcept {
        SampleUpdateScope scope(*this);
        if (!scope.Entered()) return;
        tickPlayer_.Load(tickHi, tickHiLen);
        tickLoPlayer_.Load(tickLo, tickLoLen);
    }

    void OnAudioCallback(float* out, int numFrames) noexcept {
        struct CallbackFlightGuard {
            std::atomic<unsigned>& count;
            explicit CallbackFlightGuard(std::atomic<unsigned>& c) noexcept : count(c) {
                count.fetch_add(1, std::memory_order_seq_cst);
            }
            ~CallbackFlightGuard() { count.fetch_sub(1, std::memory_order_seq_cst); }
        } callbackFlightGuard{callbacksInFlight_};
        // 标记当前线程属于哪个引擎的音频回调：防止同实例 Load* 自等死锁，跨实例仍可正常调用
        struct AudioThreadScope {
            const AudioEngine* previous;
            explicit AudioThreadScope(const AudioEngine* owner) noexcept
                : previous(audioCallbackOwner_) {
                audioCallbackOwner_ = owner;
            }
            ~AudioThreadScope() noexcept { audioCallbackOwner_ = previous; }
        } audioThreadScope(this);
#ifndef NDEBUG
        if (callbackActive_.test_and_set(std::memory_order_acquire)) {
            assert(false && "AudioEngine::OnAudioCallback must not be reentrant");
            return;
        }
        struct CallbackReentryGuard {
            std::atomic_flag& active;
            ~CallbackReentryGuard() { active.clear(std::memory_order_release); }
        } callbackReentryGuard{callbackActive_};
#endif
        RealtimeSection section;
        if (!section.TryEnter(loading_, activeCallbacks_)) {
            WriteSilence(out, numFrames);
            // 加载期间真实流仍在消耗帧数：运行中先应用挂起参数，再推进相位与帧轴；
            // 跨过的拍点保留绝对序号（不回调/不发声），Paused/Idle 保持冻结。
            if (state_.load(std::memory_order_acquire) == State::Running) {
                ApplyPendingParameters();
                for (int i = 0; i < numFrames; ++i) {
                    if (clock_.Advance()) beatSeq_.fetch_add(1, std::memory_order_relaxed);
                }
                framesRendered_.fetch_add(static_cast<std::uint64_t>(numFrames),
                                          std::memory_order_relaxed);
            }
            return;
        }
        if (pauseVoiceResetPending_.exchange(false, std::memory_order_acq_rel)) {
            tickPlayer_.Stop();
            tickLoPlayer_.Stop();
            chimePlayer_.Stop();
        }
        if (state_.load(std::memory_order_acquire) != State::Running) {
            WriteSilence(out, numFrames);
            return;
        }

        ApplyPendingParameters();
        float outGain = static_cast<float>(outputGain_.load(std::memory_order_relaxed));
        float tickGain = static_cast<float>(tickGain_.load(std::memory_order_relaxed)) * outGain;
        float chimeGain = static_cast<float>(chimeGain_.load(std::memory_order_relaxed)) * outGain;
        int accentMode = accentMode_.load(std::memory_order_relaxed);

        const unsigned chimeCount = pendingChimeTriggers_.exchange(0, std::memory_order_acquire);
        for (unsigned i = 0; i < chimeCount; ++i) {
            chimePlayer_.Play();
        }
        // 每拍回调注册信息一次性快照（seqlock），循环内只用局部变量
        const TickCallbackSnapshot tickCb = LoadTickCallback();
        // 两路 player 都要推进以让长尾自然结束，只混入当前拍对应的一路
        int processedFrames = 0;
        for (int i = 0; i < numFrames; ++i) {
            if (state_.load(std::memory_order_acquire) != State::Running) {
                WriteSilence(out + i, numFrames - i);
                break;
            }
            if (clock_.Advance()) {
                const std::uint64_t beatSeq =
                        beatSeq_.fetch_add(1, std::memory_order_relaxed) + 1;
                if (tickCb.callback != nullptr) {
                    tickCb.callback(tickCb.userData, beatSeq,
                                    framesRendered_.load(std::memory_order_relaxed)
                                            + static_cast<std::uint64_t>(i),
                                    appliedSampleRate_);
                }
                currentHeavy_ = IsAccentBeat(accentMode, beatSeq);
                if (currentHeavy_) {
                    tickPlayer_.Play();
                } else {
                    tickLoPlayer_.Play();
                }
            }
            float hiSample  = tickPlayer_.ReadOne();
            float loSample  = tickLoPlayer_.ReadOne();
            float tickSample = currentHeavy_ ? hiSample : loSample;
            float chimeSample = chimePlayer_.ReadOne();
            out[i] = tickSample * tickGain + chimeSample * chimeGain;
            processedFrames = i + 1;
            if (state_.load(std::memory_order_acquire) != State::Running) {
                WriteSilence(out + i + 1, numFrames - i - 1);
                break;
            }
        }
        framesRendered_.fetch_add(static_cast<std::uint64_t>(processedFrames),
                                  std::memory_order_relaxed);

        Limiter::ProcessHard(out, numFrames);
    }

private:
    void ApplyPendingParameters() noexcept {
        const int requestedSampleRate = requestedSampleRate_.load(std::memory_order_relaxed);
        if (requestedSampleRate != appliedSampleRate_) {
            clock_.SetSampleRate(requestedSampleRate);
            appliedSampleRate_ = requestedSampleRate;
        }

        const std::uint64_t startGeneration =
                startGeneration_.load(std::memory_order_acquire);
        if (startGeneration != appliedStartGeneration_) {
            clock_.SetBPM(bpm_.load(std::memory_order_relaxed));
            appliedStartGeneration_ = startGeneration;
        }

        const double bpm = bpm_.load(std::memory_order_relaxed);
        if (std::abs(bpm - clock_.GetBPM()) > 1e-9) {
            clock_.SetBPMPreservePhase(bpm);
        }
    }

    [[nodiscard]] static bool IsAccentBeat(int mode, std::uint64_t beatSeq) noexcept {
        switch (static_cast<AccentMode>(mode)) {
            case AccentMode::AllHeavy:    return true;
            case AccentMode::AllLight:    return false;
            case AccentMode::Every2:      return (beatSeq % 2) == 1;
            case AccentMode::Every2Light: return (beatSeq % 2) != 1;
            case AccentMode::Every4:      return (beatSeq % 4) == 1;
            case AccentMode::Every4Light: return (beatSeq % 4) != 1;
        }
        return true;
    }

    /** 每拍回调注册信息的只读快照（seqlock 保证 callback 与 userData 成对）。 */
    struct TickCallbackSnapshot {
        TickCallback callback;
        void* userData;
    };

    [[nodiscard]] TickCallbackSnapshot LoadTickCallback() const noexcept {
        for (int attempt = 0; attempt < 4; ++attempt) {
            const unsigned seq = tickCallbackSeq_.load(std::memory_order_acquire);
            if ((seq & 1u) != 0u) continue;
            TickCallback callback = tickCallback_.load(std::memory_order_acquire);
            void* userData = tickCallbackUserData_.load(std::memory_order_acquire);
            if (tickCallbackSeq_.load(std::memory_order_acquire) == seq) {
                return {callback, userData};
            }
        }
        return {nullptr, nullptr};   // 连续竞争：跳过本 buffer 的回调，不阻塞实时线程
    }

    /** RAII 样本更新闸门：音频线程拒绝进入（否则等自己而死锁），并保证 loading_ 复位。 */
    class SampleUpdateScope {
    public:
        explicit SampleUpdateScope(AudioEngine& engine) noexcept
            : engine_(engine), entered_(engine.BeginSampleUpdate()) {}
        ~SampleUpdateScope() noexcept {
            if (entered_) engine_.EndSampleUpdate();
        }
        SampleUpdateScope(const SampleUpdateScope&) = delete;
        SampleUpdateScope& operator=(const SampleUpdateScope&) = delete;
        [[nodiscard]] bool Entered() const noexcept { return entered_; }

    private:
        AudioEngine& engine_;
        bool entered_;
    };

    [[nodiscard]] bool IsAudioCallbackThread() const noexcept {
        return audioCallbackOwner_ == this;
    }

    [[nodiscard]] bool BeginSampleUpdate() noexcept {
        // 实时线程上直接拒绝：它会等 activeCallbacks_ 归零，也就是等自己；
        // 不能用 assert，abort 会拖死整机音频
        if (IsAudioCallbackThread()) return false;
        while (sampleUpdateLock_.test_and_set(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        loading_.store(true, std::memory_order_seq_cst);
        while (activeCallbacks_.load(std::memory_order_seq_cst) != 0) {
            std::this_thread::yield();
        }
        return true;
    }

    void EndSampleUpdate() noexcept {
        loading_.store(false, std::memory_order_seq_cst);
        sampleUpdateLock_.clear(std::memory_order_release);
    }

    Clock clock_;
    SamplePlayer tickPlayer_;
    SamplePlayer tickLoPlayer_;
    SamplePlayer chimePlayer_;

    std::atomic<bool> loading_{false};
    std::atomic<unsigned> activeCallbacks_{0};
    std::atomic<unsigned> callbacksInFlight_{0};
    std::atomic_flag sampleUpdateLock_ = ATOMIC_FLAG_INIT;
    // 串行化控制侧状态转换与 pending 计数；音频回调永不获取。
    std::mutex controlMutex_;
    std::atomic_flag callbackActive_ = ATOMIC_FLAG_INIT;
    std::atomic<unsigned> pendingChimeTriggers_{0};
    std::atomic<bool> pauseVoiceResetPending_{false};

    std::atomic<double> bpm_{beat::kDefaultBpm};
    std::atomic<std::uint64_t> startGeneration_{0};
    // callback 之间的多次采样率更新会合并为最后一个值。
    std::atomic<int> requestedSampleRate_{beat::kDefaultSampleRate};
    // 仅由 OnAudioCallback 所在线程访问。
    std::uint64_t appliedStartGeneration_ = 0;
    int appliedSampleRate_ = beat::kDefaultSampleRate;
    std::atomic<double> tickGain_{beat::kDefaultTickGain};
    std::atomic<double> chimeGain_{beat::kDefaultChimeGain};
    std::atomic<int> accentMode_{static_cast<int>(AccentMode::AllHeavy)};
    // 当前拍用 hi 还是 lo：触发时更新，尾音期间保持不变
    bool currentHeavy_ = true;
    std::atomic<double> outputGain_{beat::kDefaultOutputGain};

    std::atomic<State> state_{State::Idle};

    std::atomic<std::uint64_t> beatSeq_{0};
    std::atomic<std::uint64_t> framesRendered_{0};
    // 每拍回调注册：控制线程用 seqlock 发布，音频线程快照读取
    std::atomic<TickCallback> tickCallback_{nullptr};
    std::atomic<void*> tickCallbackUserData_{nullptr};
    std::atomic<unsigned> tickCallbackSeq_{0};

    // 当前线程正在为哪个 AudioEngine 执行音频回调；供控制/加载方法判断是否本实例回调。
    static inline thread_local const AudioEngine* audioCallbackOwner_ = nullptr;
};
