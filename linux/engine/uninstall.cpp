#include "uninstall.h"

#include "utils.h"

#include <cerrno>
#include <csignal>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <signal.h>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace AgentRedactor {

namespace {

// Keep in sync with linux/gui/desktop_integration.cpp.
constexpr int kIconSizes[] = {16, 32, 48, 64, 128, 256, 512};

fs::path HomeDir() {
    if (const char* home = std::getenv("HOME"); home && *home) {
        return fs::path(home);
    }
    return fs::path(".");
}

std::string GetEnvUtf8(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
}

std::optional<fs::path> AppImagePath() {
    std::string p = GetEnvUtf8("APPIMAGE");
    if (!p.empty()) return fs::path(p);
    return std::nullopt;
}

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

std::vector<pid_t> PidsOf(const char* name) {
    std::vector<pid_t> result;
    std::string cmd = "pidof -x ";
    cmd += name;
    FILE* f = popen(cmd.c_str(), "r");
    if (!f) return result;
    char buf[1024];
    if (std::fgets(buf, sizeof(buf), f)) {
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

std::optional<fs::path> ReadExeLink(pid_t pid) {
    std::error_code ec;
    fs::path target = fs::read_symlink(fs::path("/proc") / std::to_string(pid) / "exe", ec);
    if (ec) return std::nullopt;
    return target;
}

// For an exe path inside an AppImage FUSE mount (e.g.
// /tmp/.mount_AgentRkcfEpJ/usr/bin/agentredactor) returns the mount root -
// the /.mount_* directory itself.
std::optional<fs::path> AppImageMountRoot(const fs::path& exe) {
    fs::path root = exe.root_path();
    const fs::path rel = exe.relative_path();
    for (const auto& part : rel) {
        root /= part;
        const std::string name = part.string();
        if (name.rfind(".mount_", 0) == 0) return root;
    }
    return std::nullopt;
}

// Basename of the file a process's AppImage FUSE mount was created from, as
// recorded in its mountinfo (this runtime reports the basename only, e.g.
// "AgentRedactor.AppImage"). Empty when `root` is not a fuse mount.
std::optional<std::string> MountSourceBasenameFor(pid_t pid, const fs::path& root) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/mountinfo");
    if (!in) return std::nullopt;
    const std::string rootStr = root.string();
    std::string line;
    while (std::getline(in, line)) {
        const auto sep = line.find(" - ");
        if (sep == std::string::npos) continue;
        std::istringstream left(line.substr(0, sep));
        std::vector<std::string> fields;
        for (std::string field; left >> field;) fields.push_back(field);
        // fields: id parent major:minor root mount_point options...
        if (fields.size() < 5 || fields[4] != rootStr) continue;
        std::istringstream right(line.substr(sep + 3));
        std::string fstype, source;
        right >> fstype >> source;
        if (fstype.rfind("fuse.", 0) != 0) return std::nullopt;
        return source;
    }
    return std::nullopt;
}

// True when the process holds an fd open on /dev/fuse - i.e. it is a FUSE
// daemon (an AppImage runtime). Killing a daemon tears its mount down under
// every process still running from it (the uninstaller itself runs from such
// a mount), so daemons are never signaled.
bool HoldsFuseDevice(pid_t pid) {
    const fs::path fdDir = fs::path("/proc") / std::to_string(pid) / "fd";
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(fdDir, ec)) {
        const auto target = fs::read_symlink(entry.path(), ec);
        if (!ec && target == "/dev/fuse") return true;
    }
    return false;
}

// True when the process belongs to THIS installation: either its executable
// is the same file we are running from (dev tree, extracted appdir) or it
// runs from an AppImage FUSE mount of a file with the same basename as ours.
// Per-invocation mounts make exe paths unique to each run, and this runtime
// reports only the basename as the mount source, so the basename is the
// strongest identity available; a same-named copy from another directory can
// still match, but its daemon is never touched and its files are intact.
// Foreign installs and unrelated processes are otherwise never matched.
bool IsSameInstallation(pid_t pid, const fs::path& selfExe, const std::optional<fs::path>& appImage) {
    const auto exe = ReadExeLink(pid);
    if (!exe) return false;
    if (*exe == selfExe) return true;
    if (!appImage) return false;
    const auto root = AppImageMountRoot(*exe);
    if (!root) return false;
    const auto source = MountSourceBasenameFor(pid, *root);
    return source && *source == appImage->filename().string();
}

// kill(pid, 0) still succeeds on a zombie whose parent has not reaped it, so
// a process that already exited could look alive for seconds. Consult
// /proc/<pid>/stat for the real state; without /proc fall back to kill(pid, 0).
bool IsAlive(pid_t pid) {
    if (::kill(pid, 0) != 0) return false;
    std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
    if (!in) return true;
    const std::string stat((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto close = stat.rfind(')');
    if (close == std::string::npos || close + 2 >= stat.size()) return true;
    return stat[close + 2] != 'Z';
}

void StopOtherInstances() {
    const pid_t self = getpid();
    const auto selfExe = ReadExeLink(self);
    const auto appImage = AppImagePath();

    std::vector<pid_t> targets;
    std::vector<std::pair<pid_t, std::string>> skipped;
    // The GUI runs as process name "agentredactor-gui" (the wrapper exec's
    // agentredactor-gui.real with that argv[0]); the engine/CLI is
    // "agentredactor". pidof matches comm or the full argv[0].
    for (const char* name : {"agentredactor-gui", "agentredactor-gui.real", "agentredactor"}) {
        for (pid_t pid : PidsOf(name)) {
            if (pid == self || pid <= 1) continue;
            if (std::find(targets.begin(), targets.end(), pid) != targets.end()) continue;
            if (HoldsFuseDevice(pid)) {
                // An AppImage runtime (FUSE daemon). Never signal it: its
                // death unmounts the squashfs under every process running
                // from it - including the uninstaller itself (SIGBUS).
                skipped.emplace_back(pid, "AppImage runtime (FUSE daemon)");
                continue;
            }
            if (selfExe && IsSameInstallation(pid, *selfExe, appImage)) {
                targets.push_back(pid);
            } else {
                const auto exe = ReadExeLink(pid);
                skipped.emplace_back(pid, exe ? exe->string() : "unknown executable");
            }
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

void RemoveFile(const fs::path& p) {
    std::error_code ec;
    // The error_code overload treats a missing file as success (returns false,
    // ec clear), so check the return value to avoid printing bogus removals.
    if (fs::remove(p, ec) && !ec) std::fprintf(stderr, "Removed: %s\n", p.string().c_str());
}

void RemoveAll(const fs::path& p) {
    std::error_code ec;
    if (fs::remove_all(p, ec) > 0 && !ec) std::fprintf(stderr, "Removed: %s\n", p.string().c_str());
}

std::string Md5OfUri(const std::string& uri) {
    std::string cmd = "printf '%s' \"";
    // Simple escaping for shell double quotes: only backslash and double quote are special.
    for (char c : uri) {
        if (c == '\\' || c == '"' || c == '$' || c == '`') cmd += '\\';
        cmd += c;
    }
    cmd += "\" | md5sum | cut -d' ' -f1";
    FILE* f = popen(cmd.c_str(), "r");
    if (!f) return {};
    char buf[64] = {};
    if (std::fgets(buf, sizeof(buf), f)) {
        std::string s(buf);
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        pclose(f);
        return s;
    }
    pclose(f);
    return {};
}

void RemoveSystemdUnit() {
    // install.sh (headless) registers the engine as a systemd user service;
    // tear it down too - otherwise a unit pointing at the deleted AppImage
    // would restart a missing binary on every boot. Best-effort throughout:
    // systems without systemd simply no-op here.
    std::error_code ec;
    const fs::path unit = HomeDir() / ".config" / "systemd" / "user" / "agentredactor.service";
    if (!fs::exists(unit, ec)) return;
    std::fprintf(stderr, "Removing systemd user service...\n");
    std::system("systemctl --user disable --now agentredactor.service >/dev/null 2>&1");
    RemoveFile(unit);
    std::system("systemctl --user daemon-reload >/dev/null 2>&1");
}

void RemoveThumbnails(const fs::path& appImage) {    std::string uri = "file://" + appImage.string();
    std::string md5 = Md5OfUri(uri);
    if (md5.empty()) return;
    const fs::path cache = HomeDir() / ".cache" / "thumbnails";
    RemoveFile(cache / "normal" / (md5 + ".png"));
    RemoveFile(cache / "large" / (md5 + ".png"));
}

void ScheduleSelfDelete(const fs::path& appImage) {
    // The AppImage is the running executable. Linux allows unlinking it now;
    // the inode is kept alive until the process exits, then the space is freed.
    std::error_code ec;
    fs::remove(appImage, ec);
    if (!ec) {
        std::fprintf(stderr, "Removed AppImage: %s\n", appImage.string().c_str());
        // If the containing directory is now empty (e.g. ~/Applications was created just for us),
        // remove it too.
        fs::path dir = appImage.parent_path();
        if (fs::is_directory(dir, ec)) {
            fs::directory_iterator end;
            fs::directory_iterator it(dir, ec);
            if (!ec && it == end) {
                fs::remove(dir, ec);
            }
        }
        return;
    }

    // Fallback: spawn a tiny detached shell that waits for this process to exit
    // and then deletes the AppImage.
    std::fprintf(stderr, "Could not remove AppImage immediately (%s); scheduling deletion on exit...\n",
        ec.message().c_str());
    std::string quoted;
    for (char c : appImage.string()) {
        if (c == '\\' || c == '"' || c == '$' || c == '`') quoted += '\\';
        quoted += c;
    }
    std::string script = "(sleep 2; rm -f \"" + quoted + "\") >/dev/null 2>&1 &";
    if (std::system(script.c_str()) < 0) {
        std::fprintf(stderr, "Warning: failed to schedule AppImage deletion\n");
    }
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
    RemoveSystemdUnit();

    const fs::path home = HomeDir();
    const auto appImage = AppImagePath();

    // Desktop integration.
    RemoveFile(home / ".local" / "share" / "applications" / "agentredactor.desktop");
    RemoveFile(home / ".config" / "autostart" / "agentredactor.desktop");
    RemoveFile(home / ".local" / "bin" / "agentredactor");

    // Engine stdout log from installs that started the engine directly
    // (no systemd user session).
    RemoveAll(home / ".local" / "state" / "agentredactor");

    // Icons.
    for (int size : kIconSizes) {
        fs::path iconDir = home / ".local" / "share" / "icons" / "hicolor" /
                           (std::to_string(size) + "x" + std::to_string(size)) / "apps";
        RemoveFile(iconDir / "agentredactor.png");
    }

    // User data (settings, logs, sessions). GetAppDataPath covers the XDG and
    // AGENTREDACTOR_CONFIG_DIR locations; the app never writes to
    // ~/.config/AgentRedactor.
    RemoveAll(Utils::GetAppDataPath());
    RemoveAll(home / ".local" / "share" / "agentredactor");

    // Thumbnail cache (only meaningful when running from an AppImage).
    if (appImage) RemoveThumbnails(*appImage);

    // Finally, the AppImage itself.
    if (appImage) {
        ScheduleSelfDelete(*appImage);
    } else {
        std::fputs("Not running from an AppImage; skipping AppImage file deletion.\n", stderr);
    }

    std::fputs("Agent Redactor has been uninstalled.\n", stderr);
    return 0;
}

} // namespace AgentRedactor
