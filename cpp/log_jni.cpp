#include <jni.h>

#include <string>

#include "core/Log.hpp"

extern "C" JNIEXPORT jboolean JNICALL
Java_com_runbeat_audio_Logx_nativeInitLoggingRaw(
        JNIEnv* env, jclass /*clazz*/, jstring logDir, jboolean fileEnabled) {
    std::string dir;
    if (logDir != nullptr) {
        const char* chars = env->GetStringUTFChars(logDir, nullptr);
        if (chars != nullptr) {
            dir = chars;
            env->ReleaseStringUTFChars(logDir, chars);
        }
    }
    beat::log::Init({dir, spdlog::level::trace, std::size_t(4) << 20, 2,
                     fileEnabled == JNI_TRUE});
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_runbeat_audio_Logx_nativeLogRaw(
        JNIEnv* env, jclass /*clazz*/, jint level, jstring tag, jstring message) {
    if (tag == nullptr || message == nullptr) return;
    // Logx 的等级常量与 spdlog 枚举同序（trace=0 … critical=5）
    const int clamped = level < 0 ? 0 : (level > 5 ? 5 : level);
    const auto lvl = static_cast<spdlog::level::level_enum>(clamped);
    const char* tagChars = env->GetStringUTFChars(tag, nullptr);
    const char* msgChars = env->GetStringUTFChars(message, nullptr);
    if (tagChars != nullptr && msgChars != nullptr) {
        beat::log::Get(tagChars)->log(lvl, "{}", msgChars);
    }
    if (msgChars != nullptr) env->ReleaseStringUTFChars(message, msgChars);
    if (tagChars != nullptr) env->ReleaseStringUTFChars(tag, tagChars);
}

extern "C" JNIEXPORT void JNICALL
Java_com_runbeat_audio_Logx_nativeSetFileLoggingRaw(
        JNIEnv* /*env*/, jclass /*clazz*/, jboolean enabled) {
    beat::log::SetFileEnabled(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL JNI_OnUnload(JavaVM* /*vm*/, void* /*reserved*/) {
    beat::log::Shutdown();
}
