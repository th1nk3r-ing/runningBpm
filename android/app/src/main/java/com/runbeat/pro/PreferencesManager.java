package com.runbeat.pro;

import android.content.Context;
import android.content.SharedPreferences;

public class PreferencesManager {

    private static final String PREF_NAME = "runbeat_prefs";

    // KEY_BPM_LEGACY: 旧版以 float 存储的键（只读，用于迁移）
    static final String KEY_BPM_LEGACY  = "bpm";
    // KEY_BPM_BITS: 新版以 long 存储 double 位模式，零精度损失
    static final String KEY_BPM_BITS    = "bpm_bits";
    private static final String KEY_TICK_VOLUME = "tick_volume";
    private static final String KEY_ACCENT      = "accent";
    private static final String KEY_ACCENT_MODE = "accent_mode";
    private static final String KEY_TIMBRE      = "timbre";
    private static final String KEY_GAIN_LEVEL  = "gain_level";
    private static final String KEY_ACCENT_INDEX = "accent_index";
    private static final String KEY_LANGUAGE     = "language";
    private static final String KEY_LOG_TO_FILE  = "log_to_file";

    static final double  DEFAULT_BPM         = 180.0;
    private static final int     DEFAULT_TICK_VOLUME  = 80;
    private static final boolean DEFAULT_ACCENT       = true;
    private static final int     DEFAULT_ACCENT_MODE  = 0;
    private static final int     DEFAULT_TIMBRE       = 0;
    private static final int     DEFAULT_GAIN_LEVEL   = 1;
    private static final int     DEFAULT_ACCENT_INDEX = 0;

    private final SharedPreferences prefs;

    public PreferencesManager(Context context) {
        prefs = context.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE);
    }

    /** 读取 BPM 并校验；migrateWriteBack 时把旧 float 键写回新格式（不删除旧键）。 */
    static double readBpm(SharedPreferences prefs, boolean migrateWriteBack) {
        final boolean legacy = !prefs.contains(KEY_BPM_BITS);
        double bpm;
        if (legacy) {
            bpm = prefs.getFloat(KEY_BPM_LEGACY, (float) DEFAULT_BPM);
        } else {
            bpm = Double.longBitsToDouble(
                    prefs.getLong(KEY_BPM_BITS, Double.doubleToRawLongBits(DEFAULT_BPM)));
        }
        // 损坏/旧格式可能带来 NaN/Inf：通知与引擎都不该看到这种值。
        if (Double.isNaN(bpm) || Double.isInfinite(bpm) || bpm <= 0.0) bpm = DEFAULT_BPM;
        if (legacy && migrateWriteBack) writeBpm(prefs, bpm);
        return bpm;
    }

    private static void writeBpm(SharedPreferences prefs, double bpm) {
        prefs.edit()
                .putLong(KEY_BPM_BITS, Double.doubleToRawLongBits(bpm))
                .apply();
    }

    public double getBpm() {
        return readBpm(prefs, true);
    }

    public void setBpm(double bpm) {
        writeBpm(prefs, bpm);
    }

    public int getTickVolume() {
        return prefs.getInt(KEY_TICK_VOLUME, DEFAULT_TICK_VOLUME);
    }

    public void setTickVolume(int volume) {
        prefs.edit().putInt(KEY_TICK_VOLUME, volume).apply();
    }

    /**
     * 重音模式：0=全部重音 1=全部轻音 2=每 2 拍重音 3=每 2 拍轻音
     * 4=每 4 拍重音 5=每 4 拍轻音。
     * 旧版布尔键只读迁移：开启 → 全部重音，关闭 → 全部轻音。
     */
    public int getAccentMode() {
        if (!prefs.contains(KEY_ACCENT_MODE)) {
            return prefs.getBoolean(KEY_ACCENT, DEFAULT_ACCENT) ? 0 : 1;
        }
        int v = prefs.getInt(KEY_ACCENT_MODE, DEFAULT_ACCENT_MODE);
        return (v >= 0 && v <= 5) ? v : DEFAULT_ACCENT_MODE;
    }

    public void setAccentMode(int mode) {
        prefs.edit().putInt(KEY_ACCENT_MODE, mode).apply();
    }

    public int getTimbre() {
        return prefs.getInt(KEY_TIMBRE, DEFAULT_TIMBRE);
    }

    public void setTimbre(int index) {
        prefs.edit().putInt(KEY_TIMBRE, index).apply();
    }

    public int getGainLevel() {
        int v = prefs.getInt(KEY_GAIN_LEVEL, DEFAULT_GAIN_LEVEL);
        if (v < 1) return 1;
        if (v > 3) return 3;
        return v;
    }

    public void setGainLevel(int level) {
        prefs.edit().putInt(KEY_GAIN_LEVEL, level).apply();
    }

    public int getAccentIndex() {
        int v = prefs.getInt(KEY_ACCENT_INDEX, DEFAULT_ACCENT_INDEX);
        return (v >= 0 && v < 5) ? v : DEFAULT_ACCENT_INDEX;
    }

    public void setAccentIndex(int index) {
        prefs.edit().putInt(KEY_ACCENT_INDEX, index).apply();
    }

    public String getLanguage() {
        return prefs.getString(KEY_LANGUAGE, "zh");
    }

    public void setLanguage(String lang) {
        prefs.edit().putString(KEY_LANGUAGE, lang).commit();
    }

    public boolean getLogToFile() {
        return prefs.getBoolean(KEY_LOG_TO_FILE, true);
    }

    public void setLogToFile(boolean enabled) {
        prefs.edit().putBoolean(KEY_LOG_TO_FILE, enabled).apply();
    }
}
