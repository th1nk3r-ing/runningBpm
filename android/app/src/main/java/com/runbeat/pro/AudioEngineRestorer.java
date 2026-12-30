package com.runbeat.pro;

import android.content.Context;
import android.media.AudioManager;

import com.runbeat.audio.AudioEngine;

/** Activity 与 Service 共用的引擎恢复与音色配置。 */
final class AudioEngineRestorer {

    static final String[][] SOUND_PACKS = {
        {"sounds/default/tick_hi.wav", "sounds/default/tick_lo.wav"},
        {"sounds/audios/BassDrum1.wav", "sounds/audios/BassDrum2.wav"},
        {"sounds/audios/Clap1.wav", "sounds/audios/Clap2.wav"},
        {"sounds/audios/Claves1.wav", "sounds/audios/Claves2.wav"},
        {"sounds/audios/Rimshot1.wav", "sounds/audios/Rimshot2.wav"},
        {"sounds/audios/downbeat.wav", "sounds/audios/upbeat.wav"},
    };

    private static boolean defaultSamplesLoaded;
    private static int loadedTimbreIndex = -1;

    private AudioEngineRestorer() {}

    static boolean isDefaultSamplesLoaded() {
        return defaultSamplesLoaded;
    }

    static int getLoadedTimbreIndex() {
        return loadedTimbreIndex;
    }

    static void resetSampleCache() {
        defaultSamplesLoaded = false;
        loadedTimbreIndex = -1;
    }

    /**
     * 查询系统是否正有其它音频在播放，并告知 native 开流策略：
     * 有 → SHARED（稳定混音）；无 → 维持 EXCLUSIVE 优先。
     */
    static void applyAudioSharingPreference(Context context) {
        AudioManager am = (AudioManager) context.getApplicationContext()
                .getSystemService(Context.AUDIO_SERVICE);
        AudioEngine.nativeSetMixWithOthers(am != null && am.isMusicActive());
    }

    static boolean loadDefaultSamples(Context context) {
        boolean loaded = AudioEngine.nativeLoadWavAssets(
                context.getAssets(),
                SOUND_PACKS[0][0],
                SOUND_PACKS[0][1],
                null);
        defaultSamplesLoaded = loaded;
        loadedTimbreIndex = loaded ? 0 : -1;
        return loaded;
    }

    static boolean loadSoundPack(Context context, int timbreIndex) {
        if (timbreIndex < 0 || timbreIndex >= SOUND_PACKS.length) return false;
        boolean loaded = AudioEngine.nativeLoadSoundPack(
                context.getAssets(),
                SOUND_PACKS[timbreIndex][0],
                SOUND_PACKS[timbreIndex][1]);
        if (loaded) loadedTimbreIndex = timbreIndex;
        return loaded;
    }

    static boolean restorePlaybackState(double bpm, boolean paused) {
        int state = AudioEngine.nativeGetState();
        if (state == AudioEngine.STATE_IDLE) {
            if (!AudioEngine.nativeStart(bpm)) return false;
            if (paused) AudioEngine.nativePause();
        } else if (paused && state == AudioEngine.STATE_RUNNING) {
            AudioEngine.nativePause();
        } else if (!paused && state == AudioEngine.STATE_PAUSED) {
            return AudioEngine.nativeResume();
        }
        return true;
    }
}
