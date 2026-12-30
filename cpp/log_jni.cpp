#include <jni.h>

#include <string>

#include "core/Log.hpp"

extern "C" JNIEXPORT void JNICALL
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
    beat::log::Init({dir, spdlog::level::trace, std::size_t(50) << 20, 1,
                     fileEnabled == JNI_TRUE});
}

extern "C" JNIEXPORT void JNICALL
Java_com_runbeat_audio_Logx_nativeLogRaw(
        JNIEnv* env, jclass /*clazz*/, jint level, jstring tag, jstring message) {
    if (tag == nullptr || message == nullptr) return;
    // Logx 级别常量 0..5 显式映射到 spdlog 枚举，不依赖枚举顺序
    const int clamped = level < 0 ? 0 : (level > 5 ? 5 : level);
    spdlog::level::level_enum lvl;
    switch (clamped) {
        case 0: lvl = spdlog::level::trace; break;
        case 1: lvl = spdlog::level::debug; break;
        case 2: lvl = spdlog::level::info; break;
        case 3: lvl = spdlog::level::warn; break;
        case 4: lvl = spdlog::level::err; break;
        case 5: lvl = spdlog::level::critical; break;
        default: lvl = spdlog::level::trace; break;
    }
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
