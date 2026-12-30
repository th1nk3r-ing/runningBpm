#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// 通知名常量 — .mm 与 Swift 共用（clang importer 映射为 Notification.Name，勿复制字面量）。
///   RequiresPause → 需暂停（中断结束/路由断开）；StateChanged → 桥接内部可见状态变化
FOUNDATION_EXPORT NSString * const RunBeatAudioInterruptionRequiresPauseNotification;
FOUNDATION_EXPORT NSString * const RunBeatAudioStateChangedNotification;

@interface AudioEngineBridge : NSObject

+ (instancetype)shared;

- (BOOL)startWithBpm:(double)bpm;
- (void)stop;
- (void)pause;
- (BOOL)resume;

/// 系统中断开始：非 Idle 状态停流挂起；Running 意图公开为暂停，等待 ended 恢复。
- (void)handleAudioInterruptionBegan;
- (void)handleAudioInterruptionEndedShouldResume:(BOOL)shouldResume;
- (void)handleAudioRouteChange;
/// 媒体服务重置后旧 AudioUnit 失效：丢弃 driver 并按新硬件重建（Paused/Idle 保持静默）。
- (void)handleMediaServicesReset;

- (void)setBpm:(double)bpm;
- (void)setTickVolume:(double)vol;     // [0.0, 1.0]
- (void)setChimeVolume:(double)vol;    // PLANNED（整点报时）：Swift 层暂未接线
- (void)setAccentMode:(NSInteger)mode;  // 0=AllHeavy 1=AllLight 2=Every2 3=Every2Light 4=Every4 5=Every4Light（见 AudioEngine::AccentMode；越界回落 0）
- (void)setOutputGain:(double)gain;    // x1 / x2 / x3

- (BOOL)loadTickHiWithFileURL:(NSURL *)hiURL tickLo:(NSURL *)loURL;
// PLANNED（整点报时）：Swift 层暂未接线，接口保留。
- (BOOL)loadChimeWithFileURL:(NSURL *)chimeURL;

// PLANNED（整点报时）：Swift 层暂未接线，接口保留。
- (void)triggerChime;

@property (nonatomic, readonly) BOOL isRunning;
@property (nonatomic, readonly) BOOL isPaused;
/// 播放意图为 Running（含启动/恢复失败后的退避重试与中断挂起）。
@property (nonatomic, readonly) BOOL wantsPlayback;

@end

/// 统一日志门面：与 C++ / Android 共用级别、格式与轮转文件。
@interface AudioEngineBridge (Logging)

/// 幂等；App 启动时调用一次即可。
+ (void)setupLogging;

/// 面板开关：关闭后仍走 os_log，仅停止写文件。
+ (void)setFileLoggingEnabled:(BOOL)enabled;

+ (void)logInfo:(NSString *)category message:(NSString *)message;
+ (void)logWarn:(NSString *)category message:(NSString *)message;
+ (void)logError:(NSString *)category message:(NSString *)message;

@end

NS_ASSUME_NONNULL_END
