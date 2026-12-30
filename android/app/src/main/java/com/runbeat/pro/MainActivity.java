package com.runbeat.pro;

import android.Manifest;
import android.animation.Animator;
import android.animation.AnimatorListenerAdapter;
import android.animation.ObjectAnimator;
import android.animation.ValueAnimator;
import android.app.Dialog;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.os.SystemClock;
import android.util.TypedValue;
import android.provider.Settings;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;
import android.view.animation.LinearInterpolator;
import android.widget.Button;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatActivity;
import androidx.core.content.ContextCompat;
import androidx.core.view.GravityCompat;
import androidx.drawerlayout.widget.DrawerLayout;

import com.runbeat.audio.AudioEngine;
import com.runbeat.audio.CadenceNative;
import com.runbeat.audio.Logx;

import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import java.util.Locale;
import android.content.res.Configuration;
import android.content.res.Resources;

public class MainActivity extends AppCompatActivity {

    private DrawerLayout drawerLayout;
    private ImageButton btnSettings;
    private TextView btnCloseSettings;
    private View drawerLang;
    private TextView tvLangValue;
    private View drawerTheme;
    private View btnThemeColor;
    private TextView tvThemeName;
    private TextView tvThemeArrow;
    private View viewStatusDot;
    private TextView tvStatus;
    private TextView btnRestart;
    private Button btnLock;
    private View lockRing;
    private ProgressBar unlockProgress;
    private TextView tvTimer;
    private TextView tvPrimaryValue;
    private TextView tvLabelPrimary;
    private View layoutTargetRow;
    private TextView tvTargetValue;
    private TextView tvCadenceStatus;
    private View layoutCadenceTap;
    private Button btnBpmMinus5, btnBpmMinus1, btnBpmPlus1, btnBpmPlus5;
    private Button btnStartPause;
    private SeekBar seekTickVolume;
    private TextView btnGain;
    private View drawerAccent;
    private TextView tvAccentName;
    private TextView tvAccentArrow;
    private int accentMode = 0;
    private View drawerTimbre;
    private View drawerLogToFile;
    private Switch switchLogToFile;
    private TextView tvLogState;
    private TextView tvTimbreName;
    private TextView tvTimbreArrow;
    private View layoutBpmControls;
    private TextView tvBuildInfo;
    private CadenceRingView cadenceRing;
    private TextView tvSteps;
    private TextView btnStats;
    private Dialog statsDialog;

    private static final String TAG_UI = "RunBeat-UI";
    private static final double MIN_BPM = 120.0;
    private static final double MAX_BPM = 220.0;
    private static final long AUTO_LOCK_DELAY_MS = 60_000L;
    private static final int BPM_STEPS_PER_UNIT = 10;
    private static final float VALUE_TEXT_SIZE_LARGE_SP = 62f;
    private static final float VALUE_TEXT_SIZE_SMALL_SP = 40f;

    private double bpm = 180.0;
    private boolean isRunning = false;
    private boolean isPaused = false;
    private int elapsedSeconds = 0;
    private boolean isLocked = false;
    private int timbreIndex = 0;
    private int gainLevel = 1;
    private int tickVolumePercent = 80;
    private int accentColorIndex = 0;
    /** onCreate 恢复持久化状态期间抑制「用户操作」日志。 */
    private boolean restoringUi = true;
    /** 长按起点 BPM，仅用于变化时补记一条日志。 */
    private double bpmHoldStart;
    /** 拖动起点音量，仅用于变化时补记一条日志。 */
    private int volumeAtTouchStart;
    private boolean cadenceSupported;
    private double lastCadenceSpm;
    private long lastBpmAnimMs;
    private int targetValueColor = 0xFF8E8E93;

    private static final int[] ACCENT_COLORS = {
        0xFFFF6B35,
        0xFF00BCD4,
        0xFF9C27B0,
        0xFF4CAF50,
        0xFFE0E0E0,
    };
    private final Handler timerHandler = new Handler(Looper.getMainLooper());
    private final Runnable timerRunnable = new Runnable() {
        @Override
        public void run() {
            refreshElapsedSeconds();
            updateTimerDisplay();
            updateCadenceUi();
            Logx.i("RunBeat-Stats", "elapsed=" + elapsedSeconds
                    + " beats=" + AudioEngine.nativeGetBeatSeq()
                    + " wallMs=" + SystemClock.elapsedRealtime());
            if (isRunning && !isPaused) {
                timerHandler.postDelayed(this, 1000);
            }
        }
    };

    private long currentElapsedMs() {
        return MetronomeService.getElapsedMs(this);
    }

    private void refreshElapsedSeconds() {
        elapsedSeconds = (int) (currentElapsedMs() / 1000L);
    }

    private void resetElapsedClock() {
        elapsedSeconds = 0;
        MetronomeService.syncElapsedClock(this, false, false);
    }

    private void syncElapsedClock() {
        MetronomeService.syncElapsedClock(this, isRunning, isPaused);
        refreshElapsedSeconds();
    }

    private final Handler bpmHoldHandler = new Handler(Looper.getMainLooper());
    private Runnable bpmHoldRunnable = null;

    private PreferencesManager prefsManager;

    private final Handler prefsSaveHandler = new Handler(Looper.getMainLooper());
    private Runnable pendingBpmSave = null;

    private ObjectAnimator unlockAnimator = null;

    private final Handler autoLockHandler = new Handler(Looper.getMainLooper());
    private Runnable autoLockRunnable = null;
    private long autoLockDeadlineElapsed = 0L;

    // 通话监听归 MetronomeService；Activity 只申请权限并同步状态
    private ActivityResultLauncher<String> phonePermissionLauncher;
    private boolean phonePermissionRequested = false;

    private ActivityResultLauncher<String> notificationPermissionLauncher;
    private boolean notificationPermissionRequested = false;

    private final MetronomeService.PlaybackStateListener serviceStateListener =
            this::syncUiWithServiceState;


    @Override
    protected void onCreate(Bundle savedInstanceState) {
        // 语言需在 super.onCreate 前设置
        prefsManager = new PreferencesManager(this);
        applyLanguage(prefsManager.getLanguage());

        super.onCreate(savedInstanceState);
        Logx.init(this, prefsManager.getLogToFile());
        setContentView(R.layout.activity_main);

        bindViews();
        updateLanguageRow();
        switchLogToFile.setChecked(prefsManager.getLogToFile());
        updateLogStateText(switchLogToFile.isChecked());
        setupListeners();
        cadenceSupported = new CadenceSensor(this, prefsManager).isSupported();

        // 权限拒绝只影响来电自动暂停，不影响节拍器
        phonePermissionLauncher = registerForActivityResult(
                new ActivityResultContracts.RequestPermission(),
                granted -> {
                    Logx.i(TAG_UI, "permission phone=" + granted);
                    phonePermissionRequested = false;
                    if (granted) MetronomeService.onPhonePermissionGranted();
                });

        notificationPermissionLauncher = registerForActivityResult(
                new ActivityResultContracts.RequestPermission(),
                granted -> {
                    Logx.i(TAG_UI, "permission notification=" + granted);
                    notificationPermissionRequested = false;
                    // 授权前已发出的通知会被系统丢弃且不补发，授权后必须重新 notify
                    if (granted && isRunning) updateServiceNotification();
                    maybeRequestPhonePermission();
                });

        AudioEngineRestorer.applyAudioSharingPreference(this);
        boolean engineReady = AudioEngine.initialize();
        if (engineReady && !AudioEngineRestorer.isDefaultSamplesLoaded()) {
            AudioEngineRestorer.loadDefaultSamples(this);
        }

        // 优先级：SharedPreferences < savedInstanceState（仅非权威 UI 状态）
        bpm = prefsManager.getBpm();
        int savedVolume = prefsManager.getTickVolume();
        accentMode = prefsManager.getAccentMode();

        if (savedInstanceState != null) {
            bpm = savedInstanceState.getDouble("bpm", bpm);
            isLocked = savedInstanceState.getBoolean("locked", false);
        }
        // 播放态以 Service 持久化状态为准，避免过期 Bundle 触发重新起播
        if (MetronomeService.hasPersistedPlayback(this)) {
            bpm = MetronomeService.getPersistedBpm(this);
            isRunning = true;
            isPaused = MetronomeService.wasPersistedPaused(this);
        }
        refreshElapsedSeconds();

        tickVolumePercent = savedVolume;
        bpm = clampBpm(bpm);
        updateUI();

        seekTickVolume.setProgress(tickVolumePercent);
        applyAccentMode(accentMode);

        AudioEngine.nativeSetBpm(bpm);
        AudioEngine.nativeSetTickVolume(tickVolumePercent / 100.0f);
        CadenceNative.setTarget(bpm);

        timbreIndex = prefsManager.getTimbre();
        if (timbreIndex >= 0 && timbreIndex < AudioEngineRestorer.SOUND_PACKS.length) {
            if (engineReady
                    && AudioEngineRestorer.isDefaultSamplesLoaded()
                    && AudioEngineRestorer.getLoadedTimbreIndex() == timbreIndex) {
                String[] timbreNames = getResources().getStringArray(R.array.timbre_names);
                tvTimbreName.setText(timbreNames[timbreIndex]);
            } else {
                loadTimbre(timbreIndex);
            }
        }

        gainLevel = prefsManager.getGainLevel();
        applyGainLevel();

        accentColorIndex = prefsManager.getAccentIndex();
        applyAccentColor(ACCENT_COLORS[accentColorIndex]);

        tvBuildInfo.setText(BuildConfig.GIT_COMMIT + " @ " + BuildConfig.BUILD_TIME);

        // 杀进程重建时引擎是新实例；配置变更则沿用原流与相位
        if (isRunning) {
            boolean restored = restoreAudioEngine(bpm, isPaused);
            if (!restored) {
                isRunning = false;
                isPaused = false;
                resetElapsedClock();
                timerHandler.removeCallbacks(timerRunnable);
                cancelAutoLock();
                MetronomeService.finishCadenceSessionNow();
                lastCadenceSpm = 0.0;
                MetronomeService.stopExplicitly(this);
                updateUI();
                Logx.w(TAG_UI, "restore failed: audio unavailable");
                Toast.makeText(this, R.string.msg_audio_unavailable, Toast.LENGTH_LONG).show();
            }
        }
        if (isRunning) {
            if (!isPaused) {
                timerHandler.removeCallbacks(timerRunnable);
                timerHandler.postDelayed(timerRunnable, 1000);
            }
            updateUI();
            updateServiceNotification();
            if (isRunning && !isPaused && !isLocked) {
                long savedDeadline = savedInstanceState != null
                        ? savedInstanceState.getLong("auto_lock_deadline_elapsed", 0L)
                        : 0L;
                if (savedDeadline > 0L) {
                    long remainingMs = savedDeadline - SystemClock.elapsedRealtime();
                    if (remainingMs <= 0L) {
                        autoLockNow();
                    } else {
                        scheduleAutoLock(Math.min(remainingMs, AUTO_LOCK_DELAY_MS));
                    }
                } else {
                    scheduleAutoLock();
                }
            }
        }

        if (savedInstanceState == null) checkBatteryOptimization();
        restoringUi = false;
    }

    @Override
    protected void onSaveInstanceState(Bundle outState) {
        super.onSaveInstanceState(outState);
        outState.putDouble("bpm", bpm);
        outState.putBoolean("locked", isLocked);
        outState.putLong("auto_lock_deadline_elapsed", autoLockDeadlineElapsed);
    }

    @Override
    protected void onResume() {
        super.onResume();
        // 后台期间可能被来电暂停/恢复，回前台先对齐状态
        MetronomeService.addPlaybackStateListener(serviceStateListener);
        syncFromPersistedState();
        if (ContextCompat.checkSelfPermission(this, Manifest.permission.READ_PHONE_STATE)
                == PackageManager.PERMISSION_GRANTED) {
            MetronomeService.onPhonePermissionGranted();
        }
        if (isRunning) updateServiceNotification();
    }

    @Override
    protected void onPause() {
        flushPendingBpmSave();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (statsDialog != null) {
            statsDialog.dismiss();
            statsDialog = null;
        }
        MetronomeService.removePlaybackStateListener(serviceStateListener);
        timerHandler.removeCallbacks(timerRunnable);
        flushPendingBpmSave();
        prefsSaveHandler.removeCallbacksAndMessages(null);
        bpmHoldHandler.removeCallbacksAndMessages(null);
        autoLockHandler.removeCallbacksAndMessages(null);
        cancelUnlockProgress();
        // 播放中由前台服务托管：销毁时不能停服务或销毁共享引擎，否则节拍被静默掐断
        if (!isChangingConfigurations() && !isRunning) {
            MetronomeService.stopExplicitly(this);
            AudioEngine.destroy();
            AudioEngineRestorer.resetSampleCache();
        }
        super.onDestroy();
    }


    private void bindViews() {
        drawerLayout = findViewById(R.id.drawerLayout);
        btnSettings = findViewById(R.id.btnSettings);
        btnCloseSettings = findViewById(R.id.btnCloseSettings);
        drawerLang = findViewById(R.id.drawerLang);
        tvLangValue = findViewById(R.id.tvLangValue);
        drawerTheme = findViewById(R.id.drawerTheme);
        btnThemeColor = findViewById(R.id.btnThemeColor);
        tvThemeName = findViewById(R.id.tvThemeName);
        tvThemeArrow = findViewById(R.id.tvThemeArrow);
        viewStatusDot = findViewById(R.id.viewStatusDot);
        tvStatus = findViewById(R.id.tvStatus);
        btnRestart = findViewById(R.id.btnRestart);
        btnLock = findViewById(R.id.btnLock);
        lockRing = findViewById(R.id.lockRing);
        unlockProgress = findViewById(R.id.unlockProgress);
        tvTimer = findViewById(R.id.tvTimer);
        tvPrimaryValue = findViewById(R.id.tvPrimaryValue);
        tvLabelPrimary = findViewById(R.id.tvLabelPrimary);
        layoutTargetRow = findViewById(R.id.layoutTargetRow);
        tvTargetValue = findViewById(R.id.tvTargetValue);
        tvCadenceStatus = findViewById(R.id.tvCadenceStatus);
        layoutCadenceTap = findViewById(R.id.layoutCadenceTap);
        btnBpmMinus5 = findViewById(R.id.btnBpmMinus5);
        btnBpmMinus1 = findViewById(R.id.btnBpmMinus1);
        btnBpmPlus1 = findViewById(R.id.btnBpmPlus1);
        btnBpmPlus5 = findViewById(R.id.btnBpmPlus5);
        btnStartPause = findViewById(R.id.btnStartPause);
        seekTickVolume = findViewById(R.id.seekTickVolume);
        btnGain = findViewById(R.id.btnGain);
        drawerAccent = findViewById(R.id.drawerAccent);
        tvAccentName = findViewById(R.id.tvAccentName);
        tvAccentArrow = findViewById(R.id.tvAccentArrow);
        drawerTimbre = findViewById(R.id.drawerTimbre);
        drawerLogToFile = findViewById(R.id.drawerLogToFile);
        switchLogToFile = findViewById(R.id.switchLogToFile);
        tvLogState = findViewById(R.id.tvLogState);
        tvTimbreName = findViewById(R.id.tvTimbreName);
        tvTimbreArrow = findViewById(R.id.tvTimbreArrow);
        layoutBpmControls = findViewById(R.id.layoutBpmControls);
        tvBuildInfo = findViewById(R.id.tvBuildInfo);
        cadenceRing = findViewById(R.id.cadenceRing);
        tvSteps = findViewById(R.id.tvSteps);
        btnStats = findViewById(R.id.btnStats);
    }


    private void setupListeners() {
        btnBpmMinus5.setOnClickListener(v -> adjustBpm(v, -5.0));
        btnBpmMinus1.setOnClickListener(v -> adjustBpm(v, -1.0));
        btnBpmPlus1.setOnClickListener(v -> adjustBpm(v, +1.0));
        btnBpmPlus5.setOnClickListener(v -> adjustBpm(v, +5.0));

        setupBpmHold(btnBpmMinus5, -5.0);
        setupBpmHold(btnBpmPlus5, +5.0);

        btnStartPause.setOnClickListener(v -> toggleStartPause());
        btnStartPause.setOnLongClickListener(v -> {
            if (isLocked) return false;
            stopPlayback();
            return true;
        });

        layoutCadenceTap.setOnClickListener(v -> {
            if (!isLocked) showBpmDialog();
        });

        seekTickVolume.setProgress(tickVolumePercent);
        seekTickVolume.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar sb, int progress, boolean fromUser) {
                if (fromUser) {
                    tickVolumePercent = progress;
                    AudioEngine.nativeSetTickVolume(tickVolumePercent / 100.0);
                    prefsManager.setTickVolume(tickVolumePercent);
                }
            }
            @Override public void onStartTrackingTouch(SeekBar sb) {
                sb.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
                volumeAtTouchStart = tickVolumePercent;
            }
            @Override public void onStopTrackingTouch(SeekBar sb) {
                if (tickVolumePercent != volumeAtTouchStart) {
                    Logx.i(TAG_UI, "volume=" + tickVolumePercent);
                }
            }
        });

        btnSettings.setOnClickListener(v -> drawerLayout.openDrawer(GravityCompat.START));
        btnCloseSettings.setOnClickListener(v -> drawerLayout.closeDrawer(GravityCompat.START));
        drawerLang.setOnClickListener(v -> toggleLanguage());
        drawerTheme.setOnClickListener(v -> showThemeDialog());
        drawerAccent.setOnClickListener(v -> showAccentDialog());

        btnGain.setOnClickListener(v -> {
            gainLevel = gainLevel % 3 + 1;
            applyGainLevel();
            prefsManager.setGainLevel(gainLevel);
        });

        drawerTimbre.setOnClickListener(v -> showTimbreDialog());

        switchLogToFile.setOnCheckedChangeListener((buttonView, isChecked) -> {
            // 先落这条再切 sink：关闭时该行必须在摘挂前写出去
            Logx.i(TAG_UI, "file log " + (isChecked ? "on" : "off"));
            prefsManager.setLogToFile(isChecked);
            if (isChecked) {
                Logx.setFileEnabled(true);
                MetronomeService.setCadenceRawCaptureEnabled(true);
            } else {
                MetronomeService.setCadenceRawCaptureEnabled(false);
                Logx.setFileEnabled(false);
            }
            updateLogStateText(isChecked);
        });
        drawerLogToFile.setOnClickListener(v -> switchLogToFile.toggle());

        btnLock.setOnClickListener(v -> {
            if (!isLocked) {
                isLocked = true;
                updateLockState();
                Logx.i(TAG_UI, "lock");
                Toast.makeText(this, getString(R.string.msg_locked), Toast.LENGTH_SHORT).show();
            }
        });

        btnLock.setOnTouchListener((v, event) -> {
            if (!isLocked) return false;
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    startUnlockProgress();
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    cancelUnlockProgress();
                    v.setPressed(false);
                    return true;
            }
            return false;
        });

        btnLock.setOnLongClickListener(v -> {
            if (!isLocked) return false;
            startUnlockProgress();
            return true;
        });

        btnStats.setOnClickListener(v -> {
            Logx.i(TAG_UI, "stats");
            if (statsDialog != null) statsDialog.dismiss();
            statsDialog = CadenceStatsDialog.show(this, ACCENT_COLORS[accentColorIndex], bpm, isPaused);
        });

        btnRestart.setOnClickListener(v -> restartMetronome());
    }


    private void updateLanguageRow() {
        boolean isZh = prefsManager.getLanguage().equals("zh");
        tvLangValue.setText(isZh ? "中文" : "English");
    }

    private void updateLogStateText(boolean enabled) {
        tvLogState.setText(enabled ? R.string.log_on : R.string.log_off);
        tvLogState.setTextColor(enabled
                ? ACCENT_COLORS[accentColorIndex]
                : ContextCompat.getColor(this, R.color.textSecondary));
    }


    private void applyGainLevel() {
        AudioEngine.nativeSetOutputGain((double) gainLevel);
        btnGain.setText("x" + gainLevel);
        if (!restoringUi) Logx.i(TAG_UI, "gain=x" + gainLevel);
    }


    private void showAccentDialog() {
        String[] names = getResources().getStringArray(R.array.accent_mode_names);
        new AlertDialog.Builder(this)
                .setTitle(R.string.dialog_accent_title)
                .setSingleChoiceItems(names, accentMode, (dialog, which) -> {
                    applyAccentMode(which);
                    dialog.dismiss();
                })
                .setNegativeButton(R.string.btn_cancel, null)
                .show();
    }

    private void applyAccentMode(int mode) {
        accentMode = mode;
        AudioEngine.nativeSetAccentMode(mode);
        String[] names = getResources().getStringArray(R.array.accent_mode_names);
        tvAccentName.setText(names[mode]);
        prefsManager.setAccentMode(mode);
        if (!restoringUi) Logx.i(TAG_UI, "accent=" + mode + " " + names[mode]);
    }


    private void showTimbreDialog() {
        String[] names = getResources().getStringArray(R.array.timbre_names);
        new AlertDialog.Builder(this)
                .setTitle(R.string.dialog_timbre_title)
                .setSingleChoiceItems(names, timbreIndex, (dialog, which) -> {
                    loadTimbre(which);
                    dialog.dismiss();
                })
                .setNegativeButton(R.string.btn_cancel, null)
                .show();
    }

    private void loadTimbre(int index) {
        if (!AudioEngineRestorer.loadSoundPack(this, index)) {
            Logx.w(TAG_UI, "timbre load failed: " + index);
            return;
        }
        timbreIndex = index;
        String[] names = getResources().getStringArray(R.array.timbre_names);
        String name = names[index];
        tvTimbreName.setText(name);
        prefsManager.setTimbre(index);
        if (!restoringUi) Logx.i(TAG_UI, "timbre=" + index + " " + name);
    }

    private void ensureAudioSamplesLoaded() {
        if (!AudioEngineRestorer.isDefaultSamplesLoaded()) {
            AudioEngineRestorer.loadDefaultSamples(this);
        }
        if (AudioEngineRestorer.getLoadedTimbreIndex() != timbreIndex) {
            AudioEngineRestorer.loadSoundPack(this, timbreIndex);
        }
    }

    private boolean restoreAudioEngine(double targetBpm, boolean paused) {
        AudioEngineRestorer.applyAudioSharingPreference(this);
        // 引擎可能已被 stopPlayback/nativeDestroy 释放：先重建并载入样本，再启动/恢复。
        if (!AudioEngine.isInitialized()) {
            if (!AudioEngine.initialize()) {
                AudioEngineRestorer.resetSampleCache();
                return false;
            }
            ensureAudioSamplesLoaded();
        } else if (AudioEngine.nativeGetState() == AudioEngine.STATE_IDLE) {
            ensureAudioSamplesLoaded();
        }
        boolean restored = AudioEngineRestorer.restorePlaybackState(targetBpm, paused);
        if (!restored) {
            AudioEngineRestorer.resetSampleCache();
        }
        return restored;
    }


    private void startUnlockProgress() {
        cancelUnlockProgress();
        unlockProgress.setProgress(0);
        unlockAnimator = ObjectAnimator.ofInt(unlockProgress, "progress", 0, 2000);
        unlockAnimator.setDuration(1200);
        unlockAnimator.setInterpolator(new LinearInterpolator());
        unlockAnimator.addListener(new AnimatorListenerAdapter() {
            @Override
            public void onAnimationEnd(Animator animation) {
                if (isLocked) {
                    isLocked = false;
                    updateLockState();
                    Logx.i(TAG_UI, "unlock");
                    Toast.makeText(MainActivity.this, getString(R.string.msg_unlocked), Toast.LENGTH_SHORT).show();
                    if (isRunning && !isPaused) {
                        scheduleAutoLock();
                    }
                }
            }
        });
        unlockAnimator.start();
    }

    private void cancelUnlockProgress() {
        if (unlockAnimator != null) {
            unlockAnimator.removeAllListeners();
            unlockAnimator.cancel();
            unlockAnimator = null;
        }
        unlockProgress.setProgress(0);
    }


    private void scheduleAutoLock() {
        scheduleAutoLock(AUTO_LOCK_DELAY_MS);
    }

    private void scheduleAutoLock(long delayMs) {
        cancelAutoLock();
        if (delayMs <= 0L) {
            autoLockNow();
            return;
        }
        autoLockDeadlineElapsed = SystemClock.elapsedRealtime() + delayMs;
        autoLockRunnable = this::autoLockNow;
        autoLockHandler.postDelayed(autoLockRunnable, delayMs);
    }

    private void autoLockNow() {
        autoLockDeadlineElapsed = 0L;
        autoLockRunnable = null;
        if (isRunning && !isPaused && !isLocked) {
            isLocked = true;
            updateLockState();
            Logx.i(TAG_UI, "auto-lock");
            Toast.makeText(MainActivity.this, getString(R.string.msg_auto_locked), Toast.LENGTH_SHORT).show();
        }
    }

    private void cancelAutoLock() {
        autoLockDeadlineElapsed = 0L;
        if (autoLockRunnable != null) {
            autoLockHandler.removeCallbacks(autoLockRunnable);
            autoLockRunnable = null;
        }
    }


    private void adjustBpm(View source, double delta) {
        double newBpm = clampBpm(bpm + delta);
        if (newBpm != bpm) {
            applyBpm(newBpm);

            source.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
            scheduleBpmSave();
            updateServiceNotification();
        }
    }

    /** BPM 变更统一入口：夹取并量化到 0.1 后同步引擎与 UI。 */
    private void applyBpm(double newBpm) {
        if (isLocked) return;
        bpm = clampBpm(newBpm);
        AudioEngine.nativeSetBpm(bpm);
        CadenceNative.setTarget(bpm);
        updateCadenceUi();
        animateBpmChange();
        // 长按连发期间不逐次打点，停手时由 stopBpmRepeat 记一条
        if (bpmHoldRunnable == null) Logx.i(TAG_UI, "bpm=" + bpmText());
    }

    private String bpmText() {
        return formatBpm(bpm);
    }

    private static String formatBpm(double v) {
        return CadenceDisplay.targetText(v);
    }

    /** 量化到 0.1，避免浮点尾巴。 */
    private static double clampBpm(double value) {
        if (Double.isNaN(value) || Double.isInfinite(value)) return 180.0;
        double clamped = Math.max(MIN_BPM, Math.min(MAX_BPM, value));
        return Math.round(clamped * BPM_STEPS_PER_UNIT) / (double) BPM_STEPS_PER_UNIT;
    }

    private static double bpmFromProgress(int p) {
        return MIN_BPM + p / (double) BPM_STEPS_PER_UNIT;
    }

    private void showBpmDialog() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        int pad = dpToPx(20);
        box.setPadding(pad, pad, pad, 0);

        TextView valueView = new TextView(this);
        valueView.setTextSize(32);
        valueView.setGravity(Gravity.CENTER);
        valueView.setTextColor(ACCENT_COLORS[accentColorIndex]);
        valueView.setText(formatBpm(bpm));
        box.addView(valueView);

        SeekBar seek = new SeekBar(this);
        seek.setMax(Math.round((float) ((MAX_BPM - MIN_BPM) * BPM_STEPS_PER_UNIT)));
        seek.setProgress((int) Math.round((bpm - MIN_BPM) * BPM_STEPS_PER_UNIT));
        seek.setProgressTintList(ColorStateList.valueOf(ACCENT_COLORS[accentColorIndex]));
        seek.setThumbTintList(ColorStateList.valueOf(ACCENT_COLORS[accentColorIndex]));
        box.addView(seek);

        seek.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar sb, int progress, boolean fromUser) {
                double value = bpmFromProgress(progress);
                valueView.setText(formatBpm(value));
                if (fromUser) sb.performHapticFeedback(HapticFeedbackConstants.CLOCK_TICK);
            }
            @Override public void onStartTrackingTouch(SeekBar sb) {}
            @Override public void onStopTrackingTouch(SeekBar sb) {}
        });

        new AlertDialog.Builder(this)
                .setTitle(R.string.dialog_bpm_title)
                .setView(box)
                .setPositiveButton(R.string.btn_ok, (d, w) -> {
                    applyBpm(bpmFromProgress(seek.getProgress()));
                    scheduleBpmSave();
                    updateServiceNotification();
                })
                .setNegativeButton(R.string.btn_cancel, null)
                .show();
    }

    private void setupBpmHold(Button btn, double delta) {
        btn.setOnTouchListener(new View.OnTouchListener() {
            private boolean isLongPress = false;
            private final Runnable longPress;

            {
                longPress = () -> {
                    if (btn.isPressed()) {
                        isLongPress = true;
                        // 先置连发标志，首步与后续步一样不在 applyBpm 里打点
                        startBpmRepeat(btn, delta);
                        adjustBpm(btn, delta);
                    }
                };
            }

            @Override
            public boolean onTouch(View v, MotionEvent event) {
                switch (event.getActionMasked()) {
                    case MotionEvent.ACTION_DOWN:
                        isLongPress = false;
                        stopBpmRepeat();
                        bpmHoldHandler.removeCallbacks(longPress);
                        v.setPressed(true);
                        bpmHoldHandler.postDelayed(longPress, android.view.ViewConfiguration.getLongPressTimeout());
                        return true;
                    case MotionEvent.ACTION_UP:
                        bpmHoldHandler.removeCallbacks(longPress);
                        stopBpmRepeat();
                        v.setPressed(false);
                        if (!isLongPress) adjustBpm(v, delta);
                        return true;
                    case MotionEvent.ACTION_CANCEL:
                        bpmHoldHandler.removeCallbacks(longPress);
                        stopBpmRepeat();
                        v.setPressed(false);
                        return true;
                }
                return false;
            }
        });
    }

    private void startBpmRepeat(View source, double delta) {
        stopBpmRepeat();
        bpmHoldStart = bpm;
        bpmHoldRunnable = new Runnable() {
            @Override
            public void run() {
                adjustBpm(source, delta);
                bpmHoldHandler.postDelayed(this, 100);
            }
        };
        bpmHoldHandler.postDelayed(bpmHoldRunnable, 300);
    }

    private void stopBpmRepeat() {
        if (bpmHoldRunnable != null) {
            bpmHoldHandler.removeCallbacks(bpmHoldRunnable);
            bpmHoldRunnable = null;
            if (bpm != bpmHoldStart) Logx.i(TAG_UI, "bpm=" + bpmText());
        }
        flushPendingBpmSave();
    }

    private void flushPendingBpmSave() {
        if (pendingBpmSave != null) {
            prefsSaveHandler.removeCallbacks(pendingBpmSave);
            prefsManager.setBpm(bpm);
            pendingBpmSave = null;
        }
    }

    private void scheduleBpmSave() {
        if (pendingBpmSave != null) {
            prefsSaveHandler.removeCallbacks(pendingBpmSave);
        }
        pendingBpmSave = () -> {
            prefsManager.setBpm(bpm);
            pendingBpmSave = null;
        };
        prefsSaveHandler.postDelayed(pendingBpmSave, 300);
    }


    private void animateBpmChange() {
        final long now = SystemClock.elapsedRealtime();
        if (now - lastBpmAnimMs < 200) return;
        lastBpmAnimMs = now;
        final View target = isRunning ? tvTargetValue : tvPrimaryValue;
        ValueAnimator anim = ValueAnimator.ofFloat(1.0f, 1.10f, 1.0f);
        anim.setDuration(180);
        anim.addUpdateListener(a -> {
            float v = (float) a.getAnimatedValue();
            target.setScaleX(v);
            target.setScaleY(v);
        });
        anim.start();
    }


    private void toggleStartPause() {
        if (!isRunning || isPaused) {
            boolean starting = !isRunning;
            String action = starting ? "start" : "resume";
            if (!restoreAudioEngine(bpm, false)) {
                Logx.w(TAG_UI, action + " failed: audio unavailable");
                Toast.makeText(this, R.string.msg_audio_unavailable, Toast.LENGTH_LONG).show();
                return;
            }
            Logx.i(TAG_UI, action + " bpm=" + bpmText());
            if (starting) {
                isRunning = true;
                resetElapsedClock();
            }
            isPaused = false;
            syncElapsedClock();
            if (starting) resetCadenceStats();
            timerHandler.removeCallbacks(timerRunnable);
            timerHandler.postDelayed(timerRunnable, 1000);
            scheduleAutoLock();
            maybeRequestNotificationPermission();
        } else {
            Logx.i(TAG_UI, "pause");
            MetronomeService.stopCadenceSamplingNow();
            isPaused = true;
            syncElapsedClock();
            AudioEngine.nativePause();
            timerHandler.removeCallbacks(timerRunnable);
            cancelAutoLock();
        }
        updateUI();

        // Paused 时服务继续运行以便快速 Resume；真正结束走 stopPlayback()
        updateServiceNotification();
    }

    private void stopPlayback() {
        Logx.i(TAG_UI, "stop");
        MetronomeService.finishCadenceSessionNow();
        lastCadenceSpm = 0.0;
        AudioEngine.nativeStop();
        // 释放流，避免以 OPEN 状态长期占用 EXCLUSIVE 通路
        AudioEngine.destroy();
        AudioEngineRestorer.resetSampleCache();
        isRunning = false;
        isPaused = false;
        resetElapsedClock();
        timerHandler.removeCallbacks(timerRunnable);
        cancelAutoLock();
        cancelUnlockProgress();
        flushPendingBpmSave();
        updateUI();
        MetronomeService.stopExplicitly(this);
        Toast.makeText(this, R.string.msg_stopped, Toast.LENGTH_SHORT).show();
    }

    /** Back = 显式停止，后台保活靠 Home 键；否则 KEY_RUNNING 残留会让下次冷启动自动出声。 */
    @Override
    public void onBackPressed() {
        if (drawerLayout.isDrawerOpen(GravityCompat.START)) {
            drawerLayout.closeDrawer(GravityCompat.START);
            return;
        }
        if (isRunning) {
            stopPlayback();
        }
        super.onBackPressed();
    }


    private void restartMetronome() {
        MetronomeService.finishCadenceSessionNow();
        lastCadenceSpm = 0.0;
        AudioEngine.nativeStop();
        if (!restoreAudioEngine(bpm, false)) {
            isRunning = false;
            isPaused = false;
            resetElapsedClock();
            timerHandler.removeCallbacks(timerRunnable);
            cancelAutoLock();
            MetronomeService.stopExplicitly(this);
            updateUI();
            Logx.w(TAG_UI, "restart failed: audio unavailable");
            Toast.makeText(this, R.string.msg_audio_unavailable, Toast.LENGTH_LONG).show();
            return;
        }
        Logx.i(TAG_UI, "restart bpm=" + bpmText());
        resetElapsedClock();
        isRunning = true;
        isPaused = false;
        syncElapsedClock();
        timerHandler.removeCallbacks(timerRunnable);
        timerHandler.postDelayed(timerRunnable, 1000);
        updateUI();
        scheduleAutoLock();
        updateServiceNotification();
    }


    private void updateServiceNotification() {
        if (!isRunning) return;
        Intent svcIntent = new Intent(this, MetronomeService.class);
        svcIntent.putExtra("bpm", bpm);
        svcIntent.putExtra("paused", isPaused);
        svcIntent.putExtra("running", isRunning);
        startService(svcIntent);
    }


    /** 惰性申请 READ_PHONE_STATE；已授予时确保 Service 已注册监听。 */
    private void maybeRequestPhonePermission() {
        if (ContextCompat.checkSelfPermission(this, Manifest.permission.READ_PHONE_STATE)
                == PackageManager.PERMISSION_GRANTED) {
            MetronomeService.onPhonePermissionGranted();
            return;
        }
        if (phonePermissionRequested) return;
        phonePermissionRequested = true;
        try {
            phonePermissionLauncher.launch(Manifest.permission.READ_PHONE_STATE);
        } catch (RuntimeException e) {
            phonePermissionRequested = false;
        }
    }

    /** Android 13+ 通知需 POST_NOTIFICATIONS，否则被抑制且无法回到 App。 */
    private void maybeRequestNotificationPermission() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU
                || ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS)
                        == PackageManager.PERMISSION_GRANTED) {
            maybeRequestPhonePermission();
            return;
        }
        if (notificationPermissionRequested) return;
        notificationPermissionRequested = true;
        try {
            notificationPermissionLauncher.launch(Manifest.permission.POST_NOTIFICATIONS);
        } catch (RuntimeException e) {
            notificationPermissionRequested = false;
            maybeRequestPhonePermission();
        }
    }

    private void syncFromPersistedState() {
        boolean running = MetronomeService.hasPersistedPlayback(this);
        boolean paused = running && MetronomeService.wasPersistedPaused(this);
        syncUiWithServiceState(running, paused);
    }

    /** 主线程调用。 */
    private void syncUiWithServiceState(boolean running, boolean paused) {
        MetronomeService.syncElapsedClock(this, running, paused);
        refreshElapsedSeconds();
        if (running == isRunning && paused == isPaused) {
            updateTimerDisplay();
            return;
        }
        if (statsDialog != null) {
            statsDialog.dismiss();
            statsDialog = null;
        }
        isRunning = running;
        isPaused = paused;
        // 通知栏 STOP 不会走 stopPlayback()，必须在这里归零计时器与残留步频
        if (!running) {
            lastCadenceSpm = 0.0;
        }
        timerHandler.removeCallbacks(timerRunnable);
        if (isRunning && !isPaused) {
            timerHandler.postDelayed(timerRunnable, 1000);
            scheduleAutoLock();
        } else {
            cancelAutoLock();
        }
        updateUI();
    }


    /** 仅在 onCreate 检查一次，避免每次 START 都打扰。 */
    private void checkBatteryOptimization() {
        PowerManager pm = (PowerManager) getSystemService(POWER_SERVICE);
        if (pm == null) return;
        if (!pm.isIgnoringBatteryOptimizations(getPackageName())) {
            new AlertDialog.Builder(this)
                    .setTitle(R.string.dialog_battery_title)
                    .setMessage(R.string.dialog_battery_msg)
                    .setPositiveButton(R.string.btn_go_to_settings, (d, w) -> {
                        try {
                            Intent intent = new Intent(
                                    Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                                    Uri.parse("package:" + getPackageName()));
                            startActivity(intent);
                        } catch (Exception e) {
                            // 部分定制 ROM 不支持此 Intent，静默忽略
                        }
                    })
                    .setNegativeButton(R.string.btn_ignore, null)
                    .show();
        }
    }


    private void updateUI() {
        updateTimerDisplay();
        updateStatusDisplay();
        updateLockState();
        updateCadenceUi();
        if (isRunning && !isPaused) {
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        } else {
            getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        }
    }

    private void resetCadenceStats() {
        CadenceSensor.finishSession();
        lastCadenceSpm = 0.0;
        updateCadenceUi();
    }

    private void updateCadenceUi() {
        final double[] snapshot = CadenceNative.snapshot();
        final double cadence = snapshot[CadenceNative.CADENCE];
        final boolean tracking = snapshot[CadenceNative.TRACKING] != 0;
        if (tracking && cadence > 0) lastCadenceSpm = cadence;

        CadenceRingView.Mode mode;
        if (!isRunning) {
            mode = CadenceRingView.Mode.IDLE;
        } else if (!cadenceSupported) {
            mode = CadenceRingView.Mode.WAITING;
        } else if (isPaused) {
            mode = CadenceRingView.Mode.PAUSED;
        } else if (tracking) {
            mode = CadenceRingView.Mode.TRACKING;
        } else {
            mode = CadenceRingView.Mode.WAITING;
        }

        final int accent = ACCENT_COLORS[accentColorIndex];
        final int secondary = ContextCompat.getColor(this, R.color.textSecondary);
        final String targetText = formatBpm(bpm);
        final boolean idle = mode == CadenceRingView.Mode.IDLE;
        final boolean paused = mode == CadenceRingView.Mode.PAUSED;

        layoutTargetRow.setVisibility(idle ? View.GONE : View.VISIBLE);
        tvLabelPrimary.setText(idle ? R.string.label_bpm : R.string.label_spm);
        tvTargetValue.setText(targetText);

        if (idle) {
            tvPrimaryValue.setTextSize(TypedValue.COMPLEX_UNIT_SP,
                    isWholeBpm() ? VALUE_TEXT_SIZE_LARGE_SP : VALUE_TEXT_SIZE_SMALL_SP);
            tvPrimaryValue.setText(idleBpmText());
            tvPrimaryValue.setTextColor(accent);
            tvCadenceStatus.setText(R.string.msg_start_for_cadence);
            tvCadenceStatus.setTextColor(secondary);
        } else {
            final String valueText;
            if (mode == CadenceRingView.Mode.TRACKING) {
                valueText = String.valueOf(Math.round(cadence));
            } else if (paused && lastCadenceSpm > 0) {
                valueText = String.valueOf(Math.round(lastCadenceSpm));
            } else {
                valueText = "–";
            }
            final boolean hasValue = !"–".equals(valueText);
            tvPrimaryValue.setTextSize(TypedValue.COMPLEX_UNIT_SP,
                    hasValue ? VALUE_TEXT_SIZE_LARGE_SP : VALUE_TEXT_SIZE_SMALL_SP);
            tvPrimaryValue.setText(valueText);
            tvPrimaryValue.setTextColor(!hasValue || paused ? secondary : accent);
            tvTargetValue.setTextColor(paused ? secondary : targetValueColor);

            if (mode == CadenceRingView.Mode.TRACKING) {
                final long delta = Math.round(cadence - bpm);
                tvCadenceStatus.setText("Δ " + CadenceDisplay.signedDelta(delta));
                tvCadenceStatus.setTextColor(CadenceDisplay.deltaColor(this, delta, accent));
            } else if (paused) {
                tvCadenceStatus.setText(R.string.label_paused_status);
                tvCadenceStatus.setTextColor(secondary);
            } else if (!cadenceSupported) {
                tvCadenceStatus.setText(R.string.msg_no_sensor);
                tvCadenceStatus.setTextColor(secondary);
            } else {
                tvCadenceStatus.setText(R.string.label_waiting);
                tvCadenceStatus.setTextColor(secondary);
            }
        }

        final float shownCadence = mode == CadenceRingView.Mode.TRACKING
                ? (float) cadence
                : mode == CadenceRingView.Mode.PAUSED ? (float) lastCadenceSpm : 0f;
        cadenceRing.setData(mode, shownCadence, (float) bpm);

        tvSteps.setText(CadenceDisplay.stepsText(this, (long) snapshot[CadenceNative.STEPS]));
    }

    private boolean isWholeBpm() {
        return Math.abs(bpm - Math.round(bpm)) < 0.05;
    }

    /** 环心停止态：整数步频用 62sp，带小数时收一档避免顶到数值列边缘。 */
    private String idleBpmText() {
        return isWholeBpm()
                ? String.valueOf(Math.round(bpm))
                : formatBpm(bpm);
    }

    private void updateTimerDisplay() {
        int h = elapsedSeconds / 3600;
        int m = (elapsedSeconds % 3600) / 60;
        int s = elapsedSeconds % 60;
        tvTimer.setText(String.format("%02d:%02d:%02d", h, m, s));
    }

    private void updateStatusDisplay() {
        if (!isRunning) {
            tvStatus.setText(R.string.status_stopped);
            viewStatusDot.setBackgroundResource(R.drawable.status_dot);
            btnStartPause.setText(R.string.btn_start);
        } else if (isPaused) {
            tvStatus.setText(R.string.status_paused);
            viewStatusDot.setBackgroundResource(R.drawable.status_dot);
            btnStartPause.setText(R.string.btn_resume);
        } else {
            tvStatus.setText(R.string.status_running);
            viewStatusDot.setBackgroundResource(R.drawable.status_dot_active);
            btnStartPause.setText(R.string.btn_pause);
        }
        btnRestart.setVisibility(isRunning ? View.VISIBLE : View.GONE);
    }


    private void showThemeDialog() {
        final String[] names = getResources().getStringArray(R.array.accent_names);
        AlertDialog.Builder b = new AlertDialog.Builder(this);
        b.setTitle(R.string.dialog_theme_title);
        b.setSingleChoiceItems(
            new BaseAdapter() {
                @Override public int getCount() { return ACCENT_COLORS.length; }
                @Override public Object getItem(int p) { return p; }
                @Override public long getItemId(int p) { return p; }
                @Override public View getView(int pos, View cv, ViewGroup parent) {
                    LinearLayout row = new LinearLayout(MainActivity.this);
                    row.setOrientation(LinearLayout.HORIZONTAL);
                    row.setGravity(Gravity.CENTER_VERTICAL);
                    row.setPadding(dpToPx(20), dpToPx(14), dpToPx(20), dpToPx(14));
                    GradientDrawable d = new GradientDrawable();
                    d.setShape(GradientDrawable.OVAL);
                    d.setColor(ACCENT_COLORS[pos]);
                    View circle = new View(MainActivity.this);
                    int sz = dpToPx(20);
                    LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(sz, sz);
                    lp.setMarginEnd(dpToPx(16));
                    circle.setLayoutParams(lp);
                    circle.setBackground(d);
                    row.addView(circle);
                    TextView tv = new TextView(MainActivity.this);
                    tv.setText(names[pos]);
                    tv.setTextColor(pos == accentColorIndex ? ACCENT_COLORS[pos] : 0xFFCCCCCC);
                    tv.setTextSize(16);
                    row.addView(tv);
                    return row;
                }
            },
            accentColorIndex,
            (dialog, which) -> {
                accentColorIndex = which;
                applyAccentColor(ACCENT_COLORS[which]);
                prefsManager.setAccentIndex(which);
                dialog.dismiss();
            }
        );
        b.setNegativeButton(R.string.btn_cancel, null);
        b.show();
    }

    private void applyAccentColor(int color) {
        GradientDrawable circleBg = new GradientDrawable();
        circleBg.setShape(GradientDrawable.OVAL);
        circleBg.setColor(color);
        btnThemeColor.setBackground(circleBg);
        String[] names = getResources().getStringArray(R.array.accent_names);
        tvThemeName.setText(names[accentColorIndex]);
        tvThemeName.setTextColor(color);
        GradientDrawable lockRingBg = new GradientDrawable();
        lockRingBg.setShape(GradientDrawable.OVAL);
        lockRingBg.setColor(0xFF2A2A2A);
        lockRingBg.setStroke(dpToPx(2), color);
        lockRing.setBackground(lockRingBg);
        for (Button btn : new Button[]{btnBpmMinus5, btnBpmMinus1, btnBpmPlus1, btnBpmPlus5}) {
            btn.setBackground(makeBpmRippleBg(color));
        }
        btnStartPause.setBackground(makeStartPauseBg(color));
        btnGain.setBackground(makeBpmRippleBg(color));
        btnGain.setTextColor(color);
        ColorStateList csl = ColorStateList.valueOf(color);
        seekTickVolume.setThumbTintList(csl);
        seekTickVolume.setProgressTintList(csl);
        unlockProgress.setProgressTintList(csl);
        tvAccentName.setTextColor(color);
        tvAccentArrow.setTextColor(color);
        tvThemeArrow.setTextColor(color);
        tvLangValue.setTextColor(color);
        drawerLang.setBackground(makeTimbreRowBg(color));
        drawerTheme.setBackground(makeTimbreRowBg(color));
        drawerAccent.setBackground(makeTimbreRowBg(color));
        tvTimbreName.setTextColor(color);
        tvTimbreArrow.setTextColor(color);
        drawerTimbre.setBackground(makeTimbreRowBg(color));
        drawerLogToFile.setBackground(makeTimbreRowBg(color));
        btnCloseSettings.setTextColor(color);
        btnSettings.setColorFilter(color);
        int[][] switchStates = {{android.R.attr.state_checked}, {}};
        switchLogToFile.setThumbTintList(new ColorStateList(switchStates,
                new int[]{color, 0xFF9E9E9E}));
        switchLogToFile.setTrackTintList(new ColorStateList(switchStates,
                new int[]{
                        Color.argb(128, Color.red(color), Color.green(color), Color.blue(color)),
                        0xFF3A3A3A
                }));
        updateLogStateText(switchLogToFile.isChecked());
        targetValueColor = deriveTargetColor(color);
        if (isRunning && isPaused) {
            final int secondary = ContextCompat.getColor(this, R.color.textSecondary);
            tvPrimaryValue.setTextColor(secondary);
            tvTargetValue.setTextColor(secondary);
        } else {
            tvPrimaryValue.setTextColor(color);
            tvTargetValue.setTextColor(targetValueColor);
        }
        btnStats.setTextColor(color);
        cadenceRing.setAccent(color);
        cadenceRing.setTargetColor(targetValueColor);
        btnRestart.setBackground(makeBpmRippleBg(color));
        btnRestart.setTextColor(color);
        if (!restoringUi) Logx.i(TAG_UI, "theme=" + accentColorIndex + " " + tvThemeName.getText());
    }

    /** 目标数字色：沿用主题色相、压饱和，与实测步频区分又保持同族。 */
    private static int deriveTargetColor(int accent) {
        final float[] hsv = new float[3];
        Color.colorToHSV(accent, hsv);
        if (hsv[1] < 0.15f) return 0xFF8E8E93;
        hsv[1] *= 0.62f;
        hsv[2] = Math.min(1f, hsv[2] * 0.96f);
        return Color.HSVToColor(hsv);
    }

    private android.graphics.drawable.Drawable makeBpmRippleBg(int accent) {
        GradientDrawable content = new GradientDrawable();
        content.setShape(GradientDrawable.RECTANGLE);
        content.setColor(0xFF2A2A2A);
        content.setCornerRadius(dpToPx(8));
        content.setStroke(dpToPx(1), accent);
        GradientDrawable mask = new GradientDrawable();
        mask.setShape(GradientDrawable.RECTANGLE);
        mask.setColor(0xFFFFFFFF);
        mask.setCornerRadius(dpToPx(8));
        return new RippleDrawable(ColorStateList.valueOf(accent), content, mask);
    }

    private android.graphics.drawable.Drawable makeStartPauseBg(int accent) {
        GradientDrawable d = new GradientDrawable();
        d.setShape(GradientDrawable.RECTANGLE);
        d.setColor(accent);
        d.setCornerRadius(dpToPx(12));
        return new RippleDrawable(ColorStateList.valueOf(0x40FFFFFF), d, null);
    }

    private android.graphics.drawable.Drawable makeTimbreRowBg(int accent) {
        GradientDrawable content = new GradientDrawable();
        content.setShape(GradientDrawable.RECTANGLE);
        content.setColor(ContextCompat.getColor(this, R.color.cardBackground));
        content.setCornerRadius(dpToPx(10));
        content.setStroke(dpToPx(1), accent);
        int ripple = Color.argb(68, Color.red(accent), Color.green(accent), Color.blue(accent));
        return new RippleDrawable(ColorStateList.valueOf(ripple), content, null);
    }

    private int dpToPx(int dp) {
        return Math.round(dp * getResources().getDisplayMetrics().density);
    }

    private void toggleLanguage() {
        String next = prefsManager.getLanguage().equals("zh") ? "en" : "zh";
        Logx.i(TAG_UI, "language=" + next);
        prefsManager.setLanguage(next);
        applyLanguage(next);
        // recreate() 不杀进程，后台服务与 WakeLock 不受影响
        recreate();
    }

    private void applyLanguage(String lang) {
        Locale locale = new Locale(lang);
        Locale.setDefault(locale);
        Resources res = getResources();
        Configuration config = res.getConfiguration();
        config.setLocale(locale);
        res.updateConfiguration(config, res.getDisplayMetrics());
    }

    private void updateLockState() {
        boolean enabled = !isLocked;
        btnLock.setText(isLocked ? "🔒" : "🔓");
        btnLock.setContentDescription(getString(isLocked ? R.string.desc_unlock : R.string.desc_lock));
        int accent = ACCENT_COLORS[accentColorIndex];
        // 锁定只禁用会改变播放状态的入口
        for (Button btn : new Button[]{btnBpmMinus5, btnBpmMinus1, btnBpmPlus1, btnBpmPlus5}) {
            btn.setEnabled(enabled);
            btn.setBackground(makeBpmRippleBg(accent));
        }
        layoutCadenceTap.setEnabled(enabled);
        layoutCadenceTap.setAlpha(enabled ? 1.0f : 0.6f);
        seekTickVolume.setEnabled(enabled);
        seekTickVolume.setAlpha(enabled ? 1.0f : 0.6f);
        btnGain.setEnabled(enabled);
        btnGain.setAlpha(enabled ? 1.0f : 0.6f);
        layoutBpmControls.setAlpha(enabled ? 1.0f : 0.6f);
        btnStartPause.setEnabled(enabled);
        btnStartPause.setAlpha(enabled ? 1.0f : 0.6f);
        btnRestart.setEnabled(enabled);
        btnRestart.setAlpha(enabled ? 1.0f : 0.6f);
    }
}
