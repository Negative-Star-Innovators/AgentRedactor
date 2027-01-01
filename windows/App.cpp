#include "rule_core.h"
#include "pch.h"
#include "App.h"
#include "MainWindow.h"
#include "AppState.h"
#include "localization.h"
#include "settings_manager.h"
#include "utils.h"
#include "constants.h"
#include <shellapi.h>
#include <shobjidl.h>
#include <Microsoft.UI.Xaml.Window.h>
#include <cstdio>
#include <fstream>
#include <filesystem>
#include <cwchar>
#include <vector>
#include <chrono>

using namespace winrt;
using namespace Microsoft::UI::Xaml;

static void DbgLog(const wchar_t* msg)
{
    // Under %APPDATA%\AgentRedactor (writable on every install — the MSIX
    // install dir is read-only, so the old exe-dir debug.log silently did not
    // exist for packaged builds and crash details were lost).
    std::error_code ec;
    auto logDir = ::AgentRedactor::Utils::GetAppDataPath();
    std::filesystem::create_directories(logDir, ec);
    auto logPath = logDir / L"debug.log";
    std::wofstream f(logPath, std::ios::app);
    if (f) f << msg << L"\n";
}

namespace winrt::AgentRedactor::implementation
{
    App::App()
    {
        InitializeComponent();

        UnhandledException([](auto&&, UnhandledExceptionEventArgs const& e) {
            DbgLog(L"!!! XAML UnhandledException !!!");
            auto msg = e.Message();
            DbgLog(msg.c_str());
            e.Handled(true);
        });
    }

    void App::OnLaunched(LaunchActivatedEventArgs const&)
    {
        DbgLog(L"App: OnLaunched");
        bool trayOnly = false;
        if (auto cmd = GetCommandLineW()) {
            if (wcsstr(cmd, L"--tray-only") != nullptr) {
                trayOnly = true;
                DbgLog(L"App: tray-only launch");
            }
        }
        // Re-apply the language override immediately before any XAML is parsed;
        // the ResourceContext used by WinUI 3 XAML may differ from the one used
        // earlier in AppState::Initialize.
        ::AgentRedactor::InitializeLocalization();

        // When the blocking first-run model download is pending the window
        // must appear even for a --tray-only launch: the modal download dialog
        // hosts on it and the app cannot serve traffic until it completes.
        bool modelDownloadBlocking = false;
        if (auto appState = ::AgentRedactor::AppState::Instance()) {
            modelDownloadBlocking = appState->IsModelDownloadRequired();
        }

        window = make<MainWindow>();
        DbgLog(L"App: MainWindow created");
        if (!trayOnly || modelDownloadBlocking) {
            window.Activate();
            DbgLog(L"App: window activated");
        }

        if (::AgentRedactor::AppState::Instance()) {
            try {
                auto windowNative = window.try_as<::IWindowNative>();
                if (windowNative) {
                    HWND hwnd = nullptr;
                    windowNative->get_WindowHandle(&hwnd);
                    DbgLog(L"App: SetMainWindow hwnd");
                    auto appState = ::AgentRedactor::AppState::Instance();
                    appState->SetMainWindow(hwnd);
                    window.DispatcherQueue().TryEnqueue(Microsoft::UI::Dispatching::DispatcherQueuePriority::Low, [this, appState, hwnd]() {
                        appState->InitializeTray(hwnd);
                        if (appState->TrayAvailable()) return;
                        trayRetryTimer_ = window.DispatcherQueue().CreateTimer();
                        trayRetryTimer_.Interval(std::chrono::seconds(1));
                        trayRetryTimer_.IsRepeating(true);
                        trayRetryTimer_.Tick([this, appState, hwnd, attempts = 0](auto&&, auto&&) mutable {
                            if (appState->TrayAvailable() || attempts >= 5) {
                                trayRetryTimer_.Stop();
                                return;
                            }
                            ++attempts;
                            appState->InitializeTray(hwnd);
                        });
                        trayRetryTimer_.Start();
                    });
                }
            } catch (...) {}
        }
        DbgLog(L"App: OnLaunched done");
    }
}

LONG WINAPI MyExceptionFilter(PEXCEPTION_POINTERS info)
{
    DbgLog(L"!!! FATAL SEH EXCEPTION CAUGHT !!!");
    if (info) {
        wchar_t buf[512];
        swprintf_s(buf, L"code: 0x%08X at address: 0x%p",
            info->ExceptionRecord->ExceptionCode,
            info->ExceptionRecord->ExceptionAddress);
        DbgLog(buf);
        HMODULE self = GetModuleHandleW(nullptr);
        swprintf_s(buf, L"module base: 0x%p, offset: 0x%llX",
            self, reinterpret_cast<ULONG_PTR>(info->ExceptionRecord->ExceptionAddress)
                - reinterpret_cast<ULONG_PTR>(self));
        DbgLog(buf);
        if (info->ContextRecord) {
#if defined(_M_X64)
            swprintf_s(buf, L"regs: rax=0x%llX rbx=0x%llX rcx=0x%llX rdx=0x%llX rsp=0x%llX rbp=0x%llX rsi=0x%llX rdi=0x%llX rip=0x%llX",
                info->ContextRecord->Rax, info->ContextRecord->Rbx,
                info->ContextRecord->Rcx, info->ContextRecord->Rdx,
                info->ContextRecord->Rsp, info->ContextRecord->Rbp,
                info->ContextRecord->Rsi, info->ContextRecord->Rdi,
                info->ContextRecord->Rip);
            DbgLog(buf);
#elif defined(_M_ARM64)
            swprintf_s(buf, L"regs: x0=0x%llX fp=0x%llX lr=0x%llX sp=0x%llX pc=0x%llX cpsr=0x%08X",
                info->ContextRecord->X[0], info->ContextRecord->Fp,
                info->ContextRecord->Lr, info->ContextRecord->Sp,
                info->ContextRecord->Pc,
                static_cast<DWORD>(info->ContextRecord->Cpsr));
            DbgLog(buf);
#endif
        }
        {
            const unsigned char* p = static_cast<const unsigned char*>(
                info->ExceptionRecord->ExceptionAddress);
            const unsigned char* q = p - 8;
            wchar_t bytes[128] = {};
            int used = 0;
            for (int i = 0; i < 16 && q; i++) {
                used += swprintf_s(bytes + used, 16, L"%02X ", q[i]);
            }
            DbgLog(bytes);
        }
        void* frames[32] = {};
        USHORT n = CaptureStackBackTrace(0, 32, frames, nullptr);
        for (USHORT i = 0; i < n; i++) {
            HMODULE mod = nullptr;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                static_cast<LPCWSTR>(frames[i]), &mod);
            wchar_t modName[MAX_PATH] = L"?";
            if (mod) GetModuleFileNameW(mod, modName, MAX_PATH);
            swprintf_s(buf, L"  frame %u: 0x%p  %s", i, frames[i], modName);
            DbgLog(buf);
        }
    }
    MessageBoxW(nullptr, ::AgentRedactor::LocString(L"FatalError_Message").c_str(), ::AgentRedactor::LocString(L"FatalError_Caption").c_str(), MB_OK | MB_ICONERROR);
    return EXCEPTION_EXECUTE_HANDLER;
}

// Single-instance hand-off: find the best other AgentRedactorUI top-level
// window and bring it to the foreground, so a duplicate launch (or an
// update-restart racing a user relaunch) lands the user on the live app
// instead of exiting silently — the pre-fix silent exit read as a crash.
// Matched by exe name (not the window title, which is localized). A WinUI 3
// process owns several top-level windows (the main window plus hidden helper
// windows), so candidates are scored: tool windows are ignored, visible
// windows beat hidden ones, and the largest window wins — a bare first-match
// can activate a zero-size helper and look like a no-op.
bool TryActivateRunningInstance()
{
    struct Candidate { HWND hwnd; bool visible; long long area; };
    std::vector<Candidate> candidates;
    struct EnumCtx { DWORD selfPid; std::vector<Candidate>* out; };
    EnumCtx ctx{ GetCurrentProcessId(), &candidates };
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<EnumCtx*>(lp);
        if (GetWindowLongW(hwnd, GWL_STYLE) & WS_CHILD) return TRUE;
        // Helper/tool windows (XAML input, composition) are never the target.
        if (GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0 || pid == c->selfPid) return TRUE;
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!proc) return TRUE;
        wchar_t path[MAX_PATH] = {};
        DWORD len = MAX_PATH;
        bool match = false;
        if (QueryFullProcessImageNameW(proc, 0, path, &len)) {
            match = ::AgentRedactor::Utils::ToLower(
                std::filesystem::path(path).filename().wstring()) == L"agentredactorui.exe";
        }
        CloseHandle(proc);
        if (match) {
            RECT rc = {};
            GetWindowRect(hwnd, &rc);
            const long long area = static_cast<long long>(rc.right - rc.left)
                * static_cast<long long>(rc.bottom - rc.top);
            c->out->push_back({ hwnd, IsWindowVisible(hwnd) != FALSE, area });
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    if (candidates.empty()) return false;

    // Prefer visible over hidden; then largest area.
    size_t bestIdx = 0;
    for (size_t i = 1; i < candidates.size(); ++i) {
        const auto& cand = candidates[i];
        const auto& best = candidates[bestIdx];
        if (cand.visible != best.visible ? cand.visible : cand.area > best.area) bestIdx = i;
    }
    HWND best = candidates[bestIdx].hwnd;
    if (!best) return false;

    if (IsIconic(best)) ShowWindow(best, SW_RESTORE);
    ShowWindow(best, SW_SHOW);
    // SetForegroundWindow fails for background processes; borrow the
    // foreground thread's input queue to take focus politely.
    HWND fg = GetForegroundWindow();
    DWORD fgThread = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgThread);
    const DWORD myThread = GetCurrentThreadId();
    if (fgThread && fgThread != myThread) AttachThreadInput(myThread, fgThread, TRUE);
    SetForegroundWindow(best);
    if (fgThread && fgThread != myThread) AttachThreadInput(myThread, fgThread, FALSE);
    return true;
}

// Called on every "another instance holds the mutex" path. Prefers the
// window hand-off; only when no window exists at all does it tell the user
// (the previous behavior — a bare return 1 — left no trace in the UI).
void HandOffOrNotify()
{
    if (TryActivateRunningInstance()) return;
    MessageBoxW(nullptr,
        L"Agent Redactor is already running, but its window could not be shown.\n"
        L"Check the system tray notification area or Task Manager.",
        L"Agent Redactor", MB_OK | MB_ICONINFORMATION);
}

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR lpCmdLine, int)
{
    SetUnhandledExceptionFilter(MyExceptionFilter);

    // Headless test hook (both channels): load + migrate + save the settings
    // for the resolved config dir (AGENTREDACTOR_CONFIG_DIR honored), print a
    // machine-readable result, and exit. Deliberately runs before ANY other
    // init — no logging, no mutex, no WinUI/apartment — so pytest can drive
    // settings-migration tests without a GUI session.
    if (lpCmdLine && wcsstr(lpCmdLine, L"--selftest-migrate-settings") != nullptr) {
        try {
            ::AgentRedactor::SettingsManager settings({});
            printf("SETTINGS_MIGRATION_OK\n");
            return 0;
        } catch (const std::exception& e) {
            printf("SETTINGS_MIGRATION_FAIL %s\n", e.what());
            return 1;
        } catch (...) {
            printf("SETTINGS_MIGRATION_FAIL unknown error\n");
            return 1;
        }
    }

    if (lpCmdLine && wcsstr(lpCmdLine, L"--selftest-rules") != nullptr) {
        const bool ok = ::AgentRedactor::RunRuleSelfTest();
        printf(ok ? "RULE_SELFTEST_OK\n" : "RULE_SELFTEST_FAIL\n");
        return ok ? 0 : 1;
    }

    if (lpCmdLine && wcsstr(lpCmdLine, L"--selftest-locked-settings") != nullptr) {
        const bool ok = ::AgentRedactor::RunLockedSettingsSelfTest();
        printf(ok ? "LOCKED_SETTINGS_OK\n" : "LOCKED_SETTINGS_FAIL\n");
        return ok ? 0 : 1;
    }

    {
        // Keep the previous run's crash details: rotate debug.log ->
        // debug.prev.log instead of deleting it (the "Fatal error" dialog
        // points at debug.log, so wiping it on startup hid the crash). The
        // log lives under %APPDATA%\AgentRedactor (writable even for
        // packaged MSIX installs).
        std::error_code ec;
        auto logDir = ::AgentRedactor::Utils::GetAppDataPath();
        std::filesystem::create_directories(logDir, ec);
        std::filesystem::rename(logDir / L"debug.log", logDir / L"debug.prev.log", ec);
    }
    // Log the command line early to diagnose Velopack lifecycle/restart args.
    if (lpCmdLine) {
        std::wstring cmdLineLog = L"wWinMain: started, cmdLine=";
        cmdLineLog += lpCmdLine;
        DbgLog(cmdLineLog.c_str());
    } else {
        DbgLog(L"wWinMain: started, cmdLine=(null)");
    }

    // Velopack invokes the app with lifecycle hooks for install/updated/obsolete/
    // uninstall. Only install/obsolete/uninstall are silent one-shot hooks; the
    // "updated" hook means Update.exe just restarted the app after an upgrade,
    // so we must continue normal startup (the single-instance mutex logic below
    // handles any race with the previous process).
    if (lpCmdLine &&
        (wcsstr(lpCmdLine, L"--veloapp-install") != nullptr ||
         wcsstr(lpCmdLine, L"--veloapp-obsolete") != nullptr ||
         wcsstr(lpCmdLine, L"--veloapp-uninstall") != nullptr)) {
        DbgLog(L"wWinMain: Velopack lifecycle hook, exiting");
        return 0;
    }

    // Velopack restart marker: Update.exe relaunches the app after applying an
    // update. The old process may still be releasing its single-instance mutex,
    // so a restart instance waits for that mutex instead of exiting immediately.
    const bool isVelopackRestart = lpCmdLine && wcsstr(lpCmdLine, L"--agentredactor-restarted") != nullptr;

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"AgentRedactor_WinUI3_Mutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (isVelopackRestart && hMutex) {
            DbgLog(L"wWinMain: restart detected; waiting for previous instance to release mutex");
            // The previous instance can legitimately take minutes to exit
            // (engine teardown with the model loaded); 30 s gave up far too
            // early and the silent timeout exit read as a post-update crash.
            constexpr DWORD kRestartMutexTimeoutMs = 120000;
            DWORD wait = WaitForSingleObject(hMutex, kRestartMutexTimeoutMs);
            if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED_0) {
                ReleaseMutex(hMutex);
                CloseHandle(hMutex);
                // Re-create the mutex for this instance now that the previous
                // process has exited.
                hMutex = CreateMutexW(nullptr, TRUE, L"AgentRedactor_WinUI3_Mutex");
                if (GetLastError() != ERROR_ALREADY_EXISTS) {
                    DbgLog(L"wWinMain: mutex acquired after restart wait");
                } else {
                    DbgLog(L"wWinMain: another instance appeared during restart wait; handing off");
                    if (hMutex) { ReleaseMutex(hMutex); CloseHandle(hMutex); }
                    HandOffOrNotify();
                    return 1;
                }
            } else {
                DbgLog(L"wWinMain: timed out waiting for previous instance mutex; handing off");
                ReleaseMutex(hMutex);
                CloseHandle(hMutex);
                HandOffOrNotify();
                return 1;
            }
        } else {
            DbgLog(L"wWinMain: already running; handing off");
            if (hMutex) { ReleaseMutex(hMutex); CloseHandle(hMutex); }
            HandOffOrNotify();
            return 1;
        }
    }
    DbgLog(L"wWinMain: mutex ok");

    std::filesystem::path exePath = ::AgentRedactor::Utils::GetExecutablePath();
    SetCurrentDirectoryW(exePath.c_str());
    DbgLog(L"wWinMain: cwd set");

    ::AgentRedactor::Utils::InitializeLogging({}, false);
    DbgLog(L"wWinMain: logging initialized");

    winrt::init_apartment(winrt::apartment_type::single_threaded);
    DbgLog(L"wWinMain: apartment initialized");

    auto appState = std::make_unique<::AgentRedactor::AppState>();
    DbgLog(L"wWinMain: AppState allocated");
    if (!appState->Initialize({})) {
        DbgLog(L"wWinMain: AppState::Initialize FAILED");
        MessageBoxW(nullptr, ::AgentRedactor::LocString(L"InitializeFailed_Message").c_str(), ::AgentRedactor::LocString(L"InitializeFailed_Caption").c_str(), MB_OK | MB_ICONERROR);
        return 1;
    }
    DbgLog(L"wWinMain: AppState initialized OK");
    g_appState = appState.get();

    using winrt::AgentRedactor::implementation::App;
    Application::Start([](auto&&) { make<App>(); });
    DbgLog(L"wWinMain: Application::Start returned");

    appState->Shutdown();
    g_appState = nullptr;
    if (hMutex) { ReleaseMutex(hMutex); CloseHandle(hMutex); }
    DbgLog(L"wWinMain: exiting cleanly");
    return 0;
}
