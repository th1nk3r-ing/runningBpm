#include <jni.h>

#include <algorithm>
#include <cstdint>

#include "core/CadenceDetector.hpp"

namespace {

cadence::CadenceDetector gDetector;
// snapshotRaw 字段：0 cadence, 1 avg, 2 max, 3 accuracy, 4 activeSec,
// 5 steps, 6 target, 7 tracking, 8 envelope, 9 accuracyValid, 10 trackedSteps
constexpr int kSnapshotFields = 11;

}

extern "C" {

JNIEXPORT void JNICALL Java_com_runbeat_audio_CadenceNative_resetRaw(JNIEnv*, jclass) {
    gDetector.Reset();
}

JNIEXPORT void JNICALL Java_com_runbeat_audio_CadenceNative_setTargetRaw(JNIEnv*, jclass, jdouble spm) {
    gDetector.SetTarget(static_cast<double>(spm));
}

JNIEXPORT void JNICALL Java_com_runbeat_audio_CadenceNative_setSampleRateRaw(JNIEnv*, jclass, jdouble hz) {
    gDetector.SetSampleRate(static_cast<double>(hz));
}

JNIEXPORT jboolean JNICALL Java_com_runbeat_audio_CadenceNative_pushRaw(
        JNIEnv*, jclass, jfloat x, jfloat y, jfloat z, jlong tsNanos) {
    return gDetector.Push(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z),
                          static_cast<std::int64_t>(tsNanos))
                   ? JNI_TRUE
                   : JNI_FALSE;
}

JNIEXPORT jdoubleArray JNICALL Java_com_runbeat_audio_CadenceNative_snapshotRaw(JNIEnv* env, jclass) {
    const auto snapshot = gDetector.GetSnapshot();
    const jdouble values[kSnapshotFields] = {
            snapshot.cadenceSpm,
            snapshot.avgSpm,
            snapshot.maxSpm,
            snapshot.accuracy,
            snapshot.activeSec,
            static_cast<jdouble>(snapshot.steps),
            snapshot.targetSpm,
            snapshot.tracking ? 1.0 : 0.0,
            snapshot.envelope,
            snapshot.accuracyValid ? 1.0 : 0.0,
            static_cast<jdouble>(snapshot.trackedSteps),
    };
    jdoubleArray out = env->NewDoubleArray(kSnapshotFields);
    if (out != nullptr) {
        env->SetDoubleArrayRegion(out, 0, kSnapshotFields, values);
    }
    return out;
}

// 返回写入 out 的有效点数（前部不足补 0）；out.length > 60 时尾部清零。
JNIEXPORT jint JNICALL Java_com_runbeat_audio_CadenceNative_historyRaw(
        JNIEnv* env, jclass, jfloatArray out) {
    if (out == nullptr) return 0;
    const jsize length = env->GetArrayLength(out);
    if (length <= 0) return 0;
    const int capacity = std::min<int>(length, cadence::CadenceDetector::kHistorySize);
    jfloat buf[cadence::CadenceDetector::kHistorySize] = {};
    const int valid = gDetector.CopyHistory(buf, capacity);
    env->SetFloatArrayRegion(out, 0, capacity, buf);
    if (length > capacity) {
        std::fill_n(buf, cadence::CadenceDetector::kHistorySize, 0.0f);
        for (jsize offset = capacity; offset < length;
             offset += cadence::CadenceDetector::kHistorySize) {
            const jsize chunk = std::min<jsize>(
                    cadence::CadenceDetector::kHistorySize, length - offset);
            env->SetFloatArrayRegion(out, offset, chunk, buf);
        }
    }
    return valid;
}

}
