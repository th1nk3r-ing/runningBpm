package com.runbeat.pro;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.media.AudioManager;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.os.SystemClock;
import android.provider.Settings;

import androidx.annotation.Nullable;
import androidx.core.app.NotificationCompat;
import androidx.core.content.ContextCompat;

import com.runbeat.audio.AudioEngine;
import com.runbeat.audio.CadenceNative;
import com.runbeat.audio.Logx;

import java.io.BufferedReader;
import java.io.FileReader;
import java.io.IOException;
import java.util.Locale;
import java.util.concurrent.CopyOnWriteArrayList;

/** 前台服务（targetSdk 34）：常驻通知 + 播放期间 WakeLock。 */
public class MetronomeService extends Service {

    private static volatile MetronomeService instance;

    private static final String CHANNEL_ID = "metronome_channel";
    private static final int NOTIFICATION_ID = 1001;
    private static final String TAG = "RunBeat-Service";
    public static final String ACTION_STOP = "com.runbeat.pro.action.STOP";
    private static final String RUNTIME_PREFS = "metronome_runtime";
    private static final String KEY_RUNNING = "running";
    private static final String KEY_PAUSED = "paused";
    private static final String KEY_PAUSED_BY_CALL = "paused_by_call";
    private static final String KEY_EXPLICIT_STOP = "explicit_stop";
    private static final String KEY_ELAPSED_ACCUMULATED_MS = "elapsed_accumulated_ms";
    private static final String KEY_ELAPSED_SEGMENT_START = "elapsed_segment_start_realtime";
    private static final String KEY_BOOT_ID = "boot_id";
    private static final String LEGACY_KEY_BOOT_COUNT = "boot_count";

    /** 播放状态观察者：来电暂停/恢复由 Service 驱动，Activity 据此同步 UI（主线程）。 */
    public interface PlaybackStateListener {
        void onServicePlaybackStateChanged(boolean running, boolean paused);
    }

    private static final CopyOnWriteArrayList<PlaybackStateListener> stateListeners =
            new CopyOnWriteArrayList<>();

    public static void addPlaybackStateListener(PlaybackStateListener listener) {
        if (listener != null) stateListeners.addIfAbsent(listener);
    }

    public static void removePlaybackStateListener(PlaybackStateListener listener) {
        stateListeners.remove(listener);
    }

    /** 通话权限授予后补注册监听；Service 未运行时为空操作（onCreate 会再注册）。 */
    public static void onPhonePermissionGranted() {
        MetronomeService s = instance;
        if (s != null) s.startCallMonitoring();
    }

    private static String currentBootIdentity(Context context) {
        int bootCount = Settings.Global.getInt(
                context.getContentResolver(), Settings.Global.BOOT_COUNT, -1);
        if (bootCount >= 0) return String.valueOf(bootCount);
        try (BufferedReader reader = new BufferedReader(
                new FileReader("/proc/sys/kernel/random/boot_id"))) {
            String line = reader.readLine();
            if (line != null) {
                String bootId = line.trim();
                if (!bootId.isEmpty()) return bootId;
            }
        } catch (IOException | SecurityException ignored) {
        }
        return null;
    }

    private static SharedPreferences.Editor editRuntimePrefs(Context context, SharedPreferences prefs) {
        SharedPreferences.Editor editor = prefs.edit().remove(LEGACY_KEY_BOOT_COUNT);
        String bootId = currentBootIdentity(context);
        if (bootId != null) {
            editor.putString(KEY_BOOT_ID, bootId);
        }
        return editor;
    }

    /** 设备重启后（启动标识变化）清空旧运行态；标识不可得时保留现有状态。 */
    private static boolean validateBootIdentity(Context context, SharedPreferences prefs) {
        String bootId = currentBootIdentity(context);
        if (bootId == null) return true;
        String storedBootId = prefs.getString(KEY_BOOT_ID, null);
        if (storedBootId == null) {
            prefs.edit()
                    .putString(KEY_BOOT_ID, bootId)
                    .remove(LEGACY_KEY_BOOT_COUNT)
                    .apply();
            return true;
        }
        if (bootId.equals(storedBootId)) return true;
        prefs.edit()
                .putString(KEY_BOOT_ID, bootId)
                .remove(LEGACY_KEY_BOOT_COUNT)
                .putBoolean(KEY_RUNNING, false)
                .putBoolean(KEY_PAUSED, false)
                .putBoolean(KEY_PAUSED_BY_CALL, false)
                .putLong(KEY_ELAPSED_ACCUMULATED_MS, 0L)
                .putLong(KEY_ELAPSED_SEGMENT_START, -1L)
                .remove(KEY_EXPLICIT_STOP)
                .apply();
        return false;
    }

    public static boolean hasPersistedPlayback(Context context) {
        SharedPreferences prefs = context.getSharedPreferences(RUNTIME_PREFS, Context.MODE_PRIVATE);
        return validateBootIdentity(context, prefs)
                && prefs.getBoolean(KEY_RUNNING, false);
    }

    public static boolean wasPersistedPaused(Context context) {
        SharedPreferences prefs = context.getSharedPreferences(RUNTIME_PREFS, Context.MODE_PRIVATE);
        return validateBootIdentity(context, prefs)
                && prefs.getBoolean(KEY_PAUSED, false);
    }

    public static double getPersistedBpm(Context context) {
        SharedPreferences prefs = context.getSharedPreferences(RUNTIME_PREFS, Context.MODE_PRIVATE);
        return PreferencesManager.readBpm(prefs, false);
    }

    public static long getElapsedMs(Context context) {
        SharedPreferences prefs = context.getSharedPreferences(RUNTIME_PREFS, Context.MODE_PRIVATE);
        if (!validateBootIdentity(context, prefs)) return 0L;
        long accumulated = Math.max(0L, prefs.getLong(KEY_ELAPSED_ACCUMULATED_MS, 0L));
        long segmentStart = prefs.getLong(KEY_ELAPSED_SEGMENT_START, -1L);
        long now = SystemClock.elapsedRealtime();
        if (segmentStart >= 0 && now >= segmentStart) {
            accumulated += now - segmentStart;
        }
        return accumulated;
    }

    /** 按目标状态推进/冻结/清零持久化计时；elapsedRealtime 跨重启回退时丢弃失效段。 */
    public static void syncElapsedClock(Context context, boolean running, boolean paused) {
        SharedPreferences prefs = context.getSharedPreferences(RUNTIME_PREFS, Context.MODE_PRIVATE);
        long accumulated = Math.max(0L, prefs.getLong(KEY_ELAPSED_ACCUMULATED_MS, 0L));
        long segmentStart = prefs.getLong(KEY_ELAPSED_SEGMENT_START, -1L);
        long now = SystemClock.elapsedRealtime();
        if (!running) {
            accumulated = 0L;
            segmentStart = -1L;
        } else if (paused) {
            if (segmentStart >= 0) {
                if (now >= segmentStart) accumulated += now - segmentStart;
                segmentStart = -1L;
            }
        } else if (segmentStart < 0 || segmentStart > now) {
            segmentStart = now;
        }
        editRuntimePrefs(context, prefs)
                .putLong(KEY_ELAPSED_ACCUMULATED_MS, accumulated)
                .putLong(KEY_ELAPSED_SEGMENT_START, segmentStart)
                .apply();
    }

    /** 运行中周期落账，进程被杀时最多丢失一个周期时长。 */
    private static void checkpointElapsedClock(Context context) {
        SharedPreferences prefs = context.getSharedPreferences(RUNTIME_PREFS, Context.MODE_PRIVATE);
        long accumulated = Math.max(0L, prefs.getLong(KEY_ELAPSED_ACCUMULATED_MS, 0L));
        long segmentStart = prefs.getLong(KEY_ELAPSED_SEGMENT_START, -1L);
        if (segmentStart < 0) return;
        long now = SystemClock.elapsedRealtime();
        if (now >= segmentStart) {
            accumulated += now - segmentStart;
            segmentStart = now;
        } else {
            segmentStart = -1L;
        }
        editRuntimePrefs(context, prefs)
                .putLong(KEY_ELAPSED_ACCUMULATED_MS, accumulated)
                .putLong(KEY_ELAPSED_SEGMENT_START, segmentStart)
                .apply();
    }

    /** 新进程恢复播放时丢弃未落账的旧运行段，保留已 checkpoint 的累计时长。 */
    private static void resumeElapsedClockOnServiceCreate(Context context, boolean paused) {
        SharedPreferences prefs = context.getSharedPreferences(RUNTIME_PREFS, Context.MODE_PRIVATE);
        long accumulated = Math.max(0L, prefs.getLong(KEY_ELAPSED_ACCUMULATED_MS, 0L));
        long segmentStart = paused ? -1L : SystemClock.elapsedRealtime();
        editRuntimePrefs(context, prefs)
                .putLong(KEY_ELAPSED_ACCUMULATED_MS, accumulated)
                .putLong(KEY_ELAPSED_SEGMENT_START, segmentStart)
                .apply();
    }

    public static void stopExplicitly(Context context) {
        SharedPreferences prefs = context.getSharedPreferences(RUNTIME_PREFS, Context.MODE_PRIVATE);
        MetronomeService s = instance;
        boolean serviceActive = s != null;
        if (s != null) {
            s.currentRunning = false;
            s.currentPaused = false;
            s.pausedByCall = false;
        }
        SharedPreferences.Editor editor = editRuntimePrefs(context, prefs)
                .putBoolean(KEY_RUNNING, false)
                .putBoolean(KEY_PAUSED, false)
                .putBoolean(KEY_PAUSED_BY_CALL, false)
                .putLong(KEY_ELAPSED_ACCUMULATED_MS, 0L)
                .putLong(KEY_ELAPSED_SEGMENT_START, -1L);
        if (serviceActive) {
            editor.putBoolean(KEY_EXPLICIT_STOP, true);
        } else {
            editor.remove(KEY_EXPLICIT_STOP);
        }
        editor.apply();
        context.stopService(new Intent(context, MetronomeService.class));
    }

    /** 立即停止当前实例的传感器采样（主线程调用），不写小结也不 reset。 */
    public static void stopCadenceSamplingNow() {
        MetronomeService s = instance;
        if (s != null && s.cadenceSensor != null) s.cadenceSensor.stop();
    }

    /** 运行中切换原始加速度采集（主线程调用）。 */
    public static void setCadenceRawCaptureEnabled(boolean enabled) {
        MetronomeService s = instance;
        if (s != null && s.cadenceSensor != null) {
            s.cadenceSensor.setRawCaptureEnabled(enabled);
        }
    }

    /** 收尾步频会话：先停采样，再写小结并重置统计（主线程调用）。 */
    public static void finishCadenceSessionNow() {
        stopCadenceSamplingNow();
        CadenceSensor.finishSession();
    }

    private PowerManager.WakeLock wakeLock;

    private double currentBpm = PreferencesManager.DEFAULT_BPM;
    private boolean currentPaused = false;
    private boolean currentRunning;
    /** 本次暂停是否由来电触发；仅此标记为 true 时通话结束才自动恢复。 */
    private boolean pausedByCall;
    private SharedPreferences runtimePrefs;
    private PreferencesManager preferences;
    private CallStateMonitor callStateMonitor;
    private CadenceSensor cadenceSensor;

    // 不申请音频焦点：节拍器要与音乐/播客共存；中断由 BECOMING_NOISY + 通话监听覆盖
    private boolean noisyReceiverRegistered;

    /** 拔耳机/断蓝牙：必须立即停声，否则会从扬声器以当前倍率外放。 */
    private final BroadcastReceiver noisyReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (AudioManager.ACTION_AUDIO_BECOMING_NOISY.equals(intent.getAction())) {
                Logx.i(TAG, "audio becoming noisy — pausing");
                if (currentPaused && pausedByCall) {
                    // 通话中拔耳机：取消自动恢复，否则挂断后会从扬声器外放
                    pausedByCall = false;
                    persistPlaybackState();
                    syncPlaybackGuards();
                    return;
                }
                pauseForInterruption(false);
            }
        }
    };
    private final Handler streamHealthHandler = new Handler(Looper.getMainLooper());
    private boolean streamHealthScheduled;
    private final Runnable streamHealthRunnable = new Runnable() {
        @Override
        public void run() {
            streamHealthScheduled = false;
            if (!currentRunning || currentPaused) return;
            // 重建前刷新混音偏好，避免其它 App 已开始播放却仍重开 EXCLUSIVE
            AudioEngineRestorer.applyAudioSharingPreference(MetronomeService.this);
            Logx.i("RunBeat-XRun", buildXRunLog(AudioEngine.nativeGetXRunCount()));
            checkpointElapsedClock(MetronomeService.this);
            AudioEngine.nativeRebuildStreamIfNeeded();
            syncStreamHealth();
        }
    };

    private void syncStreamHealth() {
        if (currentRunning && !currentPaused) {
            if (!streamHealthScheduled) {
                streamHealthScheduled = true;
                streamHealthHandler.postDelayed(streamHealthRunnable, 1000);
            }
        } else {
            streamHealthHandler.removeCallbacks(streamHealthRunnable);
            streamHealthScheduled = false;
        }
    }

    private static String buildXRunLog(int xruns) {
        String line = "xruns=" + xruns;
        long[] stats = AudioEngine.nativeGetStreamStats();
        if (stats == null || stats.length <= AudioEngine.STREAM_STAT_ACTIVE_NS) return line;
        long callbacks = stats[AudioEngine.STREAM_STAT_CALLBACKS];
        long totalFrames = stats[AudioEngine.STREAM_STAT_TOTAL_FRAMES];
        long activeNs = stats[AudioEngine.STREAM_STAT_ACTIVE_NS];
        long sampleRate = stats[AudioEngine.STREAM_STAT_SAMPLE_RATE];
        double activeSec = activeNs / 1e9;
        double callbacksPerSec = activeSec > 0.0 ? callbacks / activeSec : 0.0;
        double framesPerSec = activeSec > 0.0 ? totalFrames / activeSec : 0.0;
        double expectedFrames = activeSec * sampleRate;
        double frameDelta = totalFrames - expectedFrames;
        return String.format(Locale.US,
                "%s callbacks=%d callbacksPerSec=%.1f framesPerSec=%.1f bufferFrames=%d "
                        + "callbackFrames=%d/%d/%d sr=%d totalFrames=%d expectedFrames=%.0f frameDelta=%.0f",
                line, callbacks, callbacksPerSec, framesPerSec,
                stats[AudioEngine.STREAM_STAT_BUFFER_FRAMES],
                stats[AudioEngine.STREAM_STAT_LAST_FRAMES],
                stats[AudioEngine.STREAM_STAT_MIN_FRAMES],
                stats[AudioEngine.STREAM_STAT_MAX_FRAMES],
                sampleRate, totalFrames, expectedFrames, frameDelta);
    }

    @Override
    public void onCreate() {
        super.onCreate();
        instance = this;
        runtimePrefs = getSharedPreferences(RUNTIME_PREFS, MODE_PRIVATE);
        validateBootIdentity(this, runtimePrefs);
        currentRunning = runtimePrefs.getBoolean(KEY_RUNNING, false);
        currentBpm = getPersistedBpm(this);
        currentPaused = currentRunning && runtimePrefs.getBoolean(KEY_PAUSED, false);
        pausedByCall = currentRunning && runtimePrefs.getBoolean(KEY_PAUSED_BY_CALL, false);
        if (currentRunning) resumeElapsedClockOnServiceCreate(this, currentPaused);
        preferences = new PreferencesManager(this);
        cadenceSensor = new CadenceSensor(this, preferences);
        Logx.init(this, preferences.getLogToFile());
        // 新 Service 实例对应新的 CadenceSensor 校准基准；pause/resume 不会重建 Service。
        CadenceNative.setSampleRate(CadenceSensor.REQUESTED_HZ);
        CadenceNative.setTarget(currentBpm);
        createNotificationChannel();
        startForeground(NOTIFICATION_ID, buildNotification());
        // Service 是通话监听唯一持有者：进程被杀 + START_STICKY 重启后仍能自动暂停
        startCallMonitoring();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && ACTION_STOP.equals(intent.getAction())) {
            handleStopRequest();
            return START_NOT_STICKY;
        }
        if (intent == null) {
            restorePersistedPlayback();
        } else {
            double bpm = intent.getDoubleExtra("bpm", currentBpm);
            boolean paused = intent.getBooleanExtra("paused", currentPaused);
            boolean running = intent.getBooleanExtra("running", true);
            // 仅状态实际变化才视为用户意图清除来电暂停标记；同状态重发（重建/权限回调）保留
            if (running != currentRunning || paused != currentPaused) {
                pausedByCall = false;
            }
            currentRunning = running;
            currentBpm = bpm;
            currentPaused = paused;
            persistPlaybackState();
        }
        syncStreamHealth();
        syncPlaybackGuards();
        if (!currentRunning) {
            stopSelf(startId);
            return START_NOT_STICKY;
        }
        updateNotification();
        return START_STICKY;
    }

    @Nullable
    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    public void onDestroy() {
        currentRunning = false;
        // System teardown preserves recovery; only a marked explicit stop clears it here.
        if (runtimePrefs.getBoolean(KEY_EXPLICIT_STOP, false)) {
            currentPaused = false;
            pausedByCall = false;
            persistPlaybackState();
            runtimePrefs.edit().remove(KEY_EXPLICIT_STOP).apply();
        }
        callStateMonitor.stop();
        callStateMonitor = null;
        cadenceSensor.stop();
        syncStreamHealth();
        unregisterNoisyReceiver();
        releaseWakeLock();
        AudioEngineRestorer.resetSampleCache();
        if (instance == this) instance = null;
        super.onDestroy();
    }

    /**
     * 从最近任务划掉 = 显式停止。否则 KEY_RUNNING 残留，下次冷启动会未按键就出声。
     */
    @Override
    public void onTaskRemoved(Intent rootIntent) {
        Logx.i(TAG, "task removed — stopping playback");
        handleStopRequest();
        super.onTaskRemoved(rootIntent);
    }

    /** 须在主线程调用；清除可恢复运行态（区别于系统回收）。 */
    private void handleStopRequest() {
        Logx.i(TAG, "stop requested");
        finishCadenceSessionNow();
        AudioEngine.nativeStop();
        AudioEngine.destroy();
        AudioEngineRestorer.resetSampleCache();
        currentRunning = false;
        currentPaused = false;
        pausedByCall = false;
        persistPlaybackState();
        runtimePrefs.edit().remove(KEY_EXPLICIT_STOP).apply();
        syncStreamHealth();
        unregisterNoisyReceiver();
        releaseWakeLock();
        notifyPlaybackStateChanged();
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
    }

    private void restorePersistedPlayback() {
        currentRunning = runtimePrefs.getBoolean(KEY_RUNNING, false);
        currentBpm = getPersistedBpm(this);
        currentPaused = runtimePrefs.getBoolean(KEY_PAUSED, false);
        pausedByCall = currentRunning && runtimePrefs.getBoolean(KEY_PAUSED_BY_CALL, false);
        if (!currentRunning) return;

        AudioEngineRestorer.applyAudioSharingPreference(this);
        if (!AudioEngine.initialize()) {
            AudioEngine.destroy();
            AudioEngineRestorer.resetSampleCache();
            currentRunning = false;
            currentPaused = false;
            pausedByCall = false;
            persistPlaybackState();
            return;
        }

        AudioEngineRestorer.loadDefaultSamples(this);
        AudioEngine.nativeSetBpm(currentBpm);
        AudioEngine.nativeSetTickVolume(preferences.getTickVolume() / 100.0);
        AudioEngine.nativeSetAccentMode(preferences.getAccentMode());
        AudioEngine.nativeSetOutputGain(preferences.getGainLevel());
        AudioEngineRestorer.loadSoundPack(this, preferences.getTimbre());

        boolean restored = AudioEngineRestorer.restorePlaybackState(currentBpm, currentPaused);

        if (!restored) {
            AudioEngine.destroy();
            AudioEngineRestorer.resetSampleCache();
            currentRunning = false;
            currentPaused = false;
            pausedByCall = false;
            persistPlaybackState();
        }
    }

    private void persistPlaybackState() {
        editRuntimePrefs(this, runtimePrefs)
                .putBoolean(KEY_RUNNING, currentRunning)
                .putLong(PreferencesManager.KEY_BPM_BITS, Double.doubleToRawLongBits(currentBpm))
                .remove(PreferencesManager.KEY_BPM_LEGACY)
                .putBoolean(KEY_PAUSED, currentPaused)
                .putBoolean(KEY_PAUSED_BY_CALL, pausedByCall)
                .apply();
        syncElapsedClock(this, currentRunning, currentPaused);
    }

    private void updateNotification() {
        createNotificationChannel();
        NotificationManager mgr = getSystemService(NotificationManager.class);
        if (mgr != null) mgr.notify(NOTIFICATION_ID, buildNotification());
    }

    private Context localizedContext() {
        Configuration config = new Configuration(getResources().getConfiguration());
        config.setLocale(new Locale(preferences.getLanguage()));
        return createConfigurationContext(config);
    }

    private void createNotificationChannel() {
        Context localized = localizedContext();
        NotificationChannel channel = new NotificationChannel(
                CHANNEL_ID,
                localized.getString(R.string.notif_channel_name),
                NotificationManager.IMPORTANCE_LOW);
        channel.setDescription(localized.getString(R.string.notif_channel_desc));
        NotificationManager mgr = getSystemService(NotificationManager.class);
        if (mgr != null) mgr.createNotificationChannel(channel);
    }

    private PendingIntent buildStopPendingIntent() {
        Intent stopIntent = new Intent(this, MetronomeService.class).setAction(ACTION_STOP);
        return PendingIntent.getService(
                this, 2, stopIntent,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    private Notification buildNotification() {
        Context localized = localizedContext();
        Intent tapIntent = new Intent(this, MainActivity.class);
        tapIntent.setFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP);
        PendingIntent pendingIntent = PendingIntent.getActivity(
                this, 0, tapIntent,
                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);

        String state = !currentRunning
                ? localized.getString(R.string.notif_state_stopped)
                : currentPaused ? localized.getString(R.string.notif_state_paused)
                                : localized.getString(R.string.notif_state_running);
        String text = String.format(Locale.US, "%.1f BPM · %s", currentBpm, state);

        NotificationCompat.Builder builder = new NotificationCompat.Builder(this, CHANNEL_ID)
                .setContentTitle(localized.getString(R.string.app_name))
                .setContentText(text)
                .setSmallIcon(android.R.drawable.ic_media_play)
                .setContentIntent(pendingIntent)
                .setOngoing(true);
        // 用户离开 App 后，通知栏是唯一的停止入口。
        builder.addAction(new NotificationCompat.Action(
                android.R.drawable.ic_menu_close_clear_cancel,
                localized.getString(R.string.notif_action_stop),
                buildStopPendingIntent()));
        return builder.build();
    }


    /** 权限未授予时由 CallStateMonitor 内部静默降级。 */
    private void startCallMonitoring() {
        if (callStateMonitor == null) {
            callStateMonitor = new CallStateMonitor(this, new CallStateMonitor.Callback() {
                @Override
                public void onCallStarted() {
                    pauseForInterruption(true);
                }

                @Override
                public void onCallEnded() {
                    handleCallEnded();
                }
            });
        }
        callStateMonitor.start();
    }

    /** 通话结束：仅当「因来电而暂停」时自动恢复；用户手动暂停/停止不恢复。 */
    private void handleCallEnded() {
        if (!pausedByCall) return;
        pausedByCall = false;
        if (currentRunning) {
            AudioEngineRestorer.applyAudioSharingPreference(this);
            boolean resumed = AudioEngineRestorer.restorePlaybackState(currentBpm, false);
            if (resumed) currentPaused = false;
        }
        persistPlaybackState();
        syncPlaybackGuards();
        syncStreamHealth();
        updateNotification();
        notifyPlaybackStateChanged();
    }

    /** 统一的中断暂停（来电 / 拔耳机）；@param byCall true 时通话结束自动恢复 */
    private void pauseForInterruption(boolean byCall) {
        if (!currentRunning || currentPaused) return;
        AudioEngine.nativePause();
        currentPaused = true;
        pausedByCall = byCall;
        persistPlaybackState();
        syncPlaybackGuards();
        syncStreamHealth();
        updateNotification();
        notifyPlaybackStateChanged();
    }

    private void notifyPlaybackStateChanged() {
        for (PlaybackStateListener listener : stateListeners) {
            listener.onServicePlaybackStateChanged(currentRunning, currentPaused);
        }
    }


    private void acquireWakeLock() {
        if (wakeLock != null && wakeLock.isHeld()) return;
        PowerManager pm = (PowerManager) getSystemService(POWER_SERVICE);
        if (pm != null) {
            wakeLock = pm.newWakeLock(
                    PowerManager.PARTIAL_WAKE_LOCK,
                    "RunBeat:MetronomeWakeLock");
            // 不设超时：4h+ 连续运行期间由 pause/stop/onDestroy 释放
            wakeLock.acquire();
        }
    }

    private void releaseWakeLock() {
        if (wakeLock != null && wakeLock.isHeld()) {
            wakeLock.release();
            wakeLock = null;
        }
    }

    private void syncWakeLock() {
        if (currentRunning && !currentPaused) {
            acquireWakeLock();
        } else {
            releaseWakeLock();
        }
    }


    private void syncPlaybackGuards() {
        syncWakeLock();
        if (currentRunning && (!currentPaused || pausedByCall)) {
            registerNoisyReceiver();
        } else {
            unregisterNoisyReceiver();
        }
        if (currentRunning && !currentPaused) {
            CadenceNative.setTarget(currentBpm);
            if (cadenceSensor != null) cadenceSensor.start();
        } else {
            if (cadenceSensor != null) cadenceSensor.stop();
        }
    }

    private void registerNoisyReceiver() {
        if (noisyReceiverRegistered) return;
        ContextCompat.registerReceiver(
                this, noisyReceiver,
                new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY),
                ContextCompat.RECEIVER_NOT_EXPORTED);
        noisyReceiverRegistered = true;
    }

    private void unregisterNoisyReceiver() {
        if (!noisyReceiverRegistered) return;
        unregisterReceiver(noisyReceiver);
        noisyReceiverRegistered = false;
    }
}
