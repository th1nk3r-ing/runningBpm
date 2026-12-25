package com.runbeat.audio;

import java.util.Arrays;

/**
 * 步频检测 JNI 桥接 — native 实现在 cpp/cadence_jni.cpp。
 * 与 {@link AudioEngine} 相同：库未加载时公开方法安全降级（snapshot 返回全 0，
 * history 清零输出并返回 0，push 返回 false）。
 */
public final class CadenceNative {

    private static final String TAG = "CadenceNative";
    public static final int SNAPSHOT_FIELDS = 10;

    public static final int CADENCE = 0;
    public static final int AVG = 1;
    public static final int MAX = 2;
    public static final int ACCURACY = 3;
    public static final int ACTIVE_SEC = 4;
    public static final int STEPS = 5;
    public static final int TARGET = 6;
    public static final int TRACKING = 7;
    public static final int ENVELOPE = 8;
    public static final int ACCURACY_VALID = 9;

    private static boolean libraryLoaded;

    static {
        try {
            System.loadLibrary("runbeat");
            libraryLoaded = true;
        } catch (Throwable t) {
            android.util.Log.e(TAG, "Failed to load librunbeat.so — cadence disabled", t);
        }
    }

    private CadenceNative() {}

    public static boolean isAvailable() {
        return libraryLoaded;
    }

    public static void reset() {
        if (libraryLoaded) resetRaw();
    }

    public static void setTarget(double spm) {
        if (libraryLoaded) setTargetRaw(spm);
    }

    /** 传入实测采样率（合法范围 50–2000 Hz），变更后下一有效样本重新同步滤波。 */
    public static void setSampleRate(double hz) {
        if (libraryLoaded) setSampleRateRaw(hz);
    }

    /** 返回本次 push 后的 tracking 状态；库未加载时为 false。 */
    public static boolean push(float x, float y, float z, long tsNanos) {
        return libraryLoaded && pushRaw(x, y, z, tsNanos);
    }

    /** 返回 10 个快照字段，索引 0..9；库未加载时返回全 0。 */
    public static double[] snapshot() {
        return libraryLoaded ? snapshotRaw() : new double[SNAPSHOT_FIELDS];
    }

    /** 返回写入 out 的有效点数，前部不足补 0；库未加载时清零 out 并返回 0。 */
    public static int history(float[] out) {
        if (libraryLoaded) return historyRaw(out);
        if (out != null) Arrays.fill(out, 0.0f);
        return 0;
    }

    private static native void resetRaw();

    private static native void setTargetRaw(double spm);

    private static native void setSampleRateRaw(double hz);

    private static native boolean pushRaw(float x, float y, float z, long tsNanos);

    private static native double[] snapshotRaw();

    private static native int historyRaw(float[] out);
}
