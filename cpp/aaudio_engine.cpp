#include <jni.h>
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <android/api-level.h>
#include <aaudio/AAudio.h>
#include <dlfcn.h>
#include <time.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "core/AudioEngine.hpp"
#include "core/Constants.hpp"
#include "core/Log.hpp"
#include "core/WavLoader.hpp"

static constexpr const char* kLogTag = "RunBeat-Native";

// 跑在音频回调线程：用裸指针规避 registry 锁
static void LogTick(void* /*userData*/, std::uint64_t beatSeq,
                    std::uint64_t framePos, int sampleRate) {
    spdlog::logger* logger = beat::log::TickLogger();
    if (logger == nullptr) return;
    logger->log(spdlog::level::trace, "beat={} frame={} sr={}", beatSeq, framePos, sampleRate);
}

static AudioEngine gEngine;
static AAudioStream* gStream = nullptr;
static int32_t gStreamSampleRate = beat::kDefaultSampleRate;
static int32_t gStreamChannels = 1;
static std::atomic<bool> gNativeInitialized{false};

// 样本按 gSamplesLoadedRate 保存；采样率变化后据此重采样或重新生成，再推回 gEngine
static std::vector<float> gTickHiSamples;
static std::vector<float> gTickLoSamples;
static std::vector<float> gChimeSamples;
static bool gHaveChimeSamples = false;
static int gSamplesLoadedRate = 0;
static bool gUseAssetSamples = false;

// 流错误标志：errorCallback（音频线程）写入，主线程检查并重建
static std::atomic<bool> gStreamError{false};

// 其它音频在播时（Java 侧 isMusicActive）固定 SHARED 混音，否则 EXCLUSIVE 优先
static std::atomic<bool> gMixWithOthers{false};
static bool gStreamOpenedMixWithOthers = false;

// 音频回调统计：仅无锁原子写，查询在主线程/非实时路径
static std::atomic<std::uint64_t> gCallbackCount{0};
static std::atomic<std::uint64_t> gCallbackFrames{0};
static std::atomic<std::uint32_t> gCallbackLastFrames{0};
static std::atomic<std::uint32_t> gCallbackMinFrames{std::numeric_limits<std::uint32_t>::max()};
static std::atomic<std::uint32_t> gCallbackMaxFrames{0};
static std::atomic<std::int64_t> gStreamActiveNs{0};
static std::atomic<std::int64_t> gStreamRunStartNs{0};
static std::atomic<std::int32_t> gStreamBufferFrames{0};

static std::int64_t MonotonicNowNs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

static void ResetStreamStats() {
    gCallbackCount.store(0, std::memory_order_relaxed);
    gCallbackFrames.store(0, std::memory_order_relaxed);
    gCallbackLastFrames.store(0, std::memory_order_relaxed);
    gCallbackMinFrames.store(std::numeric_limits<std::uint32_t>::max(), std::memory_order_relaxed);
    gCallbackMaxFrames.store(0, std::memory_order_relaxed);
    gStreamActiveNs.store(0, std::memory_order_relaxed);
    gStreamRunStartNs.store(0, std::memory_order_relaxed);
    gStreamBufferFrames.store(0, std::memory_order_relaxed);
}

/** 开始计时一段流实际运行的时段。 */
static void StartStreamRunClock() {
    const std::int64_t now = MonotonicNowNs();
    std::int64_t expected = 0;
    gStreamRunStartNs.compare_exchange_strong(expected, now, std::memory_order_relaxed);
}

/** 暂停/停止流时把当前运行段累计到 gStreamActiveNs。 */
static void StopStreamRunClock() {
    const std::int64_t start = gStreamRunStartNs.exchange(0, std::memory_order_relaxed);
    if (start <= 0) return;
    const std::int64_t now = MonotonicNowNs();
    if (now > start) gStreamActiveNs.fetch_add(now - start, std::memory_order_relaxed);
}

/** errorCallback 只置错误标志；主线程读取统计或重建前在此停钟，避免跨线程竞态。 */
static void StopRunClockIfStreamError() {
    if (gStreamError.load(std::memory_order_relaxed)) StopStreamRunClock();
}

static std::int64_t CurrentStreamActiveNs() {
    std::int64_t total = gStreamActiveNs.load(std::memory_order_relaxed);
    const std::int64_t start = gStreamRunStartNs.load(std::memory_order_relaxed);
    if (start > 0) {
        const std::int64_t now = MonotonicNowNs();
        if (now > start) total += now - start;
    }
    return total;
}

// WAV 失败时的 fallback；sampleRate 必须与流一致，否则音高/时长失真
static void GenerateDefaultTickSamples(std::vector<float>& outTickHi,
                                        std::vector<float>& outTickLo,
                                        int sampleRate) {
    outTickHi = WavGenerator::MakeWoodTick(sampleRate, true);
    outTickLo = WavGenerator::MakeWoodTick(sampleRate, false);
}

static bool LoadWavFromAsset(AAssetManager* mgr, const char* path,
                              std::vector<float>& outSamples, int targetRate) {
    AAsset* asset = AAssetManager_open(mgr, path, AASSET_MODE_BUFFER);
    if (!asset) {
        beat::log::Get(kLogTag)->error("Failed to open asset: {}", path);
        return false;
    }

    const uint8_t* data = static_cast<const uint8_t*>(AAsset_getBuffer(asset));
    off_t size = AAsset_getLength(asset);

    WavLoader loader;
    bool ok = loader.Load(data, static_cast<size_t>(size), targetRate);
    if (ok) {
        outSamples = loader.GetSamples();
        beat::log::Get(kLogTag)->info("Loaded {}: {} samples ({} Hz)", path, outSamples.size(),
                                      targetRate);
    } else {
        beat::log::Get(kLogTag)->error("Failed to parse WAV: {}", path);
    }

    AAsset_close(asset);
    return ok;
}

/** 两个加载入口的公共实现：tickHi 必须成功，tickLo 缺失/失败复用强拍，chime 可跳过。 */
struct SampleLoadResult {
    bool hiOk;
    bool loOk;
    bool chimeOk;
};

static SampleLoadResult LoadSamplesIntoEngine(AAssetManager* mgr, const char* tickHiPath,
                                              const char* tickLoPath, const char* chimePath) {
    SampleLoadResult result{false, false, false};
    if (!mgr || tickHiPath == nullptr || tickHiPath[0] == '\0') return result;

    const int targetRate = gStreamSampleRate;
    std::vector<float> hiSamples;
    result.hiOk = LoadWavFromAsset(mgr, tickHiPath, hiSamples, targetRate)
                  && !hiSamples.empty();
    if (!result.hiOk) {
        beat::log::Get(kLogTag)->error("LoadSamplesIntoEngine: failed to load tickHi");
        return result;
    }

    std::vector<float> loSamples;
    if (tickLoPath != nullptr && tickLoPath[0] != '\0') {
        result.loOk = LoadWavFromAsset(mgr, tickLoPath, loSamples, targetRate)
                      && !loSamples.empty();
    }

    std::vector<float> chimeSamples;
    bool chimeLoaded = false;
    if (chimePath != nullptr && chimePath[0] != '\0') {
        result.chimeOk = LoadWavFromAsset(mgr, chimePath, chimeSamples, targetRate)
                         && !chimeSamples.empty();
        chimeLoaded = result.chimeOk;
    } else {
        result.chimeOk = true;
    }

    gEngine.LoadSoundPack(hiSamples.data(), hiSamples.size(),
                          result.loOk ? loSamples.data() : hiSamples.data(),
                          result.loOk ? loSamples.size() : hiSamples.size());
    gTickHiSamples = hiSamples;
    gTickLoSamples = result.loOk ? loSamples : hiSamples;
    gSamplesLoadedRate = targetRate;
    gUseAssetSamples = true;

    if (chimeLoaded) {
        gEngine.LoadChimeSamples(chimeSamples.data(), chimeSamples.size());
        gChimeSamples = chimeSamples;
        gHaveChimeSamples = true;
    }

    beat::log::Get(kLogTag)->info("Samples loaded @{} Hz: hi={} lo={} chime={}",
                                  targetRate, result.hiOk ? "ok" : "FAIL",
                                  result.loOk ? "ok" : "reuse-hi",
                                  (chimePath && chimePath[0]) ? (result.chimeOk ? "ok" : "FAIL") : "skipped");
    return result;
}

/** 采样率变化后重采样音色（音高/时长）；节拍速度由 Clock::SetSampleRate 负责。 */
static void ReloadSamplesIfSampleRateChanged() {
    if (gSamplesLoadedRate <= 0 || gSamplesLoadedRate == gStreamSampleRate) return;

    if (gUseAssetSamples) {
        gTickHiSamples = WavLoader::Resample(gTickHiSamples, gSamplesLoadedRate,
                                             gStreamSampleRate);
        gTickLoSamples = WavLoader::Resample(gTickLoSamples, gSamplesLoadedRate,
                                             gStreamSampleRate);
        gEngine.LoadSoundPack(gTickHiSamples.data(), gTickHiSamples.size(),
                              gTickLoSamples.data(), gTickLoSamples.size());
        if (gHaveChimeSamples) {
            gChimeSamples = WavLoader::Resample(gChimeSamples, gSamplesLoadedRate,
                                                gStreamSampleRate);
            gEngine.LoadChimeSamples(gChimeSamples.data(), gChimeSamples.size());
        }
    } else {
        std::vector<float> tickHi, tickLo;
        GenerateDefaultTickSamples(tickHi, tickLo, gStreamSampleRate);
        gEngine.LoadSoundPack(tickHi.data(), tickHi.size(),
                              tickLo.data(), tickLo.size());
        gTickHiSamples = std::move(tickHi);
        gTickLoSamples = std::move(tickLo);
    }
    beat::log::Get(kLogTag)->info("Samples reloaded for sample-rate change: {} → {} Hz",
                                  gSamplesLoadedRate, gStreamSampleRate);
    gSamplesLoadedRate = gStreamSampleRate;
}

static aaudio_data_callback_result_t dataCallback(
        AAudioStream* /*stream*/, void* /*userData*/, void* audioData, int32_t numFrames) {
    const std::uint32_t frames = numFrames > 0 ? static_cast<std::uint32_t>(numFrames) : 0u;
    gCallbackCount.fetch_add(1, std::memory_order_relaxed);
    gCallbackFrames.fetch_add(frames, std::memory_order_relaxed);
    gCallbackLastFrames.store(frames, std::memory_order_relaxed);
    std::uint32_t minFrames = gCallbackMinFrames.load(std::memory_order_relaxed);
    while (frames < minFrames &&
           !gCallbackMinFrames.compare_exchange_weak(minFrames, frames, std::memory_order_relaxed)) {
    }
    std::uint32_t maxFrames = gCallbackMaxFrames.load(std::memory_order_relaxed);
    while (frames > maxFrames &&
           !gCallbackMaxFrames.compare_exchange_weak(maxFrames, frames, std::memory_order_relaxed)) {
    }

    gEngine.OnAudioCallback(static_cast<float*>(audioData), numFrames);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void errorCallback(AAudioStream* /*stream*/, void* /*userData*/, aaudio_result_t error) {
    beat::log::Get(kLogTag)->warn("stream error: {}", error);
    // 不可在 error callback 内调用任何 AAudio API；只置标志，由主线程停钟并重建
    gStreamError.store(true, std::memory_order_relaxed);
}

/** 声明流用途为媒体/音乐；setUsage/setContentType 自 API 28 才有，故 dlsym 取用。 */
static void ApplyMediaStreamAttributes(AAudioStreamBuilder* builder) {
    if (android_get_device_api_level() < 28) return;
    typedef void (*SetUsageFn)(AAudioStreamBuilder*, aaudio_usage_t);
    typedef void (*SetContentTypeFn)(AAudioStreamBuilder*, aaudio_content_type_t);
    static SetUsageFn setUsage =
            reinterpret_cast<SetUsageFn>(dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setUsage"));
    static SetContentTypeFn setContentType =
            reinterpret_cast<SetContentTypeFn>(dlsym(RTLD_DEFAULT, "AAudioStreamBuilder_setContentType"));
    if (setUsage) setUsage(builder, AAUDIO_USAGE_MEDIA);
    if (setContentType) setContentType(builder, AAUDIO_CONTENT_TYPE_MUSIC);
}

static bool OpenStream() {
    if (gStream != nullptr) return true;

    AAudioStreamBuilder* builder = nullptr;
    aaudio_result_t result = AAudio_createStreamBuilder(&builder);
    if (result != AAUDIO_OK) {
        beat::log::Get(kLogTag)->error("AAudio_createStreamBuilder failed: {}", result);
        return false;
    }

    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    ApplyMediaStreamAttributes(builder);
    // 固定 mono；开流后校验实际声道数，非 mono 直接关流失败
    AAudioStreamBuilder_setChannelCount(builder, 1);
    AAudioStreamBuilder_setSampleRate(builder, beat::kDefaultSampleRate);
    AAudioStreamBuilder_setDataCallback(builder, dataCallback, nullptr);
    AAudioStreamBuilder_setErrorCallback(builder, errorCallback, nullptr);

    const bool mixWithOthers = gMixWithOthers.load(std::memory_order_relaxed);
    if (mixWithOthers) {
        AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
        result = AAudioStreamBuilder_openStream(builder, &gStream);
    } else {
        AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_EXCLUSIVE);
        result = AAudioStreamBuilder_openStream(builder, &gStream);
        if (result != AAUDIO_OK) {
            beat::log::Get(kLogTag)->warn("EXCLUSIVE mode failed ({}), fallback to SHARED", result);
            AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
            result = AAudioStreamBuilder_openStream(builder, &gStream);
        }
    }

    AAudioStreamBuilder_delete(builder);

    if (result != AAUDIO_OK) {
        beat::log::Get(kLogTag)->error("AAudioStreamBuilder_openStream failed: {}", result);
        gStream = nullptr;
        return false;
    }

    gStreamOpenedMixWithOthers = mixWithOthers;

    gStreamChannels = AAudioStream_getChannelCount(gStream);
    if (gStreamChannels != 1) {
        beat::log::Get(kLogTag)->error("stream returned channel count {}, expected mono",
                                       gStreamChannels);
        AAudioStream_close(gStream);
        gStream = nullptr;
        return false;
    }

    gStreamSampleRate = AAudioStream_getSampleRate(gStream);
    if (!beat::IsValidSampleRate(gStreamSampleRate)) {
        // 0 会让 Clock 的 BPM 更新静默失效，必须回落默认值
        beat::log::Get(kLogTag)->error("stream returned invalid sample rate {}, falling back to {}",
                                       gStreamSampleRate, beat::kDefaultSampleRate);
        gStreamSampleRate = beat::kDefaultSampleRate;
    }
    ReloadSamplesIfSampleRateChanged();
    gEngine.SetSampleRate(gStreamSampleRate);

    // 2 burst 缓冲降低 underrun
    const int32_t framesPerBurst = AAudioStream_getFramesPerBurst(gStream);
    const int32_t requestedBufferFrames = framesPerBurst * 2;
    const aaudio_result_t bufferResult =
            AAudioStream_setBufferSizeInFrames(gStream, requestedBufferFrames);
    const int32_t bufferFrames = bufferResult >= 0
            ? bufferResult
            : AAudioStream_getBufferSizeInFrames(gStream);
    if (bufferResult < 0) {
        beat::log::Get(kLogTag)->warn("setBufferSizeInFrames({}) failed: {}, actual buffer={}",
                                      requestedBufferFrames, bufferResult, bufferFrames);
    }

    ResetStreamStats();
    gStreamBufferFrames.store(bufferFrames, std::memory_order_relaxed);

    beat::log::Get(kLogTag)->info("stream opened: {} Hz, {} ch, {} mode, burst={}, buffer={}",
                                  gStreamSampleRate, gStreamChannels,
                                  AAudioStream_getSharingMode(gStream) == AAUDIO_SHARING_MODE_EXCLUSIVE
                                      ? "EXCLUSIVE" : "SHARED",
                                  framesPerBurst, bufferFrames);

    return true;
}

static void CloseStream() {
    if (gStream != nullptr) {
        AAudioStream_requestStop(gStream);
        AAudioStream_close(gStream);
        gStream = nullptr;
        gStreamOpenedMixWithOthers = false;
        ResetStreamStats();
        beat::log::Get(kLogTag)->info("stream closed");
    }
}

/** 确保存在可启动的流：无流时打开；sharing 偏好变化且流未运行时按当前偏好重开。 */
static bool EnsureStreamOpen() {
    if (gStream != nullptr) {
        const bool wantShared = gMixWithOthers.load(std::memory_order_relaxed);
        const bool actualShared =
                AAudioStream_getSharingMode(gStream) == AAUDIO_SHARING_MODE_SHARED;
        // EXCLUSIVE 优先失败后回退 SHARED 属预期，偏好未变时不反复重开
        const bool modeMatches = wantShared
                ? actualShared
                : (!actualShared || !gStreamOpenedMixWithOthers);
        if (modeMatches) {
            gStreamOpenedMixWithOthers = wantShared;
            return true;
        }
        const aaudio_stream_state_t state = AAudioStream_getState(gStream);
        if (state == AAUDIO_STREAM_STATE_STARTED || state == AAUDIO_STREAM_STATE_STARTING) {
            return true;
        }
        beat::log::Get(kLogTag)->info("EnsureStreamOpen: sharing mode changed, reopening stream");
        CloseStream();
    }
    return OpenStream();
}

/** 幂等启动：已 STARTED/STARTING 时直接成功，避免重复 requestStart 触发 INVALID_STATE 拆流。 */
static bool EnsureStreamStarted() {
    if (gStream == nullptr) return false;
    const aaudio_stream_state_t state = AAudioStream_getState(gStream);
    if (state == AAUDIO_STREAM_STATE_STARTED || state == AAUDIO_STREAM_STATE_STARTING) {
        if (gStreamError.load(std::memory_order_relaxed)) {
            beat::log::Get(kLogTag)->error("EnsureStreamStarted: stream error flagged");
            return false;
        }
        return true;
    }
    if (state == AAUDIO_STREAM_STATE_DISCONNECTED ||
        state == AAUDIO_STREAM_STATE_CLOSING ||
        state == AAUDIO_STREAM_STATE_CLOSED ||
        state == AAUDIO_STREAM_STATE_UNINITIALIZED) {
        beat::log::Get(kLogTag)->error("EnsureStreamStarted: stream not startable (state={})",
                                       static_cast<int>(state));
        return false;
    }
    const aaudio_result_t r = AAudioStream_requestStart(gStream);
    if (r != AAUDIO_OK) {
        beat::log::Get(kLogTag)->error("EnsureStreamStarted: requestStart failed: {}", r);
        return false;
    }
    if (gStreamError.load(std::memory_order_relaxed)) {
        beat::log::Get(kLogTag)->error("EnsureStreamStarted: stream error during start");
        return false;
    }
    StartStreamRunClock();
    return true;
}

static void RequestStreamPause() {
    if (gStream == nullptr) return;
    const aaudio_stream_state_t state = AAudioStream_getState(gStream);
    if (state != AAUDIO_STREAM_STATE_STARTED &&
        state != AAUDIO_STREAM_STATE_STARTING &&
        state != AAUDIO_STREAM_STATE_PAUSING) {
        return;
    }
    const aaudio_result_t r = AAudioStream_requestPause(gStream);
    if (r != AAUDIO_OK) {
        beat::log::Get(kLogTag)->error("requestPause failed: {}", r);
    } else {
        StopStreamRunClock();
    }
}

static void RequestStreamStop() {
    if (gStream == nullptr) return;
    const aaudio_stream_state_t state = AAudioStream_getState(gStream);
    if (state == AAUDIO_STREAM_STATE_OPEN ||
        state == AAUDIO_STREAM_STATE_STOPPED ||
        state == AAUDIO_STREAM_STATE_CLOSED ||
        state == AAUDIO_STREAM_STATE_UNINITIALIZED) {
        return;
    }
    const aaudio_result_t r = AAudioStream_requestStop(gStream);
    if (r != AAUDIO_OK) {
        beat::log::Get(kLogTag)->error("requestStop failed: {}", r);
    } else {
        StopStreamRunClock();
    }
}

// 必须在非音频线程调用
static bool RebuildStream() {
    beat::log::Get(kLogTag)->info("RebuildStream: closing dead stream");
    CloseStream();

    if (!OpenStream()) return false;

    // 仅 Running 需要流在跑；其余状态保持流已打开未启动
    AudioEngine::State s = gEngine.GetState();
    if (s == AudioEngine::State::Running) {
        if (!EnsureStreamStarted()) {
            CloseStream();
            return false;
        }
        beat::log::Get(kLogTag)->info("RebuildStream: stream restarted (state={})",
                                      static_cast<int>(s));
    } else {
        beat::log::Get(kLogTag)->info("RebuildStream: engine state={}, stream opened but not started",
                                      static_cast<int>(s));
    }
    return true;
}

// Activity 与 sticky Service 共用入口；不在初始化阶段开流
static void InitializeEngine() {
    if (!gNativeInitialized.load(std::memory_order_acquire)) {
        std::vector<float> tickHi, tickLo;
        GenerateDefaultTickSamples(tickHi, tickLo, beat::kDefaultSampleRate);
        gEngine.LoadSoundPack(tickHi.data(), tickHi.size(),
                              tickLo.data(), tickLo.size());

        gTickHiSamples = std::move(tickHi);
        gTickLoSamples = std::move(tickLo);
        gSamplesLoadedRate = beat::kDefaultSampleRate;
        gUseAssetSamples = false;
        gNativeInitialized.store(true, std::memory_order_release);
    }
    gEngine.SetTickCallback(&LogTick, nullptr);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_runbeat_audio_AudioEngine_nativeInitRaw(JNIEnv* /*env*/, jclass /*clazz*/) {
    beat::log::Get(kLogTag)->info("nativeInit");
    InitializeEngine();
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_runbeat_audio_AudioEngine_nativeStartRaw(JNIEnv * /*env*/, jclass /*clazz*/, jdouble bpm) {
    beat::log::Get(kLogTag)->info("nativeStart({:.1f})", bpm);
    if (gStreamError.exchange(false, std::memory_order_acq_rel)) {
        CloseStream();
    }
    InitializeEngine();
    if (!EnsureStreamOpen()) {
        beat::log::Get(kLogTag)->error("nativeStart: stream open failed");
        gEngine.Stop();
        CloseStream();
        return JNI_FALSE;
    }
    gEngine.Start(static_cast<double>(bpm));
    if (!EnsureStreamStarted()) {
        beat::log::Get(kLogTag)->error("nativeStart: stream start failed");
        gEngine.Stop();
        CloseStream();
        return JNI_FALSE;
    }
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_runbeat_audio_AudioEngine_nativeStopRaw(JNIEnv * /*env*/, jclass /*clazz*/) {
    beat::log::Get(kLogTag)->info("nativeStop");
    gEngine.Stop();
    RequestStreamStop();
}

extern "C" JNIEXPORT void JNICALL
Java_com_runbeat_audio_AudioEngine_nativePauseRaw(JNIEnv * /*env*/, jclass /*clazz*/) {
    beat::log::Get(kLogTag)->info("nativePause");
    gEngine.Pause();
    RequestStreamPause();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_runbeat_audio_AudioEngine_nativeResumeRaw(JNIEnv * /*env*/, jclass /*clazz*/) {
    beat::log::Get(kLogTag)->info("nativeResume");
    if (gEngine.GetState() == AudioEngine::State::Idle) {
        beat::log::Get(kLogTag)->warn("nativeResume: engine idle, ignored");
        return JNI_FALSE;
    }
    if (gStreamError.exchange(false, std::memory_order_acq_rel)) {
        CloseStream();
    }
    InitializeEngine();
    if (!EnsureStreamOpen()) {
        beat::log::Get(kLogTag)->error("nativeResume: stream open failed");
        CloseStream();
        return JNI_FALSE;
    }
    gEngine.Resume();
    if (!EnsureStreamStarted()) {
        beat::log::Get(kLogTag)->error("nativeResume: stream start failed");
        gEngine.Pause();
        CloseStream();
        return JNI_FALSE;
    }
    return JNI_TRUE;
}

// 对应 Java 侧 AudioEngine.STATE_* 常量协议
static_assert(static_cast<int>(AudioEngine::State::Idle) == 0, "State::Idle must match Java STATE_IDLE");
static_assert(static_cast<int>(AudioEngine::State::Running) == 1, "State::Running must match Java STATE_RUNNING");
static_assert(static_cast<int>(AudioEngine::State::Paused) == 2, "State::Paused must match Java STATE_PAUSED");

extern "C" JNIEXPORT jint JNICALL
Java_com_runbeat_audio_AudioEngine_nativeGetStateRaw(JNIEnv* /*env*/, jclass /*clazz*/) {
    return static_cast<jint>(gEngine.GetState());
}

/** XRun（丢帧）累计次数；未开流返回 -1。 */
extern "C" JNIEXPORT jint JNICALL
Java_com_runbeat_audio_AudioEngine_nativeGetXRunCountRaw(JNIEnv* /*env*/, jclass /*clazz*/) {
    if (gStream == nullptr) return -1;
    return static_cast<jint>(AAudioStream_getXRunCount(gStream));
}

/** 流统计：callbacks, totalFrames, lastFrames, minFrames, maxFrames, sampleRate, bufferFrames, activeRunningNs。 */
extern "C" JNIEXPORT jlongArray JNICALL
Java_com_runbeat_audio_AudioEngine_nativeGetStreamStatsRaw(JNIEnv* env, jclass /*clazz*/) {
    StopRunClockIfStreamError();
    constexpr jsize kFields = 8;
    const std::uint64_t callbacks = gCallbackCount.load(std::memory_order_relaxed);
    const std::uint32_t minFrames = callbacks == 0
            ? 0
            : gCallbackMinFrames.load(std::memory_order_relaxed);
    const jlong values[kFields] = {
            static_cast<jlong>(callbacks),
            static_cast<jlong>(gCallbackFrames.load(std::memory_order_relaxed)),
            static_cast<jlong>(gCallbackLastFrames.load(std::memory_order_relaxed)),
            static_cast<jlong>(minFrames),
            static_cast<jlong>(gCallbackMaxFrames.load(std::memory_order_relaxed)),
            static_cast<jlong>(gStreamSampleRate),
            static_cast<jlong>(gStreamBufferFrames.load(std::memory_order_relaxed)),
            static_cast<jlong>(CurrentStreamActiveNs()),
    };
    jlongArray out = env->NewLongArray(kFields);
    if (out != nullptr) {
        env->SetLongArrayRegion(out, 0, kFields, values);
    }
    return out;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_runbeat_audio_AudioEngine_nativeGetBeatSeqRaw(JNIEnv* /*env*/, jclass /*clazz*/) {
    return static_cast<jlong>(gEngine.GetBeatSeq());
}

// setter 多为高频调用，不逐次刷屏；BPM 长按会连续触发，只走 trace。
extern "C" JNIEXPORT void JNICALL
Java_com_runbeat_audio_AudioEngine_nativeSetBpmRaw(JNIEnv * /*env*/, jclass /*clazz*/, jdouble bpm) {
    beat::log::Get(kLogTag)->trace("nativeSetBpm({:.3f})", static_cast<double>(bpm));
    gEngine.SetBpm(static_cast<double>(bpm));
}

extern "C" JNIEXPORT void JNICALL
Java_com_runbeat_audio_AudioEngine_nativeSetTickVolumeRaw(JNIEnv * /*env*/, jclass /*clazz*/, jdouble vol) {
    gEngine.SetTickVolume(static_cast<double>(vol));
}

// PLANNED（整点报时）：Java 层暂未接线，接口保留。
extern "C" JNIEXPORT void JNICALL
Java_com_runbeat_audio_AudioEngine_nativeSetChimeVolumeRaw(JNIEnv * /*env*/, jclass /*clazz*/, jdouble vol) {
    gEngine.SetChimeVolume(static_cast<double>(vol));
}

extern "C" JNIEXPORT void JNICALL
Java_com_runbeat_audio_AudioEngine_nativeSetAccentModeRaw(JNIEnv * /*env*/, jclass /*clazz*/, jint mode) {
    gEngine.SetAccentMode(static_cast<int>(mode));
}

extern "C" JNIEXPORT void JNICALL
Java_com_runbeat_audio_AudioEngine_nativeSetOutputGainRaw(JNIEnv * /*env*/, jclass /*clazz*/, jdouble gain) {
    gEngine.SetOutputGain(static_cast<double>(gain));
}

extern "C" JNIEXPORT void JNICALL
Java_com_runbeat_audio_AudioEngine_nativeSetMixWithOthersRaw(
        JNIEnv * /*env*/, jclass /*clazz*/, jboolean mixWithOthers) {
    gMixWithOthers.store(static_cast<bool>(mixWithOthers), std::memory_order_relaxed);
}

/** 契约：tickHi/tickLo 均成功才 true；chime 可选，缺失或加载失败不影响返回值。 */
extern "C" JNIEXPORT jboolean JNICALL
Java_com_runbeat_audio_AudioEngine_nativeLoadWavAssetsRaw(
        JNIEnv* env, jclass /*clazz*/,
        jobject assetManagerObj,
        jstring tickHiPath, jstring tickLoPath, jstring chimePath) {
    AAssetManager* mgr = AAssetManager_fromJava(env, assetManagerObj);
    if (!mgr) return JNI_FALSE;

    const char* cHi  = (tickHiPath != nullptr) ? env->GetStringUTFChars(tickHiPath, nullptr) : nullptr;
    const char* cLo  = (tickLoPath != nullptr) ? env->GetStringUTFChars(tickLoPath, nullptr) : nullptr;
    const char* cChime = (chimePath != nullptr) ? env->GetStringUTFChars(chimePath, nullptr) : nullptr;

    const SampleLoadResult r = LoadSamplesIntoEngine(mgr, cHi, cLo, cChime);
    const bool ok = r.hiOk && r.loOk;

    if (cHi != nullptr) env->ReleaseStringUTFChars(tickHiPath, cHi);
    if (cLo != nullptr) env->ReleaseStringUTFChars(tickLoPath, cLo);
    if (cChime != nullptr) env->ReleaseStringUTFChars(chimePath, cChime);
    return ok ? JNI_TRUE : JNI_FALSE;
}

/** 契约：仅要求 tickHi 成功；tickLo 缺失/失败时两路复用强拍（单音色）。 */
extern "C" JNIEXPORT jboolean JNICALL
Java_com_runbeat_audio_AudioEngine_nativeLoadSoundPackRaw(
        JNIEnv* env, jclass /*clazz*/,
        jobject assetManagerObj,
        jstring tickHiPath, jstring tickLoPath) {
    AAssetManager* mgr = AAssetManager_fromJava(env, assetManagerObj);
    if (!mgr) return JNI_FALSE;

    const char* cHi = (tickHiPath != nullptr) ? env->GetStringUTFChars(tickHiPath, nullptr) : nullptr;
    const char* cLo = (tickLoPath != nullptr) ? env->GetStringUTFChars(tickLoPath, nullptr) : nullptr;

    const SampleLoadResult r = LoadSamplesIntoEngine(mgr, cHi, cLo, nullptr);  // chime: 不在此入口触碰

    if (cHi != nullptr) env->ReleaseStringUTFChars(tickHiPath, cHi);
    if (cLo != nullptr) env->ReleaseStringUTFChars(tickLoPath, cLo);
    return r.hiOk ? JNI_TRUE : JNI_FALSE;
}

// PLANNED（整点报时）：Java 层暂未接线，接口保留。
extern "C" JNIEXPORT void JNICALL
Java_com_runbeat_audio_AudioEngine_nativeTriggerChimeRaw(JNIEnv * /*env*/, jclass /*clazz*/) {
    gEngine.TriggerChime();
}

// 由 Java 层 1 秒定时器在主线程调用
extern "C" JNIEXPORT jboolean JNICALL
Java_com_runbeat_audio_AudioEngine_nativeRebuildStreamIfNeededRaw(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    if (!gStreamError.load(std::memory_order_relaxed)) {
        return JNI_FALSE;
    }
    StopRunClockIfStreamError();
    gStreamError.store(false, std::memory_order_relaxed);
    beat::log::Get(kLogTag)->info("nativeRebuildStreamIfNeeded: rebuilding");
    const bool rebuilt = RebuildStream();
    if (!rebuilt) gStreamError.store(true, std::memory_order_release);
    return rebuilt ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_runbeat_audio_AudioEngine_nativeDestroyRaw(JNIEnv* /*env*/, jclass /*clazz*/) {
    beat::log::Get(kLogTag)->info("nativeDestroy");
    gEngine.Stop();
    CloseStream();
    // 释放样本缓存并复位初始化状态，下次初始化重新生成/加载音色
    gTickHiSamples.clear();
    gTickLoSamples.clear();
    gChimeSamples.clear();
    gHaveChimeSamples = false;
    gSamplesLoadedRate = 0;
    gUseAssetSamples = false;
    gStreamError.store(false, std::memory_order_relaxed);
    gNativeInitialized.store(false, std::memory_order_release);
}
