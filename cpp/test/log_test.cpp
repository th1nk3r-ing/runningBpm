#include "../core/Log.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace {

std::vector<std::string> tempDirs;

std::string ReadFile(const std::string& path) {
    std::ifstream in(path);
    std::stringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

bool Contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

bool FileExists(const std::string& path) {
    std::ifstream in(path);
    return in.good();
}

std::size_t FileSize(const std::string& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    return in ? static_cast<std::size_t>(in.tellg()) : 0;
}

bool NewDir(std::string& out) {
    char dirTemplate[] = "/tmp/runbeat-log-test-XXXXXX";
    const char* dir = mkdtemp(dirTemplate);
    if (dir == nullptr) {
        printf("mkdtemp failed\n");
        return false;
    }
    out = dir;
    tempDirs.emplace_back(out);
    return true;
}

void CleanupTempDirs() {
    for (const auto& dir : tempDirs) {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
}

std::string ResolveSelfExecutable(const char* argv0) {
    std::error_code ec;
    const auto procSelf = std::filesystem::canonical("/proc/self/exe", ec);
    if (!ec) return procSelf.string();
#ifdef __APPLE__
    char path[4096];
    uint32_t size = sizeof(path);
    if (_NSGetExecutablePath(path, &size) == 0) {
        const auto canonical = std::filesystem::canonical(path, ec);
        return ec ? std::string(path) : canonical.string();
    }
#endif
    const auto absolute = std::filesystem::absolute(argv0, ec);
    return ec ? std::string(argv0) : absolute.string();
}

bool ExitWithoutShutdownIsClean(const std::string& self) {
    const pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        execl(self.c_str(), self.c_str(), "--exit-without-shutdown",
              static_cast<char*>(nullptr));
        _exit(127);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    int status = 0;
    for (;;) {
        const pid_t waited = waitpid(pid, &status, WNOHANG);
        if (waited == pid) {
            return WIFEXITED(status) && WEXITSTATUS(status) == 0;
        }
        if (waited < 0 && errno != EINTR) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            return false;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

class CaptureSink final : public spdlog::sinks::base_sink<std::mutex> {
public:
    bool Contains(const std::string& needle) {
        std::lock_guard<std::mutex> lock(textMutex_);
        return text_.find(needle) != std::string::npos;
    }

protected:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        std::lock_guard<std::mutex> lock(textMutex_);
        text_.append(msg.payload.data(), msg.payload.size());
        text_.push_back('\n');
    }
    void flush_() override {}

private:
    std::mutex textMutex_;
    std::string text_;
};

class ThrowSink final : public spdlog::sinks::base_sink<std::mutex> {
protected:
    void sink_it_(const spdlog::details::log_msg&) override {
        throw std::runtime_error("sink failure");
    }
    void flush_() override {}
};

}

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "--exit-without-shutdown") {
        beat::log::Init({std::string(), spdlog::level::trace, std::size_t(1) << 20, 1, false});
        if (auto* tick = beat::log::TickLogger()) {
            tick->log(spdlog::level::trace, "{}", "exit-without-shutdown");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return 0;
    }

    std::string logDir;
    if (!NewDir(logDir)) return 1;
    int failed = 0;
    auto check = [&](const char* name, bool cond) {
        if (!cond) {
            ++failed;
            printf("FAIL: %s\n", name);
        }
        return cond;
    };
    const std::string logPath = logDir + "/runbeat.log";

    beat::log::Init({logDir, spdlog::level::trace, std::size_t(1) << 20, 3, false});
    beat::log::Get("RunBeat-Native")->info("disabled-start");
    beat::log::Shutdown();
    const bool noFileCreated = check("disabled start creates no file", !FileExists(logPath));
    printf("disabled start creates no file: %s\n", noFileCreated ? "yes" : "no");

    beat::log::Init({logDir, spdlog::level::trace, std::size_t(1) << 20, 3, true});
    beat::log::Get("RunBeat-Native")->info("first");
    beat::log::SetFileEnabled(false);
    beat::log::Get("RunBeat-Native")->info("second");
    beat::log::SetFileEnabled(true);
    beat::log::Get("RunBeat-Native")->info("third");
    beat::log::Shutdown();

    const std::string content = ReadFile(logPath);
    const bool firstKept = check("toggle first kept", Contains(content, "first"));
    const bool secondDropped = check("toggle disabled dropped", !Contains(content, "second"));
    const bool thirdKept = check("toggle re-enabled kept", Contains(content, "third"));
    const bool patternOk = check("toggle pattern", Contains(content, "[RunBeat-Native]"));
    printf("toggle: first kept=%s, disabled dropped=%s, re-enabled kept=%s, pattern=%s\n",
           firstKept ? "yes" : "no", secondDropped ? "yes" : "no", thirdKept ? "yes" : "no",
           patternOk ? "yes" : "no");

    beat::log::Init({logDir, spdlog::level::warn, std::size_t(1) << 20, 3, true});
    beat::log::Get("RunBeat-Native")->info("filtered-info");
    beat::log::Get("RunBeat-Native")->warn("kept-warn");
    beat::log::Shutdown();
    const std::string filtered = ReadFile(logPath);
    const bool levelOk = check("level filter",
                               !Contains(filtered, "filtered-info") && Contains(filtered, "kept-warn"));
    printf("level filter: %s\n", levelOk ? "yes" : "no");

    // Shutdown 后 spdlog 无 default logger，取用与再次 Init 都不得崩溃
    beat::log::Get("RunBeat-Native")->info("after-shutdown");
    beat::log::Init({logDir, spdlog::level::trace, std::size_t(1) << 20, 3});
    beat::log::Get("New-Tag")->info("after-reinit");
    beat::log::Shutdown();
    const bool reinitOk = check("re-init after shutdown", Contains(ReadFile(logPath), "after-reinit"));
    printf("re-init after shutdown: %s\n", reinitOk ? "yes" : "no");

    std::string rotDir;
    if (!NewDir(rotDir)) return 1;
    const std::size_t rotBytes = std::size_t(8) << 10;
    beat::log::Init({rotDir, spdlog::level::trace, rotBytes, 3, true});
    for (int i = 0; i < 2000; ++i) {
        beat::log::Get("Rotate")->info("rotate-{:05d}-padding-padding-padding-padding", i);
    }
    beat::log::Shutdown();
    const std::size_t cap = rotBytes + 256;
    const bool rotated = check("rotate files",
                               FileExists(rotDir + "/runbeat.1.log") && FileExists(rotDir + "/runbeat.2.log"));
    const bool capped = check("rotate capped",
                              FileSize(rotDir + "/runbeat.log") <= cap &&
                              FileSize(rotDir + "/runbeat.1.log") <= cap);
    const bool newestKept = check("rotate newest", Contains(ReadFile(rotDir + "/runbeat.log"), "rotate-01999-"));
    const bool oldestDropped = check("rotate oldest dropped",
                                     !Contains(ReadFile(rotDir + "/runbeat.2.log"), "rotate-00000-"));
    printf("rotate: files=%s capped=%s newest=%s oldest-dropped=%s\n",
           rotated ? "yes" : "no", capped ? "yes" : "no", newestKept ? "yes" : "no",
           oldestDropped ? "yes" : "no");

    std::string twoDir;
    if (!NewDir(twoDir)) return 1;
    {
        std::ofstream legacy(twoDir + "/runbeat.2.log");
        legacy << "legacy";
    }
    beat::log::Init({twoDir, spdlog::level::trace, rotBytes, 1, true});
    for (int i = 0; i < 2000; ++i) {
        beat::log::Get("Rotate")->info("two-{:05d}-padding-padding-padding-padding", i);
    }
    beat::log::Shutdown();
    const bool twoFiles = check("two files kept",
                                FileExists(twoDir + "/runbeat.1.log") &&
                                !FileExists(twoDir + "/runbeat.2.log"));
    const bool twoCapped = check("two files capped",
                                 FileSize(twoDir + "/runbeat.log") <= cap &&
                                 FileSize(twoDir + "/runbeat.1.log") <= cap);
    printf("two files: kept=%s capped=%s\n", twoFiles ? "yes" : "no", twoCapped ? "yes" : "no");

    std::string flushDir;
    if (!NewDir(flushDir)) return 1;
    beat::log::Init({flushDir, spdlog::level::trace, std::size_t(1) << 20, 3, true});
    beat::log::Get("Flush")->info("flush-before-unbind");
    beat::log::SetFileEnabled(false);
    const bool flushed = check("flush on unbind", Contains(ReadFile(flushDir + "/runbeat.log"), "flush-before-unbind"));
    beat::log::Shutdown();
    printf("flush on unbind: %s\n", flushed ? "yes" : "no");

    std::string emptyDir;
    if (!NewDir(emptyDir)) return 1;
    beat::log::Init({emptyDir, spdlog::level::trace, std::size_t(1) << 20, 3, false});
    const bool noFileWhileOff = check("empty toggle off creates nothing", !FileExists(emptyDir + "/runbeat.log"));
    beat::log::SetFileEnabled(true);
    const bool emptyFileOnEnable = check("empty toggle enable creates empty file",
                                         FileExists(emptyDir + "/runbeat.log") &&
                                         FileSize(emptyDir + "/runbeat.log") == 0);
    beat::log::Get("Empty")->info("after-enable");
    beat::log::SetFileEnabled(false);
    const bool wroteAfterEnable = check("empty toggle writes after enable",
                                        FileSize(emptyDir + "/runbeat.log") > 0);
    beat::log::Shutdown();
    printf("toggle: off-creates-nothing=%s, enable-creates-empty-file=%s, writes-after=%s\n",
           noFileWhileOff ? "yes" : "no", emptyFileOnEnable ? "yes" : "no",
           wroteAfterEnable ? "yes" : "no");

    std::string stressDir;
    if (!NewDir(stressDir)) return 1;
    beat::log::Init({stressDir, spdlog::level::trace, std::size_t(32) << 20, 3, true});
    std::atomic<bool> stopToggle{false};
    std::atomic<int> toggleCount{0};
    std::thread toggler([&stopToggle, &toggleCount] {
        while (!stopToggle.load(std::memory_order_relaxed)) {
            beat::log::SetFileEnabled(false);
            beat::log::SetFileEnabled(true);
            toggleCount.fetch_add(1, std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    constexpr int kThreads = 4;
    constexpr int kLines = 20000;
    std::vector<std::thread> writers;
    writers.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        writers.emplace_back([t] {
            for (int i = 0; i < kLines; ++i) beat::log::Get("Stress")->info("stress-{}-{}", t, i);
        });
    }
    for (auto& writer : writers) writer.join();
    stopToggle.store(true);
    toggler.join();
    beat::log::SetFileEnabled(true);
    beat::log::Get("Stress")->info("stress-{}", "final");
    beat::log::Shutdown();

    int validLines = 0;
    int malformed = 0;
    int finalMarkers = 0;
    int lastSeq[kThreads];
    for (int& v : lastSeq) v = -1;
    bool monotonic = true;
    {
        std::istringstream reader(ReadFile(stressDir + "/runbeat.log"));
        const std::string marker = "] [Stress] stress-";
        std::string line;
        while (std::getline(reader, line)) {
            if (line.empty()) continue;
            const auto pos = line.find(marker);
            if (line.front() != '[' || pos == std::string::npos) {
                ++malformed;
                continue;
            }
            const std::string payload = line.substr(pos + marker.size());
            if (payload == "final") {
                ++finalMarkers;
                continue;
            }
            const auto dash = payload.find('-');
            int thread = -1;
            int seq = -1;
            try {
                thread = std::stoi(payload.substr(0, dash));
                seq = std::stoi(payload.substr(dash + 1));
            } catch (...) {
                ++malformed;
                continue;
            }
            if (dash == std::string::npos || thread < 0 || thread >= kThreads || seq < 0) {
                ++malformed;
                continue;
            }
            if (seq <= lastSeq[thread]) monotonic = false;
            lastSeq[thread] = seq;
            ++validLines;
        }
    }
    const bool stressOk = check("concurrent stress",
                                malformed == 0 && finalMarkers == 1 &&
                                validLines > kThreads * kLines / 2 && monotonic);
    printf("concurrent: toggles=%d kept=%d malformed=%d final=%d ordering=%s -> %s\n",
           toggleCount.load(), validLines, malformed, finalMarkers, monotonic ? "ok" : "broken",
           stressOk ? "yes" : "no");

    // 每拍经无锁队列落盘，溢出计数也进文件
    std::string tickDir;
    if (!NewDir(tickDir)) return 1;
    beat::log::Init({tickDir, spdlog::level::trace, std::size_t(4) << 20, 3, true});
    beat::log::Get("Tick")->info("file-probe");
    spdlog::logger* tick = beat::log::TickLogger();
    const bool tickLoggerReady = check("tick logger ready", tick != nullptr);
    if (tick != nullptr) {
        tick->log(spdlog::level::trace, "beat={} frame={} sr={}", 42ULL, 7680ULL, 48000);
    }
    if (tick != nullptr) {
        // 队列 256 槽，灌 4000 条必然溢出
        for (int i = 0; i < 4000; ++i) tick->log(spdlog::level::trace, "burst={}", i);
    }
    beat::log::Shutdown();
    const std::string tickLog = ReadFile(tickDir + "/runbeat.log");
    const bool beatLanded = check("tick log beat landed",
                                  Contains(tickLog, "[RunBeat-Beat]") &&
                                  Contains(tickLog, "beat=42 frame=7680 sr=48000"));
    const bool dropReported = check("tick log drop reported", Contains(tickLog, "beat log dropped="));
    printf("tick log: ready=%s landed=%s dropped-reported=%s\n", tickLoggerReady ? "yes" : "no",
           beatLanded ? "yes" : "no", dropReported ? "yes" : "no");

    // tick logger 不进公共 registry，也不复用同名普通 logger
    std::string tickRegDir;
    if (!NewDir(tickRegDir)) return 1;
    auto normalBeat = beat::log::Get("RunBeat-Beat");
    beat::log::Init({tickRegDir, spdlog::level::trace, std::size_t(4) << 20, 3, true});
    spdlog::logger* liveTick = beat::log::TickLogger();
    const bool tickPrivate = check("tick logger private",
                                   liveTick != nullptr && liveTick != normalBeat.get() &&
                                   spdlog::get("RunBeat-Beat") == normalBeat);
    if (liveTick != nullptr) liveTick->log(spdlog::level::trace, "{}", "private-tick");
    normalBeat->info("regular-beat");
    beat::log::Shutdown();
    normalBeat.reset();
    const std::string tickRegLog = ReadFile(tickRegDir + "/runbeat.log");
    const bool tickPathOk = check("tick logger separate from registry",
                                  Contains(tickRegLog, "private-tick") &&
                                  Contains(tickRegLog, "regular-beat"));
    printf("tick registry: private=%s separate=%s\n", tickPrivate ? "yes" : "no",
           tickPathOk ? "yes" : "no");

    // 写失败经系统 sink 告警且不递归写 gate；系统 sink 抛异常不阻断文件通道
    std::string failDir;
    if (!NewDir(failDir)) return 1;
    beat::log::Init({failDir, spdlog::level::trace, std::size_t(1) << 20, 3, true});
    auto capture = std::make_shared<CaptureSink>();
    auto throwing = std::make_shared<ThrowSink>();
    auto& st = beat::log::detail::state();
    st.tickSystemSink = capture;
    st.gate->add_sink(throwing);
    spdlog::logger* failTick = beat::log::TickLogger();
    if (failTick != nullptr) failTick->log(spdlog::level::trace, "{}", "write-fail");
    bool warned = false;
    for (int i = 0; i < 200 && !warned; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        warned = capture->Contains("beat log write failed=1");
    }
    const bool writeFailWarned = check("write failure warning", warned);
    const bool writeFailConsumed =
            check("write failure counter consumed", beat::log::detail::beatQueue().TakeWriteFailures() == 0);
    st.gate->remove_sink(throwing);
    st.tickSystemSink = throwing;
    if (failTick != nullptr) {
        for (int i = 0; i < 4000; ++i) failTick->log(spdlog::level::trace, "drop={}", i);
    }
    beat::log::Shutdown();
    const std::string failLog = ReadFile(failDir + "/runbeat.log");
    const bool systemThrowKeepsFile =
            check("system sink throw keeps file channel", Contains(failLog, "beat log dropped="));
    const bool writeFailNotInFile =
            check("write failure warning skips file", !Contains(failLog, "beat log write failed="));
    printf("write failure: warned=%s consumed=%s system-throw-file=%s not-in-file=%s\n",
           writeFailWarned ? "yes" : "no", writeFailConsumed ? "yes" : "no",
           systemThrowKeepsFile ? "yes" : "no", writeFailNotInFile ? "yes" : "no");

    // 目录不可写时降级，不抛不崩
    beat::log::Init({"/dev/null/nope", spdlog::level::trace, std::size_t(1) << 20, 3, true});
    beat::log::Get("BadDir")->info("survived-bad-dir");
    beat::log::Shutdown();
    const bool degraded = check("unwritable dir degraded", !FileExists("/dev/null/nope/runbeat.log"));
    printf("unwritable dir degraded: %s\n", degraded ? "yes" : "no");

    auto preInitLogger = beat::log::Get("PreInit");
    preInitLogger->info("before-init");
    beat::log::SetFileEnabled(true);              // 未 Init，不得建文件
    beat::log::Shutdown();                        // 未 Init，应为 no-op
    std::string cycleDir;
    if (!NewDir(cycleDir)) return 1;
    beat::log::Init({cycleDir, spdlog::level::trace, std::size_t(1) << 20, 3, true});
    beat::log::Get("Cycle")->info("cycle-line");
    beat::log::Get("Cycle")->trace("cycle-trace");
    preInitLogger->info("pre-init-bound");
    beat::log::Shutdown();
    beat::log::Shutdown();  // 重复 Shutdown
    beat::log::Init({cycleDir, spdlog::level::trace, std::size_t(1) << 20, 3, true});
    beat::log::Get("Cycle2")->info("cycle-reinit");
    beat::log::Shutdown();
    const std::string cycleLog = ReadFile(cycleDir + "/runbeat.log");
    const bool cycleTrace = Contains(cycleLog, "cycle-trace");  // release 构建同样保留 trace
    const bool preInitOk = check("pre-init logger writes after init",
                                 Contains(cycleLog, "pre-init-bound") &&
                                 !Contains(cycleLog, "before-init"));
    const bool cycleOk = check("lifecycle edges",
                               Contains(cycleLog, "cycle-line") && Contains(cycleLog, "cycle-reinit") &&
                               cycleTrace);
    printf("lifecycle edges: %s, pre-init=%s (trace-in-release=%s)\n", cycleOk ? "yes" : "no",
           preInitOk ? "yes" : "no", cycleTrace ? "yes" : "no");

    // Shutdown 后开开关不得按旧目录重开；换目录后必须写新目录
    std::string reopenDir;
    if (!NewDir(reopenDir)) return 1;
    beat::log::Init({reopenDir, spdlog::level::trace, std::size_t(1) << 20, 3, false});
    beat::log::Shutdown();
    beat::log::SetFileEnabled(true);
    const bool noReopen = check("reopen after shutdown blocked", !FileExists(reopenDir + "/runbeat.log"));

    std::string dirB;
    if (!NewDir(dirB)) return 1;
    beat::log::Init({dirB, spdlog::level::trace, std::size_t(1) << 20, 3, true});
    beat::log::Get("Cycle3")->info("dir-b");
    beat::log::Shutdown();
    const bool newDirUsed = check("new dir honored", Contains(ReadFile(dirB + "/runbeat.log"), "dir-b"));
    printf("reopen after shutdown blocked=%s, new dir honored=%s\n", noReopen ? "yes" : "no",
           newDirUsed ? "yes" : "no");

    const bool exitClean =
            check("exit without shutdown", ExitWithoutShutdownIsClean(ResolveSelfExecutable(argv[0])));
    printf("exit without shutdown: %s\n", exitClean ? "yes" : "no");

    CleanupTempDirs();
    printf("\n=== %s ===\n", failed == 0 ? "PASS" : "FAIL");
    return failed == 0 ? 0 : 1;
}
