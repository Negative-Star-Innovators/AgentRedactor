#include "uninstall.h"

#include "cli_native_auth.h"
#include "model_downloader.h"
#include "utils.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <libproc.h>
#include <optional>
#include <string>
#include <sys/proc_info.h>
#include <sys/types.h>
#include <thread>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace AgentRedactor {

namespace {

bool AskConfirm() {
    std::fputs("This will permanently delete Agent Redactor, its settings, logs, and downloaded models.\n", stderr);
    std::fputs("Type 'yes' to continue: ", stderr);
    std::fflush(stderr);
    char line[16] = {};
    if (!std::fgets(line, sizeof(line), stdin)) return false;
    std::string answer(line);
    while (!answer.empty() && (answer.back() == '\n' || answer.back() == '\r')) answer.pop_back();
    return answer == "yes";
}

// PIDs of running processes named exactly "agentredactor" (pgrep -x is the
// macOS counterpart of Linux pidof -x).
std::vector<pid_t> PidsOfEngine() {
    std::vector<pid_t> result;
    FILE* f = popen("pgrep -x agentredactor", "r");
    if (!f) return result;
    char buf[1024];
    while (std::fgets(buf, sizeof(buf), f)) {
        char* p = buf;
        while (*p) {
            char* end = nullptr;
            long v = std::strtol(p, &end, 10);
            if (end == p) break;
            result.push_back(static_cast<pid_t>(v));
            p = end;
        }
    }
    pclose(f);
    return result;
}

// Executable path of a running process (libproc resolves it for processes
// owned by the same user; empty when not resolvable).
std::optional<fs::path> ExePathOf(pid_t pid) {
    char buf[PROC_PIDPATHINFO_MAXSIZE] = {};
    if (proc_pidpath(pid, buf, sizeof(buf)) <= 0) return std::nullopt;
    std::error_code ec;
    fs::path path(buf);
    fs::path canonical = fs::weakly_canonical(path, ec);
    return ec ? path : canonical;
}

// kill(pid, 0) still succeeds on a zombie whose parent has not reaped it, so
// a process that already exited could look alive for seconds. Ask libproc
// for the BSD process state; when it cannot say, fall back to kill(pid, 0).
bool IsAlive(pid_t pid) {
    if (::kill(pid, 0) != 0) return false;
    struct proc_bsdinfo info;
    if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info)) != sizeof(info)) {
        return true;
    }
    constexpr int kProcessStateZombie = 5; // SZOMB (<sys/proc.h>)
    return info.pbi_status != kProcessStateZombie;
}

void StopOtherInstances() {
    const pid_t self = getpid();
    const auto selfExe = ExePathOf(self);
    std::vector<pid_t> targets;
    std::vector<std::pair<pid_t, std::string>> skipped;
    for (pid_t pid : PidsOfEngine()) {
        if (pid == self || pid <= 1) continue;
        const auto exe = ExePathOf(pid);
        // Only stop the engine from THIS installation: the same executable
        // file we are running from. A same-named binary from a dev tree or
        // another copy of the app is left alone.
        if (selfExe && exe && *exe == *selfExe) {
            targets.push_back(pid);
        } else {
            skipped.emplace_back(pid, exe ? exe->string() : "unknown executable");
        }
    }
    for (const auto& [pid, exe] : skipped) {
        std::fprintf(stderr,
            "Skipping pid %d (%s): it is not this Agent Redactor installation.\n"
            "Stop it manually if it should be removed.\n",
            pid, exe.c_str());
    }
    if (targets.empty()) return;

    std::fprintf(stderr, "Stopping running Agent Redactor processes...\n");
    for (pid_t pid : targets) ::kill(pid, SIGTERM);

    // Give them a moment to shut down gracefully.
    for (int i = 0; i < 20; ++i) {
        bool anyAlive = false;
        for (pid_t pid : targets) {
            if (IsAlive(pid)) anyAlive = true;
        }
        if (!anyAlive) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    for (pid_t pid : targets) {
        if (IsAlive(pid)) ::kill(pid, SIGKILL);
    }
}

void RemoveAll(const fs::path& p) {
    std::error_code ec;
    if (fs::remove_all(p, ec) > 0 && !ec) std::fprintf(stderr, "Removed: %s\n", p.string().c_str());
}

} // namespace

int RunUninstaller(const std::vector<std::wstring>& args) {
    bool force = false;
    for (const auto& a : args) {
        if (a == L"--yes" || a == L"-y") force = true;
    }

    if (!force && !AskConfirm()) {
        std::fputs("Uninstall cancelled.\n", stderr);
        return 1;
    }

    StopOtherInstances();

    // User data (settings, logs, sessions, machine.key). GetAppDataPath covers
    // ~/Library/Application Support/AgentRedactor and the
    // AGENTREDACTOR_CONFIG_DIR override; downloaded model weights live in
    // GetFallbackModelDir() (nested inside the same folder on macOS, removed
    // twice harmlessly).
    RemoveAll(Utils::GetAppDataPath());
    RemoveAll(ModelDownloader::GetFallbackModelDir());
    CliNativeAuth::DeleteProtectionSecret();

    std::fputs("Agent Redactor has been uninstalled.\n", stderr);
    return 0;
}

} // namespace AgentRedactor
