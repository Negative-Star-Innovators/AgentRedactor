using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using System.Threading;
using FlaUI.Core;
using FlaUI.Core.AutomationElements;
using FlaUI.Core.Conditions;
using FlaUI.Core.Definitions;
using FlaUI.Core.Input;
using FlaUI.Core.Tools;
using FlaUI.Core.WindowsAPI;
using FlaUI.UIA3;

namespace FlaUIHelper
{
    internal static class Program
    {
        private const string ProcessName = "AgentRedactorUI";
        private static readonly TimeSpan ProcessFindTimeout = TimeSpan.FromSeconds(30);
        private static readonly TimeSpan ControlFindTimeout = TimeSpan.FromSeconds(10);
        private static readonly TimeSpan DialogFindTimeout = TimeSpan.FromSeconds(5);

        // Delays are split into a small functional delay (UI stability) plus an
        // optional observation delay that can be re-enabled by setting the
        // FLAUI_OBSERVATION_DELAY_MS environment variable.
        private static readonly int ObservationDelayMs = GetObservationDelayMs();
        private const int ClickDelayMs = 50;
        private const int ToggleDelayMs = 50;
        private const int ListUpdateDelayMs = 50;
        private const int UnfocusDelayMs = 50;
        private const int TypeDelayMs = 50;
        private const int RetryPollIntervalMs = 50;
        private const int WindowPrepareDelayMs = 50;
        private const int WindowVisualStateDelayMs = 50;
        private const int SettleDelayMs = 200;

        private static int GetObservationDelayMs()
        {
            var env = Environment.GetEnvironmentVariable("FLAUI_OBSERVATION_DELAY_MS");
            if (!string.IsNullOrEmpty(env) && int.TryParse(env, out int delay) && delay >= 0)
                return delay;
            return 0;
        }

        [DllImport("user32.dll")]
        private static extern bool SetForegroundWindow(IntPtr hWnd);

        [DllImport("user32.dll")]
        private static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);

        [DllImport("user32.dll")]
        private static extern IntPtr GetForegroundWindow();

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetWindowText(IntPtr hWnd, System.Text.StringBuilder text, int count);

        [DllImport("user32.dll")]
        private static extern IntPtr OpenInputDesktop(uint dwFlags, bool fInherit, uint dwDesiredAccess);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern bool GetUserObjectInformation(IntPtr hObj, int nIndex, System.Text.StringBuilder pvInfo, int nLength, out uint lpnLengthNeeded);

        [DllImport("user32.dll")]
        private static extern bool CloseDesktop(IntPtr hDesktop);

        [DllImport("user32.dll")]
        private static extern bool IsWindow(IntPtr hWnd);

        [DllImport("user32.dll")]
        private static extern bool IsWindowVisible(IntPtr hWnd);

        [DllImport("user32.dll")]
        private static extern bool IsIconic(IntPtr hWnd);

        [DllImport("user32.dll")]
        private static extern bool PostMessage(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);

        [DllImport("user32.dll")]
        private static extern IntPtr SendMessage(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern uint RegisterWindowMessage(string lpString);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern IntPtr FindWindowEx(IntPtr hWndParent, IntPtr hWndChildAfter, string lpszClass, string lpszWindow);

        private delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

        [DllImport("user32.dll")]
        private static extern bool EnumWindows(EnumWindowsProc callback, IntPtr lParam);

        [DllImport("shell32.dll")]
        private static extern int Shell_NotifyIconGetRect(ref NotifyIconIdentifier identifier, out TrayRect iconRect);

        [StructLayout(LayoutKind.Sequential)]
        private struct NotifyIconIdentifier
        {
            public int cbSize;
            public IntPtr hWnd;
            public uint uID;
            public Guid guidItem;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct TrayRect
        {
            public int Left;
            public int Top;
            public int Right;
            public int Bottom;
        }

        [DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

        [DllImport("user32.dll")]
        private static extern bool AttachThreadInput(uint idAttach, uint idAttachTo, bool fAttach);

        [DllImport("user32.dll")]
        private static extern bool BringWindowToTop(IntPtr hWnd);

        [DllImport("kernel32.dll")]
        private static extern uint GetCurrentThreadId();

        [DllImport("user32.dll")]
        private static extern bool OpenClipboard(IntPtr hWndNewOwner);

        [DllImport("user32.dll")]
        private static extern bool CloseClipboard();

        [DllImport("user32.dll")]
        private static extern bool EmptyClipboard();

        [DllImport("user32.dll")]
        private static extern IntPtr SetClipboardData(uint uFormat, IntPtr hMem);

        [DllImport("kernel32.dll")]
        private static extern IntPtr GlobalAlloc(uint uFlags, UIntPtr dwBytes);

        [DllImport("kernel32.dll")]
        private static extern IntPtr GlobalLock(IntPtr hMem);

        [DllImport("kernel32.dll")]
        private static extern bool GlobalUnlock(IntPtr hMem);

        private const int SW_RESTORE = 9;
        private const uint WM_CLOSE = 0x0010;
        private const uint CF_UNICODETEXT = 13;
        private const uint GMEM_MOVEABLE = 0x0002;

        private static int Main(string[] args)
        {
            Console.OutputEncoding = new System.Text.UTF8Encoding(false);
            if (args.Length == 0)
            {
                PrintUsage();
                return 1;
            }

            // Persistent mode: one process serves many commands over stdin,
            // so the test suite pays CLR/UIA initialization once instead of
            // per interaction (dominant cost on the emulated ARM64 runner).
            if (args.Length == 1 && args[0] == "--serve")
                return Serve();

            using (var automation = new UIA3Automation())
            {
                return RunCommand(automation, args, capture: false).rc;
            }
        }

        // Reads one command per stdin line until EOF or a `shutdown-helper`
        // command. Each response is framed so the Python client can delimit it:
        //   <<FLAUI {rc}>>
        //   <captured command output>
        //   <<FLAUI-END>>
        private static int Serve()
        {
            Console.InputEncoding = new System.Text.UTF8Encoding(false);
            using (var automation = new UIA3Automation())
            {
                string line;
                while ((line = Console.ReadLine()) != null)
                {
                    line = line.Trim();
                    if (line.Length == 0) continue;
                    var tokens = SplitCommandLine(line);
                    if (tokens.Length == 0) continue;
                    if (string.Equals(tokens[0], "shutdown-helper", StringComparison.OrdinalIgnoreCase))
                        break;
                    var (rc, output) = RunCommand(automation, tokens, capture: true);
                    Console.Out.Write("<<FLAUI " + rc + ">>\n");
                    if (!string.IsNullOrEmpty(output))
                        Console.Out.Write(output);
                    if (output == null || !output.EndsWith("\n"))
                        Console.Out.Write("\n");
                    Console.Out.Write("<<FLAUI-END>>\n");
                    Console.Out.Flush();
                }
            }
            return 0;
        }

        // Tokens are whitespace-separated; a double-quoted segment may contain
        // spaces; \" and \\ are the escape sequences (the Python client
        // quotes every argument).
        private static string[] SplitCommandLine(string line)
        {
            var tokens = new List<string>();
            var current = new System.Text.StringBuilder();
            bool inQuotes = false;
            bool tokenStarted = false;
            for (int i = 0; i < line.Length; i++)
            {
                char c = line[i];
                if (c == '\\' && i + 1 < line.Length && (line[i + 1] == '"' || line[i + 1] == '\\'))
                {
                    current.Append(line[i + 1]);
                    i++;
                    tokenStarted = true;
                }
                else if (c == '"')
                {
                    inQuotes = !inQuotes;
                    tokenStarted = true;
                }
                else if (char.IsWhiteSpace(c) && !inQuotes)
                {
                    if (tokenStarted) { tokens.Add(current.ToString()); current.Clear(); tokenStarted = false; }
                }
                else
                {
                    current.Append(c);
                    tokenStarted = true;
                }
            }
            if (tokenStarted) tokens.Add(current.ToString());
            return tokens.ToArray();
        }

        private static (int rc, string output) RunCommand(UIA3Automation automation, string[] args, bool capture)
        {
            var realOut = Console.Out;
            var realErr = Console.Error;
            System.IO.StringWriter captured = null;
            if (capture)
            {
                captured = new System.IO.StringWriter();
                Console.SetOut(captured);
                Console.SetError(captured);
            }
            int rc;
            try
            {
                rc = Dispatch(automation, args);
            }
            catch (Exception ex)
            {
                Console.Error.WriteLine("ERROR: " + ex);
                rc = 1;
            }
            finally
            {
                if (capture)
                {
                    Console.Out.Flush();
                    Console.SetOut(realOut);
                    Console.SetError(realErr);
                }
            }
            return (rc, capture ? captured.ToString() : null);
        }

        private static int Dispatch(UIA3Automation automation, string[] args)
        {
            {
                {
                    string command = args[0].ToLowerInvariant();
                    switch (command)
                    {
                        case "click":
                            return Click(automation, args);
                        case "get-text":
                            return GetTextValue(automation, args);
                        case "get-bounds":
                            return GetBounds(automation, args);
                        case "select-package":
                            return SelectPackageById(automation, args);
                        case "select-combo":
                            return SelectComboItem(automation, args);
                        case "set-text":
                            return SetText(automation, args);
                        case "add-keyword":
                            return AddKeyword(automation, args);
                        case "get-keywords":
                            return GetKeywords(automation);
                        case "delete-keyword":
                            return DeleteKeyword(automation, args);
                        case "toggle-keyword":
                            return ToggleKeyword(automation, args);
                        case "set-keyword-case":
                            return SetKeywordCase(automation, args);
                        case "set-keyword-text":
                            return SetKeywordText(automation, args);
                        case "add-regex":
                            return AddRegex(automation, args);
                        case "get-regexes":
                            return GetRegexes(automation);
                        case "delete-regex":
                            return DeleteRegex(automation, args);
                        case "toggle-regex":
                            return ToggleRegex(automation, args);
                        case "set-regex-text":
                            return SetRegexText(automation, args);
                        case "set-forward-url":
                            return SetForwardUrl(automation, args);
                        case "set-api-key":
                            return SetApiKey(automation, args);
                        case "set-port":
                            return SetPort(automation, args);
                        case "save-profile":
                            return SaveProfile(automation);
                        case "set-enable-logging":
                            return SetEnableLogging(automation, args);
                        case "set-show-sensitive":
                            return SetShowSensitive(automation, args);
                        case "get-is-enabled":
                            return GetIsEnabled(automation, args);
                        case "add-profile":
                            return AddProfile(automation, args);
                        case "set-profile-alias":
                            return SetProfileAlias(automation, args);
                        case "select-profile":
                            return SelectProfile(automation, args);
                        case "get-profiles":
                            return GetProfiles(automation);
                        case "remove-profile":
                            return RemoveProfile(automation, args);
                        case "clear-statistics":
                            return ClearStatistics(automation);
                        case "clear-session-redactions":
                            return ClearSessionRedactions(automation);
                        case "clear-logs":
                            return ClearLogs(automation);
                        case "set-pii-type":
                            return SetPiiType(automation, args);
                        case "get-pii-type-state":
                            return GetPiiTypeState(automation, args);
                        case "get-pii-master-state":
                            return GetPiiMasterState(automation);
                        case "set-pii-master":
                            return SetPiiMaster(automation, args);
                        case "get-statistics":
                            return GetStatistics(automation);
                        case "get-session-redactions":
                            return GetSessionRedactions(automation);
                        case "get-proxy-status":
                            return GetProxyStatus(automation);
                        case "get-profile-details":
                            return GetProfileDetails(automation);
                        case "get-api-key-visibility":
                            return GetApiKeyVisibility(automation);
                        case "toggle-show-api-key":
                            return ToggleShowApiKey(automation);
                        case "get-require-password-state":
                            return GetRequirePasswordState(automation);
                        case "toggle-require-password":
                            return ToggleRequirePassword(automation);
                        case "get-content-dialog-text":
                            return GetContentDialogText(automation);
                        case "dismiss-content-dialog":
                            return DismissContentDialog(automation);
                        case "close-to-tray":
                            return CloseToTray(automation);
                        case "restore-taskbar":
                            return RestoreTaskbar();
                        case "assert-tray-icon":
                            return AssertTrayIcon();
                        case "click-tray-icon":
                            return ClickTrayIcon(automation);
                        case "quit":
                            return Quit();
                        default:
                            PrintUsage();
                            return 1;
                    }
                }
            }
        }

        private static void PrintUsage()
        {
            Console.WriteLine("Usage:");
            Console.WriteLine("  FlaUIHelper.exe add-keyword --text <keyword> [--case-sensitive true|false]");
            Console.WriteLine("  FlaUIHelper.exe get-keywords");
            Console.WriteLine("  FlaUIHelper.exe delete-keyword --text <keyword>");
            Console.WriteLine("  FlaUIHelper.exe toggle-keyword --text <keyword>");
            Console.WriteLine("  FlaUIHelper.exe set-keyword-case --text <keyword> --case-sensitive true|false");
            Console.WriteLine("  FlaUIHelper.exe set-keyword-text --old <keyword> --new <keyword>");
            Console.WriteLine("  FlaUIHelper.exe add-regex --pattern <regex>");
            Console.WriteLine("  FlaUIHelper.exe get-regexes");
            Console.WriteLine("  FlaUIHelper.exe delete-regex --text <regex>");
            Console.WriteLine("  FlaUIHelper.exe toggle-regex --text <regex>");
            Console.WriteLine("  FlaUIHelper.exe set-regex-text --old <regex> --new <regex>");
            Console.WriteLine("  FlaUIHelper.exe set-forward-url --url <url>");
            Console.WriteLine("  FlaUIHelper.exe set-api-key --key <key>");
            Console.WriteLine("  FlaUIHelper.exe set-port --port <port>");
            Console.WriteLine("  FlaUIHelper.exe save-profile");
            Console.WriteLine("  FlaUIHelper.exe set-enable-logging --enabled true|false");
            Console.WriteLine("  FlaUIHelper.exe set-show-sensitive --enabled true|false");
            Console.WriteLine("  FlaUIHelper.exe get-is-enabled --id <AutomationId>");
            Console.WriteLine("  FlaUIHelper.exe add-profile --alias <alias>");
            Console.WriteLine("  FlaUIHelper.exe select-profile --alias <alias>");
            Console.WriteLine("  FlaUIHelper.exe get-profiles");
            Console.WriteLine("  FlaUIHelper.exe remove-profile --alias <alias>");
            Console.WriteLine("  FlaUIHelper.exe clear-statistics");
            Console.WriteLine("  FlaUIHelper.exe clear-session-redactions");
            Console.WriteLine("  FlaUIHelper.exe clear-logs");
            Console.WriteLine("  FlaUIHelper.exe set-pii-type --type <type> --enabled true|false");
            Console.WriteLine("  FlaUIHelper.exe get-pii-type-state --type <type>");
            Console.WriteLine("  FlaUIHelper.exe get-pii-master-state");
            Console.WriteLine("  FlaUIHelper.exe set-pii-master --enabled true|false");
            Console.WriteLine("  FlaUIHelper.exe get-statistics");
            Console.WriteLine("  FlaUIHelper.exe get-session-redactions");
            Console.WriteLine("  FlaUIHelper.exe get-proxy-status");
            Console.WriteLine("  FlaUIHelper.exe get-profile-details");
            Console.WriteLine("  FlaUIHelper.exe get-api-key-visibility");
            Console.WriteLine("  FlaUIHelper.exe toggle-show-api-key");
            Console.WriteLine("  FlaUIHelper.exe get-require-password-state");
            Console.WriteLine("  FlaUIHelper.exe toggle-require-password");
            Console.WriteLine("  FlaUIHelper.exe get-content-dialog-text");
            Console.WriteLine("  FlaUIHelper.exe dismiss-content-dialog");
            Console.WriteLine("  FlaUIHelper.exe close-to-tray");
            Console.WriteLine("  FlaUIHelper.exe restore-taskbar");
            Console.WriteLine("  FlaUIHelper.exe assert-tray-icon");
            Console.WriteLine("  FlaUIHelper.exe click-tray-icon");
            Console.WriteLine("  FlaUIHelper.exe quit");
        }

        private static void InvokeElement(AutomationElement element)
        {
            if (element == null) throw new ArgumentNullException(nameof(element));

            BringIntoView(element);
            WaitForEnabled(element, TimeSpan.FromSeconds(2));

            Exception lastException = null;

            if (element.Patterns.Invoke.IsSupported)
            {
                try
                {
                    Retry.WhileException(
                        () => element.Patterns.Invoke.Pattern.Invoke(),
                        TimeSpan.FromSeconds(2),
                        TimeSpan.FromMilliseconds(RetryPollIntervalMs));
                    Thread.Sleep(ClickDelayMs + ObservationDelayMs);
                    return;
                }
                catch (Exception ex)
                {
                    lastException = ex;
                }
            }

            if (element.Patterns.Toggle.IsSupported)
            {
                try
                {
                    Retry.WhileException(
                        () => element.Patterns.Toggle.Pattern.Toggle(),
                        TimeSpan.FromSeconds(2),
                        TimeSpan.FromMilliseconds(RetryPollIntervalMs));
                    Thread.Sleep(ToggleDelayMs + ObservationDelayMs);
                    return;
                }
                catch (Exception ex)
                {
                    lastException = ex;
                }
            }

            // Fallback to a real click, retrying after scrolling into view if needed.
            try
            {
                element.Click();
                Thread.Sleep(ClickDelayMs + ObservationDelayMs);
                return;
            }
            catch { }

            BringIntoView(element);
            Thread.Sleep(100);
            try
            {
                element.Click();
                Thread.Sleep(ClickDelayMs + ObservationDelayMs);
                return;
            }
            catch { }

            // Last resort: focus the element and press Enter/Space, which works even
            // when the element has no clickable point because it is off-screen.
            try
            {
                element.Focus();
                Thread.Sleep(50);
                Keyboard.Press(VirtualKeyShort.RETURN);
                Thread.Sleep(ClickDelayMs + ObservationDelayMs);
                return;
            }
            catch (Exception ex)
            {
                lastException = ex;
            }

            throw new InvalidOperationException(
                $"Unable to invoke element '{element.Name}' ({element.ControlType}).",
                lastException);
        }

        private static void BringIntoView(AutomationElement element)
        {
            if (element == null) return;
            try
            {
                if (element.Patterns.ScrollItem.IsSupported)
                {
                    element.Patterns.ScrollItem.Pattern.ScrollIntoView();
                }
            }
            catch { }
            try
            {
                element.Focus();
            }
            catch { }
        }

        private static void WaitForEnabled(AutomationElement element, TimeSpan timeout)
        {
            Retry.WhileFalse(
                () => element.IsEnabled,
                timeout,
                TimeSpan.FromMilliseconds(RetryPollIntervalMs));
        }

        private static Process FindAgentRedactorProcess()
        {
            var result = Retry.WhileNull(() =>
            {
                return Process.GetProcessesByName(ProcessName).FirstOrDefault();
            }, ProcessFindTimeout, TimeSpan.FromMilliseconds(RetryPollIntervalMs)).Result;

            if (result == null)
            {
                throw new InvalidOperationException("AgentRedactorUI.exe process not found.");
            }
            return result;
        }

        private static Window GetMainWindow(UIA3Automation automation)
        {
            var process = FindAgentRedactorProcess();
            var app = Application.Attach(process.Id);
            var window = Retry.WhileNull(() => app.GetMainWindow(automation), ControlFindTimeout, TimeSpan.FromMilliseconds(RetryPollIntervalMs)).Result;
            if (window == null)
            {
                throw new InvalidOperationException("AgentRedactor main window not found.");
            }
            return window;
        }

        private static bool _autoNavigating = false;

        private static readonly System.Collections.Generic.HashSet<string> SettingsControlIds =
            new System.Collections.Generic.HashSet<string>(System.StringComparer.Ordinal)
            {
                "RequirePasswordCheck", "EnableLoggingCheck", "ShowSensitiveCheck",
                "OpenLogBtn", "OpenFolderBtn", "ClearLogsBtn", "SettingsLanguageCombo",
                "SettingsStartOnBootToggle", "SettingsCheckUpdatesButton",
            };

        private static readonly System.Collections.Generic.HashSet<string> RulesControlIds =
            new System.Collections.Generic.HashSet<string>(System.StringComparer.Ordinal)
            {
                "RulesSubTab_Packages", "NewPackageBtn", "ImportPackageBtn", "ExportPackageBtn",
                "PackageSearchBox", "NewRuleValueBox", "NewRuleNameBox", "AddRuleBtn", "AddRuleToggleBtn",
                "NewRuleCaseCheck", "NewRuleWholeWordCheck", "NewRuleTypeKeyword", "NewRuleTypeRegex",
                "DisabledPackagesGroupHeader", "RenamePackageBtn", "DuplicatePackageBtn", "DeletePackageBtn",
                "AddBuiltinPackagesBtn", "PackageDescriptionBox",
            };

        private static readonly System.Collections.Generic.HashSet<string> AllowlistControlIds =
            new System.Collections.Generic.HashSet<string>(System.StringComparer.Ordinal)
            {
                "AllowlistMasterToggle", "AllowlistNewValueBox", "AllowlistNewNameBox",
                "AllowNewCaseCheck", "AllowNewWholeCheck", "AllowTypeKeyword", "AllowTypeRegex",
                "AllowlistAddBtn", "RulesSubTab_Allowlist",
            };

        private static readonly System.Collections.Generic.HashSet<string> TestRulesControlIds =
            new System.Collections.Generic.HashSet<string>(System.StringComparer.Ordinal)
            {
                "TestInputBox", "TestOutputBox", "TestRunBtn", "TestCopyBtn",
                "TestSummaryText", "TestClearBtn", "TestMode_Rules", "TestMode_Model", "TestMode_All", "TopTab_Test",
            };

        private static bool IsAddRuleFormId(string id)
        {
            return id == "NewRuleValueBox" || id == "NewRuleNameBox" || id == "AddRuleBtn"
                || id == "NewRuleCaseCheck" || id == "NewRuleWholeWordCheck"
                || id == "NewRuleTypeKeyword" || id == "NewRuleTypeRegex";
        }

        private static bool IsHomeOnlyControlId(string id)
        {
            if (RulesControlIds.Contains(id) || AllowlistControlIds.Contains(id) || TestRulesControlIds.Contains(id)) return true;
            if (id.StartsWith("Keyword", System.StringComparison.Ordinal)
                || id.StartsWith("Regex", System.StringComparison.Ordinal)
                || id.StartsWith("RuleValue_", System.StringComparison.Ordinal)
                || id.StartsWith("RuleName_", System.StringComparison.Ordinal)
                || id.StartsWith("RuleEnabled_", System.StringComparison.Ordinal)
                || id.StartsWith("PiiType", System.StringComparison.Ordinal)
                || id.StartsWith("PiiCheckBox", System.StringComparison.Ordinal)) return true;
            if (HomeControlIdsLegacy.Contains(id)) return true;
            return false;
        }

        private static readonly System.Collections.Generic.HashSet<string> HomeControlIdsLegacy =
            new System.Collections.Generic.HashSet<string>(System.StringComparer.Ordinal)
            {
                "ProfileList", "ProfileNameBox", "PortBox", "UrlBox", "ApiKeyBox",
                "SaveProfileBtn", "AddProfileBtn", "RemoveProfileBtn", "UseOpenAISwitch",
                "ConfidenceThresholdBox", "ShowKeyCheck", "ClearStatisticsBtn", "ClearMatchesBtn",
                "StatsBlock", "MatchesList", "PromptTextBox", "PromptSaveBtn", "PromptResetBtn",
                "PromptEnableCheck", "DiscardProxyBtn", "PromptDiscardBtn",
            };

        private static AutomationElement FindByAutomationId(Window window, string id)
        {
            if (!_autoNavigating)
            {
                try
                {
                    _autoNavigating = true;
                    try
                    {
                        if (SettingsControlIds.Contains(id)) TryOpenSettingsPage(window);
                        else if (TestRulesControlIds.Contains(id)) EnsureTestPage(window);
                        else if (IsAddRuleFormId(id)) EnsureAddRuleForm(window);
                        else if (AllowlistControlIds.Contains(id)
                            || id.StartsWith("AllowEnabled_", System.StringComparison.Ordinal)
                            || id.StartsWith("AllowName_", System.StringComparison.Ordinal)
                            || id.StartsWith("AllowValue_", System.StringComparison.Ordinal)) EnsureAllowlistTab(window);
                        else if (id.StartsWith("Keyword", System.StringComparison.Ordinal)
                            || id.StartsWith("Regex", System.StringComparison.Ordinal)
                            || id.StartsWith("RuleIgnoreCase_", System.StringComparison.Ordinal)
                            || id.StartsWith("PkgEnable_", System.StringComparison.Ordinal)
                            || id.StartsWith("PkgRow_", System.StringComparison.Ordinal)
                            || id.StartsWith("PkgMove", System.StringComparison.Ordinal)
                            || RulesControlIds.Contains(id)) EnsureRulesTab(window);
                        else if (id == "UseOpenAISwitch" || id == "ConfidenceThresholdBox"
                            || id.StartsWith("PiiCheckBox", System.StringComparison.Ordinal)
                            || id.StartsWith("PiiType", System.StringComparison.Ordinal)) TrySelectTopTab(window, "TopTab_AIDetection");
                        else if (id == "ClearStatisticsBtn" || id == "ClearMatchesBtn"
                            || id == "StatsBlock" || id == "MatchesList") TrySelectTopTab(window, "TopTab_Activity");
                        else if (id == "ProfileNameBox" || id == "PortBox" || id == "UrlBox" || id == "ApiKeyBox"
                            || id == "SaveProfileBtn" || id == "ShowKeyCheck" || id.StartsWith("Prompt", System.StringComparison.Ordinal))
                            TrySelectTopTab(window, "TopTab_Proxy");
                    }
                    finally
                    {
                        _autoNavigating = false;
                    }
                }
                catch
                {
                    // Best-effort navigation; fall through to normal retry find.
                }
            }
            return FindByAutomationIdRaw(window, id, ControlFindTimeout);
        }

        private static void TrySelectTopTab(Window window, string buttonId)
        {
            var btn = window.FindFirstDescendant(x => x.ByAutomationId(buttonId));
            if (btn == null) return;
            _autoNavigating = true;
            try
            {
                InvokeElement(btn);
                Thread.Sleep(250);
            }
            finally
            {
                _autoNavigating = false;
            }
        }

        private static void EnsureRulesTab(Window window)
        {
            TrySelectTopTab(window, "TopTab_Rules");
            TrySelectRulesSubTab(window, "RulesSubTab_Packages");
        }

        private static void EnsureAllowlistTab(Window window)
        {
            TrySelectTopTab(window, "TopTab_Rules");
            TrySelectRulesSubTab(window, "RulesSubTab_Allowlist");
        }

        private static void EnsureTestPage(Window window)
        {
            TrySelectTopTab(window, "TopTab_Test");
        }

        private static void EnsureAddRuleForm(Window window)
        {
            EnsureRulesTab(window);
            if (window.FindFirstDescendant(x => x.ByAutomationId("NewRuleValueBox")) != null) return;
            var toggle = window.FindFirstDescendant(x => x.ByAutomationId("AddRuleToggleBtn"));
            if (toggle != null)
            {
                InvokeElement(toggle);
                Thread.Sleep(250);
            }
        }

        private static void TrySelectRulesSubTab(Window window, string subBtnId)
        {
            var btn = window.FindFirstDescendant(x => x.ByAutomationId(subBtnId));
            if (btn == null) return;
            InvokeElement(btn);
            Thread.Sleep(200);
        }

        private static void EnsureCustomRulesPackage(Window window)
        {
            EnsureRulesTab(window);
            var row = Retry.WhileNull(
                () => window.FindFirstDescendant(x => x.ByAutomationId("PkgRow_user.custom.default")),
                TimeSpan.FromSeconds(6), TimeSpan.FromMilliseconds(250)).Result;
            if (row != null)
            {
                InvokeElement(row);
                Thread.Sleep(400);
            }
            EnsureAddRuleForm(window);
        }

        private static void TryOpenSettingsPage(Window window)
        {
            TrySelectTopTab(window, "SettingsButton");
            FindByAutomationIdRaw(window, "SettingsLanguageCombo", TimeSpan.FromSeconds(8));
        }

        private static AutomationElement FindByAutomationIdRaw(Window window, string id, TimeSpan timeout)
        {
            return Retry.WhileNull(() =>
                window.FindFirstDescendant(x => x.ByAutomationId(id)),
                timeout, TimeSpan.FromMilliseconds(RetryPollIntervalMs)).Result;
        }

        private static AutomationElement FindByName(Window window, string name)
        {
            return Retry.WhileNull(() =>
                window.FindFirstDescendant(x => x.ByName(name)),
                ControlFindTimeout, TimeSpan.FromMilliseconds(RetryPollIntervalMs)).Result;
        }

        private static bool NoForegroundRequested =>
            Environment.GetEnvironmentVariable("AGENTREDACTOR_GUI_NO_FOREGROUND") == "1";

        private static bool BringToForeground(Window window)
        {
            if (NoForegroundRequested) return false;
            try
            {
                var hwnd = window.Properties.NativeWindowHandle;
                if (hwnd == IntPtr.Zero)
                {
                    return false;
                }
                // SetForegroundWindow is silently refused for a background
                // process while another window (OOBE nag, Search flyout, ...)
                // holds foreground rights. Temporarily attaching our input
                // queue to the foreground window's thread makes the call
                // acceptable to Windows. Verified by polling
                // GetForegroundWindow; returns false if nothing worked.
                var deadline = DateTime.UtcNow + TimeSpan.FromSeconds(2);
                do
                {
                    ShowWindow(hwnd, SW_RESTORE);
                    var fg = GetForegroundWindow();
                    uint curThread = GetCurrentThreadId();
                    uint fgThread = fg != IntPtr.Zero ? GetWindowThreadProcessId(fg, out _) : 0;
                    uint appThread = GetWindowThreadProcessId(hwnd, out _);
                    bool attachedFg = fgThread != 0 && fgThread != curThread && AttachThreadInput(curThread, fgThread, true);
                    bool attachedApp = appThread != 0 && appThread != curThread && AttachThreadInput(curThread, appThread, true);
                    try
                    {
                        BringWindowToTop(hwnd);
                        SetForegroundWindow(hwnd);
                    }
                    finally
                    {
                        if (attachedFg) AttachThreadInput(curThread, fgThread, false);
                        if (attachedApp) AttachThreadInput(curThread, appThread, false);
                    }
                    if (GetForegroundWindow() == hwnd)
                    {
                        return true;
                    }
                    Thread.Sleep(100);
                }
                while (DateTime.UtcNow < deadline);

                // Last resort: a genuine mouse click on the title bar counts
                // as user input, which grants foreground legitimately.
                try
                {
                    var r = window.BoundingRectangle;
                    if (!r.IsEmpty)
                    {
                        Mouse.MoveTo(r.Left + r.Width / 2, r.Top + 12);
                        Thread.Sleep(50);
                        Mouse.Click();
                        Thread.Sleep(200);
                    }
                }
                catch { }
                return GetForegroundWindow() == hwnd;
            }
            catch { return false; }
        }

        private static void MaximizeWindow(Window window)
        {
            if (NoForegroundRequested) return;
            try
            {
                window.Patterns.Window.Pattern.SetWindowVisualState(WindowVisualState.Maximized);
                Thread.Sleep(WindowVisualStateDelayMs);
            }
            catch { }
        }

        // The Windows 11 client image (windows-11-arm runner) periodically shows
        // shell nags that take the foreground mid-run, so keystrokes meant for
        // the app's ContentDialog land in the nag instead: the first-sign-in
        // OOBE screen ("Microsoft account / Choose privacy settings", hosted
        // by CloudExperienceHost) and the Search flyout (SearchHost), which
        // also opens by itself when stray keystrokes reach the desktop. Kill
        // the hosting processes and close their windows; every step is
        // best-effort and must never throw.
        private static void DismissShellNags(UIA3Automation automation)
        {
            foreach (var name in new[] { "CloudExperienceHost", "UserOOBEBroker", "SearchHost" })
            {
                try
                {
                    foreach (var p in Process.GetProcessesByName(name))
                    {
                        try { p.Kill(); } catch { }
                    }
                }
                catch { }
            }

            AutomationElement[] topLevel;
            try { topLevel = automation.GetDesktop().FindAllChildren(); }
            catch { return; }

            foreach (var top in topLevel)
            {
                try
                {
                    string className = top.Properties.ClassName.ValueOrDefault ?? "";
                    string name = top.Properties.Name.ValueOrDefault ?? "";
                    bool isNag =
                        className == "UserOOBEWindowClass" ||
                        className == "Shell_OOBEProxy" ||
                        (className == "Windows.UI.Core.CoreWindow" &&
                            (name == "Microsoft account" || name == "Windows Setup" || name == "Search"));
                    if (!isNag)
                    {
                        continue;
                    }
                    var hwnd = top.Properties.NativeWindowHandle.ValueOrDefault;
                    if (hwnd != IntPtr.Zero)
                    {
                        PostMessage(hwnd, WM_CLOSE, IntPtr.Zero, IntPtr.Zero);
                    }
                }
                catch { }
            }
        }

        // A failed master-password attempt leaves the app's validation error
        // ContentDialog (titled "Error", close button "OK") open on top of the
        // main window. Dismiss it so the next attempt starts from a clean UI.
        // Returns true when a dialog was dismissed.
        private static bool DismissAppErrorDialog(Window window)
        {
            try
            {
                var errorDialog = window.FindFirstDescendant(
                    x => x.ByControlType(ControlType.Window).And(x.ByName("Error")));
                if (errorDialog == null)
                {
                    return false;
                }
                AutomationElement closeBtn = null;
                try { closeBtn = errorDialog.FindFirstDescendant(x => x.ByName("OK")); } catch { }
                if (closeBtn == null)
                    try { closeBtn = errorDialog.FindFirstDescendant(x => x.ByAutomationId("CloseButton")); } catch { }
                if (closeBtn != null)
                {
                    InvokeElement(closeBtn);
                    Thread.Sleep(SettleDelayMs);
                    return true;
                }
            }
            catch { }
            return false;
        }

        private static void ScrollToBottomWithKeyboard(Window window)
        {
            try
            {
                // Use the main ScrollViewer's ScrollPattern to scroll to the bottom.
                var mainScroll = window.FindFirstDescendant(x => x.ByAutomationId("MainScrollViewer"));
                if (mainScroll != null && mainScroll.Patterns.Scroll.IsSupported)
                {
                    var pattern = mainScroll.Patterns.Scroll.Pattern;
                    int guard = 0;
                    while (guard++ < 50)
                    {
                        double before = pattern.VerticalScrollPercent;
                        if (!double.IsNaN(before) && before >= 99.0)
                            break;
                        pattern.Scroll(ScrollAmount.NoAmount, ScrollAmount.LargeIncrement);
                        Thread.Sleep(50);
                        double after = pattern.VerticalScrollPercent;
                        if (!double.IsNaN(after) && Math.Abs(after - before) < 0.01)
                            break;
                    }
                    Thread.Sleep(100);
                    return;
                }
            }
            catch { }

            try
            {
                // Fallback: send Page Down several times to scroll the main page to the bottom.
                window.Focus();
                Thread.Sleep(50);
                for (int i = 0; i < 30; i++)
                {
                    Keyboard.Press(VirtualKeyShort.NEXT);
                    Thread.Sleep(30);
                }
                using (Keyboard.Pressing(VirtualKeyShort.CONTROL))
                {
                    Keyboard.Press(VirtualKeyShort.END);
                }
                Thread.Sleep(100);
                Thread.Sleep(WindowVisualStateDelayMs);
            }
            catch { }
        }

        private static void ScrollToTopWithKeyboard(Window window)
        {
            try
            {
                window.Focus();
                Thread.Sleep(50);
                for (int i = 0; i < 15; i++)
                {
                    Keyboard.Press(VirtualKeyShort.PRIOR);
                    Thread.Sleep(50);
                }
                Thread.Sleep(WindowVisualStateDelayMs);
            }
            catch { }
        }

        private static void HandleContentDialog(Window window, string primaryButtonName, TimeSpan? timeout = null)
        {
            // ContentDialogs are rendered as a popup of the window. The primary button has
            // AutomationId "PrimaryButton"; wait for it (with the expected name) and click it,
            // then wait for the dialog to close.
            var effectiveTimeout = timeout ?? TimeSpan.FromSeconds(10);
            Thread.Sleep(200);
            var btn = Retry.WhileNull(() =>
                window.FindFirstDescendant(x => x.ByAutomationId("PrimaryButton").And(x.ByName(primaryButtonName))),
                effectiveTimeout, TimeSpan.FromMilliseconds(RetryPollIntervalMs)).Result;

            if (btn != null)
            {
                InvokeElement(btn);
                Thread.Sleep(SettleDelayMs + ObservationDelayMs);

                // Wait until the primary button (and therefore the dialog) is gone.
                try
                {
                    Retry.WhileNotNull(() =>
                        window.FindFirstDescendant(x => x.ByAutomationId("PrimaryButton").And(x.ByName(primaryButtonName))),
                        TimeSpan.FromSeconds(5), TimeSpan.FromMilliseconds(RetryPollIntervalMs));
                }
                catch { }
            }
        }

        private static void SetTextBoxValue(TextBox textBox, string value)
        {
            // Prefer the UIA Value pattern: it needs no keyboard focus, so it works
            // on runners where the app window never receives real keyboard focus.
            // Fall back to simulated typing if the pattern is unsupported or the
            // read-back does not match.
            if (!TrySetValuePattern(textBox, value))
            {
                textBox.Focus();
                textBox.Enter(value);
            }
            Thread.Sleep(TypeDelayMs);
        }

        private static bool TrySetValuePattern(TextBox textBox, string value)
        {
            try
            {
                if (!textBox.Patterns.Value.IsSupported)
                    return false;
                textBox.Patterns.Value.Pattern.SetValue(value);
                Thread.Sleep(TypeDelayMs);
                return textBox.Patterns.Value.Pattern.Value == value;
            }
            catch
            {
                return false;
            }
        }

        private static void SetPasswordBoxValue(TextBox passwordBox, string value)
        {
            passwordBox.Focus();
            passwordBox.Enter(value);
            Thread.Sleep(TypeDelayMs);
        }

        private static int AddKeyword(UIA3Automation automation, string[] args)
        {
            string text = null;
            bool caseSensitive = false;
            ParseArgs(args, out text, ref caseSensitive, "--text", "--case-sensitive");
            if (string.IsNullOrEmpty(text)) return 1;

            var window = PrepareWindow(automation);
            EnsureCustomRulesPackage(window);
            var keywordBox = FindByAutomationIdRaw(window, "NewRuleValueBox", TimeSpan.FromSeconds(8)).AsTextBox();
            SetTextBoxValue(keywordBox, text);
            SelectRadioInForm(window, "NewRuleTypeKeyword");

            var caseCheck = FindByAutomationIdRaw(window, "NewRuleCaseCheck", TimeSpan.FromSeconds(5)).AsCheckBox();
            bool curCase = caseCheck.IsChecked.HasValue && caseCheck.IsChecked.Value;
            if (curCase != caseSensitive) { InvokeElement(caseCheck); Thread.Sleep(80); }

            var addBtn = FindByAutomationIdRaw(window, "AddRuleBtn", TimeSpan.FromSeconds(5)).AsButton();
            InvokeElement(addBtn);
            Thread.Sleep(ListUpdateDelayMs + ObservationDelayMs);
            if (WaitForKeywordRow(window, text, 6000))
            {
                Console.WriteLine("OK");
                return 0;
            }
            Console.Error.WriteLine($"ERROR: keyword '{text}' did not appear in the keyword list after add.");
            return 1;
        }

        private static bool WaitForKeywordRow(Window window, string text, int timeoutMs)
        {
            var deadline = DateTime.UtcNow.AddMilliseconds(timeoutMs);
            do
            {
                foreach (var (key, textBox) in FindKeywordTextBoxes(window))
                {
                    if (ExtractKeywordText(textBox).Equals(text, StringComparison.OrdinalIgnoreCase))
                        return true;
                }
                Thread.Sleep(250);
            } while (DateTime.UtcNow < deadline);
            return false;
        }

        private static List<(string Key, AutomationElement TextBox)> FindKeywordTextBoxes(Window window)
        {
            var result = new List<(string Key, AutomationElement TextBox)>();
            var edits = window.FindAllDescendants(x => x.ByControlType(ControlType.Edit));
            foreach (var edit in edits)
            {
                string id = edit.Properties.AutomationId.ValueOrDefault;
                if (string.IsNullOrEmpty(id) || !id.StartsWith("KeywordTextBox_")) continue;
                string key = id.Substring("KeywordTextBox_".Length);
                if (!string.IsNullOrEmpty(key)) result.Add((key, edit));
            }
            return result;
        }

        private static string ExtractKeywordText(AutomationElement textBox)
        {
            try { return textBox.AsTextBox().Text; }
            catch { }
            try { return textBox.Patterns.Value.Pattern.Value; }
            catch { }
            try { return textBox.Properties.Name.ValueOrDefault; }
            catch { }
            return "";
        }

        private static (string Key, AutomationElement TextBox)? FindKeywordRowByText(Window window, string text)
        {
            return Retry.WhileNull(() =>
            {
                foreach (var (key, textBox) in FindKeywordTextBoxes(window))
                {
                    string value = ExtractKeywordText(textBox);
                    if (value.Equals(text, StringComparison.OrdinalIgnoreCase))
                        return ((string Key, AutomationElement TextBox)?)(key, textBox);
                }
                return null;
            }, ControlFindTimeout, TimeSpan.FromMilliseconds(RetryPollIntervalMs)).Result;
        }

        private static int GetKeywords(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            EnsureCustomRulesPackage(window);
            var rows = FindKeywordTextBoxes(window);
            for (int attempt = 0; attempt < 15 && rows.Count == 0; attempt++)
            {
                Thread.Sleep(RetryPollIntervalMs);
                rows = FindKeywordTextBoxes(window);
            }
            Console.WriteLine($"COUNT:{rows.Count}");
            foreach (var (key, textBox) in rows)
            {
                var enabledCheck = window.FindFirstDescendant(x => x.ByAutomationId($"KeywordCheckBox_{key}"))?.AsCheckBox();
                var caseBtn = window.FindFirstDescendant(x => x.ByAutomationId($"KeywordCaseButton_{key}"))?.AsButton();
                if (enabledCheck == null || caseBtn == null) continue;
                bool enabled = enabledCheck.IsChecked.HasValue && enabledCheck.IsChecked.Value;
                string caseText;
                try { caseText = caseBtn.Name; }
                catch { caseText = "No"; }
                string text = ExtractKeywordText(textBox);
                Console.WriteLine($"TEXT:{text}|CASE:{caseText}|ENABLED:{enabled}");
            }
            return 0;
        }

        private static int DeleteKeyword(UIA3Automation automation, string[] args)
        {
            string text = GetArg(args, "--text");
            if (string.IsNullOrEmpty(text)) return 1;
            var window = PrepareWindow(automation);
            EnsureCustomRulesPackage(window);
            var row = FindKeywordRowByText(window, text);
            if (!row.HasValue) throw new InvalidOperationException($"Keyword '{text}' not found in keyword list.");
            string key = row.Value.Key;
            var deleteBtn = window.FindFirstDescendant(x => x.ByAutomationId($"KeywordDeleteButton_{key}"))?.AsButton();
            if (deleteBtn == null) throw new InvalidOperationException($"Delete button not found for keyword '{text}'.");
            InvokeElement(deleteBtn);
            Thread.Sleep(ListUpdateDelayMs + ObservationDelayMs);
            Console.WriteLine("OK");
            return 0;
        }

        private static int ToggleKeyword(UIA3Automation automation, string[] args)
        {
            string text = GetArg(args, "--text");
            if (string.IsNullOrEmpty(text)) return 1;
            var window = PrepareWindow(automation);
            EnsureCustomRulesPackage(window);
            var row = FindKeywordRowByText(window, text);
            if (!row.HasValue) throw new InvalidOperationException($"Keyword '{text}' not found in keyword list.");
            string key = row.Value.Key;
            var check = window.FindFirstDescendant(x => x.ByAutomationId($"KeywordCheckBox_{key}"))?.AsCheckBox();
            if (check == null) throw new InvalidOperationException($"Enable checkbox not found for keyword '{text}'.");
            InvokeElement(check);
            Thread.Sleep(ToggleDelayMs + ObservationDelayMs);
            Console.WriteLine("OK");
            return 0;
        }

        private static int SetKeywordCase(UIA3Automation automation, string[] args)
        {
            string text = GetArg(args, "--text");
            bool desiredCase = false;
            bool.TryParse(GetArg(args, "--case-sensitive"), out desiredCase);
            if (string.IsNullOrEmpty(text)) return 1;

            var window = PrepareWindow(automation);
            EnsureCustomRulesPackage(window);
            var row = FindKeywordRowByText(window, text);
            if (!row.HasValue) throw new InvalidOperationException($"Keyword '{text}' not found in keyword list.");
            string key = row.Value.Key;
            var caseBtn = window.FindFirstDescendant(x => x.ByAutomationId($"KeywordCaseButton_{key}"))?.AsButton();
            if (caseBtn == null) throw new InvalidOperationException($"Case button not found for keyword '{text}'.");
            string caseText;
            try { caseText = caseBtn.Name; } catch { caseText = "No"; }
            bool currentCase = caseText == "Yes";
            if (currentCase != desiredCase)
            {
                InvokeElement(caseBtn);
                Thread.Sleep(ToggleDelayMs + ObservationDelayMs);
            }
            Console.WriteLine("OK");
            return 0;
        }

        private static int SetKeywordText(UIA3Automation automation, string[] args)
        {
            string oldText = GetArg(args, "--old");
            string newText = GetArg(args, "--new");
            if (string.IsNullOrEmpty(oldText) || string.IsNullOrEmpty(newText)) return 1;

            var window = PrepareWindow(automation);
            EnsureCustomRulesPackage(window);
            var row = FindKeywordRowByText(window, oldText);
            if (!row.HasValue) throw new InvalidOperationException($"Keyword '{oldText}' not found in keyword list.");
            var textBox = row.Value.TextBox.AsTextBox();
            if (textBox == null) throw new InvalidOperationException($"Text box not found for keyword '{oldText}'.");

            FocusElement(textBox);
            Thread.Sleep(ClickDelayMs);
            if (!TrySetValuePattern(textBox, newText))
            {
                SelectAllText(textBox);
                Thread.Sleep(TypeDelayMs);
                Keyboard.Type(newText);
                Thread.Sleep(TypeDelayMs);
            }
            var focusOther = FindByAutomationIdRaw(window, "PackageSearchBox", TimeSpan.FromSeconds(3));
            if (focusOther != null)
            {
                FocusElement(focusOther);
                Thread.Sleep(UnfocusDelayMs + ObservationDelayMs);
            }
            Console.WriteLine("OK");
            return 0;
        }

        private static void SelectAllText(TextBox textBox)
        {
            // Try the Text pattern's document range first (cleanest).
            try
            {
                var textPattern = textBox.Patterns.Text.Pattern;
                var range = textPattern.DocumentRange;
                range.Select();
                return;
            }
            catch { }

            // Fall back to Ctrl+A via keyboard.
            try
            {
                using (Keyboard.Pressing(VirtualKeyShort.CONTROL))
                {
                    Keyboard.Press(VirtualKeyShort.KEY_A);
                }
            }
            catch
            {
                // If Pressing isn't available, move home and Shift+End.
                Keyboard.Press(VirtualKeyShort.HOME);
                using (Keyboard.Pressing(VirtualKeyShort.SHIFT))
                {
                    Keyboard.Press(VirtualKeyShort.END);
                }
            }
        }

        private static void FocusElement(AutomationElement element)
        {
            // Prefer UIA SetFocus: it needs no clickable point and works even
            // when the window has no real keyboard focus. Fall back to a mouse
            // click only if SetFocus is unavailable.
            try
            {
                element.Focus();
                return;
            }
            catch { }
            element.Click();
        }

        // -------------------------------------------------------------------------
        // Regex helpers
        // -------------------------------------------------------------------------

        private static List<(string Key, AutomationElement TextBox)> FindRegexTextBoxes(Window window)
        {
            var result = new List<(string Key, AutomationElement TextBox)>();
            var edits = window.FindAllDescendants(x => x.ByControlType(ControlType.Edit));
            foreach (var edit in edits)
            {
                string id = edit.Properties.AutomationId.ValueOrDefault;
                if (string.IsNullOrEmpty(id) || !id.StartsWith("RegexTextBox_")) continue;
                string key = id.Substring("RegexTextBox_".Length);
                if (!string.IsNullOrEmpty(key)) result.Add((key, edit));
            }
            return result;
        }

        private static string ExtractRegexText(AutomationElement textBox)
        {
            try { return textBox.AsTextBox().Text; } catch { }
            try { return textBox.Patterns.Value.Pattern.Value; } catch { }
            try { return textBox.Properties.Name.ValueOrDefault; } catch { }
            return "";
        }

        private static string StripRegexIgnoreCasePrefix(string pattern)
        {
            if (pattern != null && pattern.StartsWith("(?i)", StringComparison.OrdinalIgnoreCase))
                return pattern.Substring(4);
            return pattern ?? "";
        }

        private static int GetTextValue(UIA3Automation automation, string[] args)
        {
            string id = GetArg(args, "--id");
            if (string.IsNullOrEmpty(id)) return 1;
            var window = PrepareWindow(automation);
            var el = FindByAutomationId(window, id);
            try { string tbText = el.AsTextBox().Text; Console.WriteLine(tbText ?? ""); return 0; } catch { }
            string val = "";
            try { val = el.Patterns.Value.Pattern.Value; } catch { }
            if (string.IsNullOrEmpty(val))
            {
                try { val = el.Properties.Name.ValueOrDefault; } catch { }
            }
            Console.WriteLine(val ?? "");
            return 0;
        }

        private static AutomationElement FindElementForInspect(UIA3Automation automation, string[] args)
        {
            string id = GetArg(args, "--id");
            if (string.IsNullOrEmpty(id)) throw new InvalidOperationException("Missing --id");
            var window = PrepareWindow(automation);
            try
            {
                var el = FindByAutomationIdRaw(window, id, TimeSpan.FromSeconds(5));
                if (el != null) return el;
            }
            catch { }
            var found = automation.GetDesktop().FindFirstDescendant(x => x.ByAutomationId(id));
            if (found != null) return found;
            throw new InvalidOperationException("Element not found for inspection: " + id);
        }

        private static int GetBounds(UIA3Automation automation, string[] args)
        {
            var el = FindElementForInspect(automation, args);
            var r = el.BoundingRectangle;
            Console.WriteLine($"{r.Left},{r.Top},{r.Width},{r.Height}");
            return 0;
        }

        private static int SelectPackageById(UIA3Automation automation, string[] args)
        {
            string pkgId = GetArg(args, "--package-id");
            if (string.IsNullOrEmpty(pkgId)) return 1;
            var window = PrepareWindow(automation);
            EnsureRulesTab(window);
            var row = Retry.WhileNull(
                () => window.FindFirstDescendant(x => x.ByAutomationId("PkgRow_" + pkgId)),
                TimeSpan.FromSeconds(6), TimeSpan.FromMilliseconds(250)).Result;
            if (row == null)
            {
                var disBtn = window.FindFirstDescendant(x => x.ByAutomationId("DisabledPackagesGroupHeader"));
                if (disBtn != null)
                {
                    InvokeElement(disBtn);
                    Thread.Sleep(300);
                    row = Retry.WhileNull(
                        () => window.FindFirstDescendant(x => x.ByAutomationId("PkgRow_" + pkgId)),
                        TimeSpan.FromSeconds(5), TimeSpan.FromMilliseconds(250)).Result;
                }
            }
            if (row == null) throw new InvalidOperationException("Package row not found: " + pkgId);
            InvokeElement(row);
            Thread.Sleep(500);
            Console.WriteLine("OK");
            return 0;
        }

        private static (string Key, AutomationElement TextBox)? FindRegexRowByText(Window window, string text)
        {
            return Retry.WhileNull(() =>
            {
                foreach (var (key, textBox) in FindRegexTextBoxes(window))
                {
                    string value = ExtractRegexText(textBox);
                    if (value.Equals(text, StringComparison.Ordinal)
                        || StripRegexIgnoreCasePrefix(value).Equals(text, StringComparison.Ordinal))
                        return ((string Key, AutomationElement TextBox)?)(key, textBox);
                }
                return null;
            }, ControlFindTimeout, TimeSpan.FromMilliseconds(RetryPollIntervalMs)).Result;
        }

        private static int GetRegexes(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            EnsureCustomRulesPackage(window);
            var rows = FindRegexTextBoxes(window);
            for (int attempt = 0; attempt < 15 && rows.Count == 0; attempt++)
            {
                Thread.Sleep(RetryPollIntervalMs);
                rows = FindRegexTextBoxes(window);
            }
            Console.WriteLine($"COUNT:{rows.Count}");
            foreach (var (key, textBox) in rows)
            {
                var enabledCheck = window.FindFirstDescendant(x => x.ByAutomationId($"RegexCheckBox_{key}"))?.AsCheckBox();
                if (enabledCheck == null) continue;
                bool enabled = enabledCheck.IsChecked.HasValue && enabledCheck.IsChecked.Value;
                Console.WriteLine($"PATTERN:{StripRegexIgnoreCasePrefix(ExtractRegexText(textBox))}");
                Console.WriteLine($"ENABLED:{enabled}");
            }
            return 0;
        }

        private static int DeleteRegex(UIA3Automation automation, string[] args)
        {
            string text = GetArg(args, "--text");
            if (string.IsNullOrEmpty(text)) return 1;
            var window = PrepareWindow(automation);
            EnsureCustomRulesPackage(window);
            var row = FindRegexRowByText(window, text);
            if (!row.HasValue) throw new InvalidOperationException($"Regex '{text}' not found in regex list.");
            string key = row.Value.Key;
            var deleteBtn = window.FindFirstDescendant(x => x.ByAutomationId($"RegexDeleteButton_{key}"))?.AsButton();
            if (deleteBtn == null) throw new InvalidOperationException($"Delete button not found for regex '{text}'.");
            InvokeElement(deleteBtn);
            Thread.Sleep(ListUpdateDelayMs + ObservationDelayMs);
            Console.WriteLine("OK");
            return 0;
        }

        private static int ToggleRegex(UIA3Automation automation, string[] args)
        {
            string text = GetArg(args, "--text");
            if (string.IsNullOrEmpty(text)) return 1;
            var window = PrepareWindow(automation);
            EnsureCustomRulesPackage(window);
            var row = FindRegexRowByText(window, text);
            if (!row.HasValue) throw new InvalidOperationException($"Regex '{text}' not found in regex list.");
            string key = row.Value.Key;
            var check = window.FindFirstDescendant(x => x.ByAutomationId($"RegexCheckBox_{key}"))?.AsCheckBox();
            if (check == null) throw new InvalidOperationException($"Enable checkbox not found for regex '{text}'.");
            InvokeElement(check);
            Thread.Sleep(ToggleDelayMs + ObservationDelayMs);
            Console.WriteLine("OK");
            return 0;
        }

        private static int SetRegexText(UIA3Automation automation, string[] args)
        {
            string oldText = GetArg(args, "--old");
            string newText = GetArg(args, "--new");
            if (string.IsNullOrEmpty(oldText) || string.IsNullOrEmpty(newText)) return 1;
            var window = PrepareWindow(automation);
            EnsureCustomRulesPackage(window);
            var row = FindRegexRowByText(window, oldText);
            if (!row.HasValue) throw new InvalidOperationException($"Regex '{oldText}' not found in regex list.");
            var textBox = row.Value.TextBox.AsTextBox();
            if (textBox == null) throw new InvalidOperationException($"Text box not found for regex '{oldText}'.");

            FocusElement(textBox);
            Thread.Sleep(ClickDelayMs);
            if (!TrySetValuePattern(textBox, newText))
            {
                SelectAllText(textBox);
                Thread.Sleep(TypeDelayMs);
                Keyboard.Type(newText);
                Thread.Sleep(TypeDelayMs);
            }
            var focusOther = FindByAutomationIdRaw(window, "PackageSearchBox", TimeSpan.FromSeconds(3));
            if (focusOther != null)
            {
                FocusElement(focusOther);
                Thread.Sleep(UnfocusDelayMs + ObservationDelayMs);
            }
            Console.WriteLine("OK");
            return 0;
        }

        private static int AddRegex(UIA3Automation automation, string[] args)
        {
            string pattern = GetArg(args, "--pattern");
            if (string.IsNullOrEmpty(pattern)) return 1;
            var window = PrepareWindow(automation);
            EnsureCustomRulesPackage(window);
            // Preserve legacy regex-add case-insensitive default in test helper via (?i).
            var regexBox = FindByAutomationIdRaw(window, "NewRuleValueBox", TimeSpan.FromSeconds(8)).AsTextBox();
            SetTextBoxValue(regexBox, pattern);
            SelectRadioInForm(window, "NewRuleTypeRegex");
            EnsureIgnoreCaseCheck(window, true);
            var addBtn = FindByAutomationIdRaw(window, "AddRuleBtn", TimeSpan.FromSeconds(5)).AsButton();
            InvokeElement(addBtn);
            Thread.Sleep(ListUpdateDelayMs + ObservationDelayMs);
            if (WaitForRegexRow(window, pattern, 6000))
            {
                Console.WriteLine("OK");
                return 0;
            }
            Console.Error.WriteLine($"ERROR: regex '{pattern}' did not appear after add.");
            return 1;
        }

        private static void SelectRadioInForm(Window window, string automationId)
        {
            var rb = window.FindFirstDescendant(x => x.ByAutomationId(automationId));
            if (rb == null) return;
            if (!rb.Patterns.SelectionItem.IsSupported || !rb.Patterns.SelectionItem.Pattern.IsSelected.ValueOrDefault)
            {
                try { rb.Patterns.SelectionItem.Pattern.Select(); }
                catch { InvokeElement(rb); }
            }
            Thread.Sleep(150);
        }

        private static void EnsureIgnoreCaseCheck(Window window, bool on)
        {
            var cb = FindByAutomationIdRaw(window, "NewRuleCaseCheck", TimeSpan.FromSeconds(5)).AsCheckBox();
            bool cur = cb.IsChecked.HasValue && cb.IsChecked.Value;
            if (cur != on) { InvokeElement(cb); Thread.Sleep(80); }
        }

        private static bool WaitForRegexRow(Window window, string text, int timeoutMs)
        {
            var deadline = DateTime.UtcNow.AddMilliseconds(timeoutMs);
            do
            {
                foreach (var (key, textBox) in FindRegexTextBoxes(window))
                {
                    string v = ExtractRegexText(textBox);
                    if (v.Equals(text, StringComparison.Ordinal) || StripRegexIgnoreCasePrefix(v).Equals(text, StringComparison.Ordinal))
                        return true;
                }
                Thread.Sleep(250);
            } while (DateTime.UtcNow < deadline);
            return false;
        }

        private static int SetForwardUrl(UIA3Automation automation, string[] args)
        {
            string url = GetArg(args, "--url");
            if (string.IsNullOrEmpty(url))
            {
                Console.Error.WriteLine("ERROR: --url is required.");
                return 1;
            }

            var window = PrepareWindow(automation);
            var urlBox = FindByAutomationId(window, "UrlBox").AsTextBox();
            SetTextBoxValue(urlBox, url);
            Console.WriteLine("Set forward URL; pausing for observation...");
            Thread.Sleep(ObservationDelayMs);

            Console.WriteLine("OK");
            return 0;
        }

        private static int SetApiKey(UIA3Automation automation, string[] args)
        {
            string key = GetArg(args, "--key");
            if (key == null)
            {
                Console.Error.WriteLine("ERROR: --key is required.");
                return 1;
            }

            var window = PrepareWindow(automation);
            var keyBox = FindByAutomationId(window, "ApiKeyBox").AsTextBox();
            var showCheck = FindByAutomationId(window, "ShowKeyCheck").AsCheckBox();
            bool wasChecked = showCheck.IsChecked.HasValue && showCheck.IsChecked.Value;

            // ApiKeyBox is a PasswordBox (HomePage.xaml): it only exposes the UIA
            // Value pattern while its reveal mode is Visible (ShowKeyCheck toggles
            // PasswordRevealMode in HomePage.cpp ShowKey_Toggled). Temporarily
            // reveal it so the key can be set without keyboard input, then
            // restore the checkbox to its previous state.
            if (!wasChecked)
            {
                InvokeElement(showCheck);
                Thread.Sleep(SettleDelayMs);
            }

            bool usedValuePattern = TrySetValuePattern(keyBox, key);
            if (!usedValuePattern)
            {
                SetPasswordBoxValue(keyBox, key);
            }

            if (!wasChecked)
            {
                InvokeElement(showCheck);
                Thread.Sleep(SettleDelayMs);
            }

            Console.WriteLine($"Set API key (value pattern: {usedValuePattern}); pausing for observation...");
            Thread.Sleep(ObservationDelayMs);

            Console.WriteLine("OK");
            return 0;
        }

        private static int SetPort(UIA3Automation automation, string[] args)
        {
            string portStr = GetArg(args, "--port");
            if (string.IsNullOrEmpty(portStr))
            {
                Console.Error.WriteLine("ERROR: --port is required.");
                return 1;
            }

            var window = PrepareWindow(automation);
            var portBox = FindByAutomationId(window, "PortBox").AsTextBox();
            SetTextBoxValue(portBox, portStr);
            Console.WriteLine("Set port; pausing for observation...");
            Thread.Sleep(ObservationDelayMs);

            Console.WriteLine("OK");
            return 0;
        }

        private static int SaveProfile(UIA3Automation automation)
        {
            Exception lastException = null;
            for (int attempt = 0; attempt < 3; attempt++)
            {
                try
                {
                    var window = PrepareWindow(automation);
                    var saveBtn = FindByAutomationId(window, "SaveProfileBtn").AsButton();
                    if (!saveBtn.IsEnabled)
                    {
                        Thread.Sleep(ListUpdateDelayMs);
                        continue;
                    }
                    InvokeElement(saveBtn);
                    Thread.Sleep(ListUpdateDelayMs + ObservationDelayMs);

                    Console.WriteLine("Profile saved; pausing for observation...");
                    Thread.Sleep(ObservationDelayMs);

                    Console.WriteLine("OK");
                    return 0;
                }
                catch (Exception ex)
                {
                    lastException = ex;
                    Console.WriteLine($"SaveProfile attempt {attempt + 1} failed: {ex.Message}");
                    Thread.Sleep(ListUpdateDelayMs);
                }
            }

            throw new InvalidOperationException("Failed to save profile after multiple attempts.", lastException);
        }

        private static int SetEnableLogging(UIA3Automation automation, string[] args)
        {
            bool enabled = false;
            if (!bool.TryParse(GetArg(args, "--enabled"), out enabled))
            {
                Console.Error.WriteLine("ERROR: --enabled is required (true|false).");
                return 1;
            }

            var window = PrepareWindow(automation);
            ScrollToBottomWithKeyboard(window);

            for (int attempt = 0; attempt < 3; attempt++)
            {
                var check = FindByAutomationId(window, "EnableLoggingCheck").AsCheckBox();
                bool currentlyChecked = check.IsChecked.HasValue && check.IsChecked.Value;
                if (enabled != currentlyChecked)
                {
                    // Invoke raises the app's Click handler, which synchronously
                    // updates ShowSensitiveCheck().IsEnabled (HomePage.cpp
                    // EnableLogging_Click); a mouse Click is unreliable on
                    // runners where the window has no real focus.
                    InvokeElement(check);
                    Thread.Sleep(SettleDelayMs + ObservationDelayMs);
                }

                if (WaitForEnableLoggingState(window, enabled, 5000))
                {
                    Console.WriteLine("Enable logging set; pausing for observation...");
                    Thread.Sleep(ObservationDelayMs);
                    Console.WriteLine("OK");
                    return 0;
                }
                Console.WriteLine($"Enable logging state did not settle after attempt {attempt + 1}; retrying...");
            }

            Console.Error.WriteLine($"ERROR: Enable logging did not reach {(enabled ? "enabled" : "disabled")} after 3 attempts.");
            return 1;
        }

        private static bool WaitForEnableLoggingState(Window window, bool expectedEnabled, int timeoutMs)
        {
            // The setting has landed when the checkbox matches and the app's
            // Click handler has run, which flips ShowSensitiveCheck.IsEnabled.
            var deadline = DateTime.UtcNow.AddMilliseconds(timeoutMs);
            do
            {
                try
                {
                    var check = FindByAutomationId(window, "EnableLoggingCheck")?.AsCheckBox();
                    var sensitive = FindByAutomationId(window, "ShowSensitiveCheck")?.AsCheckBox();
                    if (check != null && sensitive != null)
                    {
                        bool isChecked = check.IsChecked.HasValue && check.IsChecked.Value;
                        if (isChecked == expectedEnabled && sensitive.IsEnabled == expectedEnabled)
                            return true;
                    }
                }
                catch { }
                Thread.Sleep(250);
            } while (DateTime.UtcNow < deadline);
            return false;
        }

        private static int SetShowSensitive(UIA3Automation automation, string[] args)
        {
            bool enabled = false;
            if (!bool.TryParse(GetArg(args, "--enabled"), out enabled))
            {
                Console.Error.WriteLine("ERROR: --enabled is required (true|false).");
                return 1;
            }

            var window = PrepareWindow(automation);
            ScrollToBottomWithKeyboard(window);

            for (int attempt = 0; attempt < 3; attempt++)
            {
                var check = FindByAutomationId(window, "ShowSensitiveCheck").AsCheckBox();
                bool currentlyChecked = check.IsChecked.HasValue && check.IsChecked.Value;
                if (enabled && !currentlyChecked)
                {
                    // Invoke raises the app's Click handler, which opens the
                    // confirmation ContentDialog; the setting only applies if
                    // Primary is clicked (HomePage.cpp ShowSensitive_Click).
                    InvokeElement(check);
                    Thread.Sleep(SettleDelayMs + ObservationDelayMs);
                    // Confirm the show-sensitive dialog (English primary button is "Enable").
                    HandleContentDialog(window, "Enable");
                }
                else if (!enabled && currentlyChecked)
                {
                    InvokeElement(check);
                    Thread.Sleep(SettleDelayMs + ObservationDelayMs);
                }

                if (WaitForCheckBoxState(window, "ShowSensitiveCheck", enabled, 5000))
                {
                    Console.WriteLine("Show sensitive set; pausing for observation...");
                    Thread.Sleep(ObservationDelayMs);
                    Console.WriteLine("OK");
                    return 0;
                }
                Console.WriteLine($"Show sensitive state did not settle after attempt {attempt + 1}; retrying...");
            }

            Console.Error.WriteLine($"ERROR: Show sensitive did not reach {(enabled ? "enabled" : "disabled")} after 3 attempts.");
            return 1;
        }

        private static bool WaitForCheckBoxState(Window window, string automationId, bool expectedChecked, int timeoutMs)
        {
            var deadline = DateTime.UtcNow.AddMilliseconds(timeoutMs);
            do
            {
                try
                {
                    var check = FindByAutomationId(window, automationId)?.AsCheckBox();
                    if (check != null)
                    {
                        bool isChecked = check.IsChecked.HasValue && check.IsChecked.Value;
                        if (isChecked == expectedChecked)
                            return true;
                    }
                }
                catch { }
                Thread.Sleep(250);
            } while (DateTime.UtcNow < deadline);
            return false;
        }

        private static int GetIsEnabled(UIA3Automation automation, string[] args)
        {
            string id = GetArg(args, "--id");
            if (string.IsNullOrEmpty(id))
            {
                Console.Error.WriteLine("ERROR: --id is required.");
                return 1;
            }

            var window = PrepareWindow(automation);
            ScrollToBottomWithKeyboard(window);
            var element = FindByAutomationId(window, id);
            if (element == null)
            {
                throw new InvalidOperationException($"Control '{id}' not found.");
            }
            Console.WriteLine($"ENABLED:{element.IsEnabled}");
            bool isChecked = false;
            if (element.ControlType == FlaUI.Core.Definitions.ControlType.CheckBox)
            {
                var check = element.AsCheckBox();
                isChecked = check.IsChecked.HasValue && check.IsChecked.Value;
            }
            Console.WriteLine($"CHECKED:{isChecked}");
            return 0;
        }

        private static int AddProfile(UIA3Automation automation, string[] args)
        {
            string alias = GetArg(args, "--alias");
            if (string.IsNullOrEmpty(alias))
            {
                Console.Error.WriteLine("ERROR: --alias is required.");
                return 1;
            }

            var window = PrepareWindow(automation);
            var addBtn = FindByAutomationId(window, "AddProfileBtn").AsButton();
            InvokeElement(addBtn);
            Thread.Sleep(SettleDelayMs + ObservationDelayMs);

            // Rename the newly created profile.
            var nameBox = FindByAutomationId(window, "ProfileNameBox").AsTextBox();
            SetTextBoxValue(nameBox, alias);

            Console.WriteLine("Profile added; pausing for observation...");
            Thread.Sleep(SettleDelayMs + ObservationDelayMs);

            Console.WriteLine("OK");
            return 0;
        }

        private static int SetProfileAlias(UIA3Automation automation, string[] args)
        {
            string alias = GetArg(args, "--alias");
            if (string.IsNullOrEmpty(alias))
            {
                Console.Error.WriteLine("ERROR: --alias is required.");
                return 1;
            }

            var window = PrepareWindow(automation);
            var nameBox = FindByAutomationId(window, "ProfileNameBox").AsTextBox();
            SetTextBoxValue(nameBox, alias);
            Thread.Sleep(SettleDelayMs);

            Console.WriteLine("OK");
            return 0;
        }

        private static int SelectProfile(UIA3Automation automation, string[] args)
        {
            string alias = GetArg(args, "--alias");
            if (string.IsNullOrEmpty(alias))
            {
                Console.Error.WriteLine("ERROR: --alias is required.");
                return 1;
            }

            var window = PrepareWindow(automation);
            var list = FindByAutomationId(window, "ProfileList").AsListBox();
            AutomationElement item = Retry.WhileNull(() =>
            {
                var descendants = list.FindAllDescendants(x => x.ByName(alias));
                foreach (var d in descendants)
                {
                    if (d.Patterns.SelectionItem.IsSupported || d.ControlType == ControlType.ListItem)
                        return d;
                }
                return descendants.FirstOrDefault();
            }, ControlFindTimeout, TimeSpan.FromMilliseconds(RetryPollIntervalMs)).Result;
            if (item == null)
            {
                throw new InvalidOperationException($"Profile '{alias}' not found in profile list.");
            }
            Retry.WhileFalse(() =>
            {
                try
                {
                    if (item.Patterns.SelectionItem.IsSupported)
                    {
                        if (!item.Patterns.SelectionItem.Pattern.IsSelected.Value)
                            item.Patterns.SelectionItem.Pattern.Select();
                        return item.Patterns.SelectionItem.Pattern.IsSelected.Value;
                    }
                    item.Click();
                    Thread.Sleep(200);
                    return true;
                }
                catch { return false; }
            }, TimeSpan.FromSeconds(5), TimeSpan.FromMilliseconds(300));
            Thread.Sleep(SettleDelayMs + ObservationDelayMs);

            Console.WriteLine("Profile selected; pausing for observation...");
            Thread.Sleep(ObservationDelayMs);

            Console.WriteLine("OK");
            return 0;
        }

        private static int GetProfiles(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            var list = FindByAutomationId(window, "ProfileList").AsListBox();
            var items = list.FindAllChildren();
            Console.WriteLine($"COUNT:{items.Length}");
            foreach (var item in items)
            {
                Console.WriteLine(item.Name);
            }
            return 0;
        }

        private static int RemoveProfile(UIA3Automation automation, string[] args)
        {
            string alias = GetArg(args, "--alias");
            if (string.IsNullOrEmpty(alias))
            {
                Console.Error.WriteLine("ERROR: --alias is required.");
                return 1;
            }

            var window = PrepareWindow(automation);
            var list = FindByAutomationId(window, "ProfileList").AsListBox();
            var item = list.FindFirstDescendant(x => x.ByName(alias));
            if (item == null)
            {
                throw new InvalidOperationException($"Profile '{alias}' not found in profile list.");
            }
            if (item.Patterns.SelectionItem.IsSupported)
            {
                item.Patterns.SelectionItem.Pattern.Select();
            }
            else
            {
                item.Click();
            }
            Thread.Sleep(SettleDelayMs + ObservationDelayMs);

            var removeBtn = FindByAutomationId(window, "RemoveProfileBtn")?.AsButton();
            if (removeBtn == null)
            {
                throw new InvalidOperationException("Remove profile button not found.");
            }
            InvokeElement(removeBtn);
            Thread.Sleep(SettleDelayMs + ObservationDelayMs);
            HandleContentDialog(window, "Remove");
            Thread.Sleep(SettleDelayMs + ObservationDelayMs);

            Console.WriteLine("OK");
            return 0;
        }

        private static int ClearStatistics(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            var btn = FindByAutomationId(window, "ClearStatisticsBtn")?.AsButton();
            if (btn == null)
            {
                throw new InvalidOperationException("Clear statistics button not found.");
            }
            InvokeElement(btn);
            Thread.Sleep(SettleDelayMs + ObservationDelayMs);
            Console.WriteLine("OK");
            return 0;
        }

        private static int ClearSessionRedactions(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            var btn = FindByAutomationId(window, "ClearMatchesBtn")?.AsButton();
            if (btn == null)
            {
                throw new InvalidOperationException("Clear session redactions button not found.");
            }
            InvokeElement(btn);
            Thread.Sleep(SettleDelayMs + ObservationDelayMs);
            Console.WriteLine("OK");
            return 0;
        }

        private static int ClearLogs(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            ScrollToBottomWithKeyboard(window);
            var btn = FindByAutomationId(window, "ClearLogsBtn")?.AsButton();
            if (btn == null)
            {
                throw new InvalidOperationException("Clear logs button not found.");
            }
            InvokeElement(btn);
            Thread.Sleep(SettleDelayMs + ObservationDelayMs);
            HandleContentDialog(window, "Delete all logs");
            Thread.Sleep(SettleDelayMs + ObservationDelayMs);
            Console.WriteLine("OK");
            return 0;
        }

        // Maps internal PII type names to the English UI labels used in HomePage.xaml.cs.
        private static string PiiLabelFor(string type)
        {
            var labelMap = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
            {
                { "account_number", "Account number" },
                { "private_address", "Address" },
                { "private_date", "Date" },
                { "private_email", "Email" },
                { "private_person", "Person" },
                { "private_phone", "Phone" },
                { "private_url", "URL" },
                { "secret", "Secret" },
            };
            if (!labelMap.TryGetValue(type, out string label))
            {
                throw new InvalidOperationException($"Unknown PII type '{type}'.");
            }
            return label;
        }

        private static CheckBox FindPiiCheckBox(Window window, string label)
        {
            TrySelectTopTab(window, "TopTab_AIDetection");
            var cb = Retry.WhileNull(() =>
                window.FindFirstDescendant(x => x.ByName(label))?.AsCheckBox(),
                ControlFindTimeout, TimeSpan.FromMilliseconds(RetryPollIntervalMs)).Result;
            if (cb == null)
            {
                throw new InvalidOperationException($"PII checkbox for '{label}' not found.");
            }
            return cb;
        }

        private static int SetPiiType(UIA3Automation automation, string[] args)
        {
            string type = GetArg(args, "--type");
            bool enabled = false;
            ParseArgs(args, out type, ref enabled, "--type", "--enabled");

            if (string.IsNullOrEmpty(type))
            {
                Console.Error.WriteLine("ERROR: --type is required.");
                return 1;
            }

            string label = PiiLabelFor(type);
            var window = PrepareWindow(automation);
            MaximizeWindow(window);
            var cb = FindPiiCheckBox(window, label);

            bool currentlyChecked = cb.IsChecked.HasValue && cb.IsChecked.Value;
            Console.WriteLine($"PII '{label}' current state: {(currentlyChecked ? "checked" : "unchecked")}, desired: {(enabled ? "checked" : "unchecked")}");
            if (enabled != currentlyChecked)
            {
                // Use the Toggle pattern instead of a mouse click; this avoids
                // NoClickablePointException when the checkbox is virtualized.
                Console.WriteLine($"Toggling PII '{label}' via TogglePattern");
                cb.Patterns.Toggle.Pattern.Toggle();
                Thread.Sleep(ToggleDelayMs + ObservationDelayMs);
                bool newChecked = cb.IsChecked.HasValue && cb.IsChecked.Value;
                Console.WriteLine($"PII '{label}' new state: {(newChecked ? "checked" : "unchecked")}");
            }

            Console.WriteLine("PII type toggled; pausing for observation...");
            Thread.Sleep(ObservationDelayMs);

            Console.WriteLine("OK");
            return 0;
        }

        // Prints True/False: whether the PII type checkbox is currently checked.
        // Lets tests read a toggle back after save_profile() to confirm it
        // survived the app's 1-second settings poll (the poll can revert an
        // unsaved edit that races it, leaving save_profile persisting the old
        // state — the test_gui_pii_toggle_via_ui flake).
        private static int GetPiiTypeState(UIA3Automation automation, string[] args)
        {
            string type = GetArg(args, "--type");
            if (string.IsNullOrEmpty(type))
            {
                Console.Error.WriteLine("ERROR: --type is required.");
                return 1;
            }
            string label = PiiLabelFor(type);
            var window = PrepareWindow(automation);
            var cb = FindPiiCheckBox(window, label);
            bool isChecked = cb.IsChecked.HasValue && cb.IsChecked.Value;
            Console.WriteLine(isChecked ? "True" : "False");
            return 0;
        }

        private static int GetPiiMasterState(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            TrySelectTopTab(window, "TopTab_AIDetection");
            var toggle = FindByAutomationId(window, "UseOpenAISwitch");
            if (toggle == null)
            {
                throw new InvalidOperationException("PII master switch (UseOpenAISwitch) not found.");
            }
            var state = toggle.Patterns.Toggle.Pattern.ToggleState;
            bool isOn = state == ToggleState.On;
            Console.WriteLine(isOn ? "True" : "False");
            return 0;
        }

        private static int SetPiiMaster(UIA3Automation automation, string[] args)
        {
            bool enabled = false;
            bool.TryParse(GetArg(args, "--enabled"), out enabled);

            var window = PrepareWindow(automation);
            TrySelectTopTab(window, "TopTab_AIDetection");
            var toggle = FindByAutomationId(window, "UseOpenAISwitch");
            if (toggle == null)
            {
                throw new InvalidOperationException("PII master switch (UseOpenAISwitch) not found.");
            }

            var state = toggle.Patterns.Toggle.Pattern.ToggleState;
            bool currentlyOn = state == ToggleState.On;
            Console.WriteLine($"PII master switch current state: {(currentlyOn ? "On" : "Off")}, desired: {(enabled ? "On" : "Off")}");
            if (enabled != currentlyOn)
            {
                toggle.Patterns.Toggle.Pattern.Toggle();
                Thread.Sleep(ToggleDelayMs + ObservationDelayMs);
                state = toggle.Patterns.Toggle.Pattern.ToggleState;
                currentlyOn = state == ToggleState.On;
                Console.WriteLine($"PII master switch new state: {(currentlyOn ? "On" : "Off")}");
            }

            Console.WriteLine("OK");
            return 0;
        }

        private static int GetStatistics(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            TrySelectTopTab(window, "TopTab_Activity");
            var statsBlock = FindByAutomationId(window, "StatsBlock").AsLabel();
            string text = statsBlock.Text ?? "";
            Console.WriteLine(text);
            return 0;
        }

        private static int GetSessionRedactions(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            TrySelectTopTab(window, "TopTab_Activity");
            var list = FindByAutomationId(window, "MatchesList").AsListBox();
            var items = list.FindAllChildren();
            Console.WriteLine($"COUNT:{items.Length}");
            foreach (var item in items)
            {
                Console.WriteLine(item.Name);
            }
            return 0;
        }

        private static int CloseToTray(UIA3Automation automation)
        {
            var hwnd = GetMainWindow(automation).Properties.NativeWindowHandle;
            if (hwnd == IntPtr.Zero || !PostMessage(hwnd, WM_CLOSE, IntPtr.Zero, IntPtr.Zero))
            {
                throw new InvalidOperationException("Could not send close-to-tray request.");
            }
            var deadline = DateTime.UtcNow + ControlFindTimeout;
            while (IsWindowVisible(hwnd))
            {
                if (DateTime.UtcNow >= deadline)
                {
                    throw new TimeoutException("Agent Redactor window did not hide to the tray.");
                }
                Thread.Sleep(RetryPollIntervalMs);
            }
            return 0;
        }

        private static int RestoreTaskbar()
        {
            uint message = RegisterWindowMessage("TaskbarCreated");
            if (message == 0 || !PostMessage(new IntPtr(0xffff), message, IntPtr.Zero, IntPtr.Zero))
            {
                throw new InvalidOperationException("Could not broadcast TaskbarCreated.");
            }
            Thread.Sleep(SettleDelayMs);
            return 0;
        }

        private static TrayRect GetTrayIconRect(out IntPtr ownerWindow)
        {
            var process = FindAgentRedactorProcess();
            var deadline = DateTime.UtcNow + ControlFindTimeout;
            TrayRect iconRect = new TrayRect();
            IntPtr foundOwner = IntPtr.Zero;
            ownerWindow = IntPtr.Zero;
            while (DateTime.UtcNow < deadline)
            {
                EnumWindows((hwnd, _) =>
                {
                    GetWindowThreadProcessId(hwnd, out uint ownerPid);
                    if (ownerPid != process.Id) return true;
                    var identifier = new NotifyIconIdentifier
                    {
                        cbSize = Marshal.SizeOf<NotifyIconIdentifier>(),
                        hWnd = hwnd,
                        uID = 1,
                        guidItem = Guid.Empty,
                    };
                    if (Shell_NotifyIconGetRect(ref identifier, out iconRect) != 0) return true;
                    foundOwner = hwnd;
                    return false;
                }, IntPtr.Zero);
                if (foundOwner != IntPtr.Zero && iconRect.Right > iconRect.Left && iconRect.Bottom > iconRect.Top)
                {
                    ownerWindow = foundOwner;
                    Console.WriteLine($"TRAY_RECT:{iconRect.Left},{iconRect.Top},{iconRect.Right},{iconRect.Bottom}");
                    return iconRect;
                }
                Thread.Sleep(RetryPollIntervalMs);
            }
            throw new InvalidOperationException("Agent Redactor tray icon has no shell rectangle.");
        }

        private static int AssertTrayIcon()
        {
            GetTrayIconRect(out _);
            return 0;
        }

        private static int ClickTrayIcon(UIA3Automation automation)
        {
            GetTrayIconRect(out var trayWindow);
            SendMessage(trayWindow, 0x0401, new IntPtr(1), new IntPtr(0x0201));

            var hwnd = GetMainWindow(automation).Properties.NativeWindowHandle;
            var deadline = DateTime.UtcNow + ControlFindTimeout;
            while (!IsWindowVisible(hwnd))
            {
                if (DateTime.UtcNow >= deadline)
                {
                    throw new TimeoutException("Clicking the tray icon did not reopen Agent Redactor.");
                }
                Thread.Sleep(RetryPollIntervalMs);
            }
            return 0;
        }

        private static int Quit()
        {
            var process = Process.GetProcessesByName(ProcessName).FirstOrDefault();
            if (process != null)
            {
                try
                {
                    process.Kill();
                    process.WaitForExit(10000);
                }
                catch (Exception ex)
                {
                    Console.Error.WriteLine("WARNING: failed to kill process: " + ex.Message);
                }
            }
            return 0;
        }

        // -------------------------------------------------------------------------
        // Port / API key / master password helpers
        // -------------------------------------------------------------------------

        private static AutomationElement FindWindowButtonByName(Window window, string name, TimeSpan? timeout = null)
        {
            var effectiveTimeout = timeout ?? TimeSpan.FromSeconds(5);
            return Retry.WhileNull(() =>
                window.FindFirstDescendant(x => x.ByName(name)),
                effectiveTimeout, TimeSpan.FromMilliseconds(RetryPollIntervalMs)).Result;
        }

        private static AutomationElement FindWindowEditByName(Window window, string name, TimeSpan? timeout = null)
        {
            var effectiveTimeout = timeout ?? TimeSpan.FromSeconds(5);
            return Retry.WhileNull(() =>
                window.FindFirstDescendant(x => x.ByControlType(ControlType.Edit).And(x.ByName(name))),
                effectiveTimeout, TimeSpan.FromMilliseconds(RetryPollIntervalMs)).Result;
        }

        private static void SetEditValue(AutomationElement edit, string value)
        {
            edit.Focus();
            Thread.Sleep(50);
            try
            {
                Console.WriteLine($"DIAG SetEditValue '{edit.Name}': HasKeyboardFocus={edit.Properties.HasKeyboardFocus.ValueOrDefault}");
            }
            catch { }
            using (Keyboard.Pressing(VirtualKeyShort.CONTROL))
            {
                Keyboard.Press(VirtualKeyShort.KEY_A);
            }
            Thread.Sleep(TypeDelayMs);
            // Paste the value atomically: per-key typing can drop or double a
            // character on a busy runner, and for password boxes a mismatch is
            // indistinguishable from an empty field (the value is unreadable
            // via UIA), which then strands the flow on a validation error
            // dialog. Fall back to per-key typing only if the clipboard cannot
            // be opened.
            if (TrySetClipboardText(value))
            {
                using (Keyboard.Pressing(VirtualKeyShort.CONTROL))
                {
                    Keyboard.Press(VirtualKeyShort.KEY_V);
                }
            }
            else
            {
                Console.WriteLine("DIAG SetEditValue: clipboard unavailable, falling back to per-key typing.");
                Keyboard.Type(value);
            }
            Thread.Sleep(TypeDelayMs);
        }

        private static bool TrySetClipboardText(string text)
        {
            // The clipboard can be held briefly by another process; retry.
            for (int i = 0; i < 10; i++)
            {
                if (OpenClipboard(IntPtr.Zero))
                {
                    try
                    {
                        EmptyClipboard();
                        var hMem = GlobalAlloc(GMEM_MOVEABLE, (UIntPtr)((text.Length + 1) * 2));
                        if (hMem == IntPtr.Zero)
                        {
                            return false;
                        }
                        var ptr = GlobalLock(hMem);
                        if (ptr == IntPtr.Zero)
                        {
                            return false;
                        }
                        Marshal.Copy(text.ToCharArray(), 0, ptr, text.Length);
                        Marshal.WriteInt16(ptr, text.Length * 2, 0);
                        GlobalUnlock(hMem);
                        // On success the clipboard owns hMem.
                        return SetClipboardData(CF_UNICODETEXT, hMem) != IntPtr.Zero;
                    }
                    finally
                    {
                        CloseClipboard();
                    }
                }
                Thread.Sleep(100);
            }
            return false;
        }

        private static string DescribeForegroundWindow()
        {
            try
            {
                var fg = GetForegroundWindow();
                if (fg == IntPtr.Zero)
                {
                    return "foreground=none";
                }
                var sb = new System.Text.StringBuilder(256);
                GetWindowText(fg, sb, sb.Capacity);
                return $"foreground=0x{fg.ToInt64():X} '{sb}'";
            }
            catch { return "foreground=?"; }
        }

        private static string GetTextBlockText(AutomationElement element)
        {
            if (element == null) return "";
            try
            {
                var textPattern = element.Patterns.Text;
                if (textPattern.IsSupported)
                {
                    string t = textPattern.Pattern.DocumentRange.GetText(-1) ?? "";
                    if (!string.IsNullOrEmpty(t)) return t;
                }
            }
            catch { }
            try
            {
                return element.Properties.Name.ValueOrDefault ?? "";
            }
            catch { }
            return "";
        }

        private static string GetEditValue(AutomationElement element)
        {
            if (element == null) return "";
            try
            {
                var valuePattern = element.Patterns.Value;
                if (valuePattern.IsSupported)
                    return valuePattern.Pattern.Value ?? "";
            }
            catch { }
            try
            {
                return element.AsTextBox().Text ?? "";
            }
            catch { }
            return "";
        }

        private static int GetProxyStatus(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            var statusBlock = FindByAutomationId(window, "ProxyStatusBlock");
            string text = GetTextBlockText(statusBlock);
            Console.WriteLine($"TEXT:{text}");
            return 0;
        }

        private static int GetProfileDetails(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            var list = FindByAutomationId(window, "ProfileList").AsListBox();
            var items = list.FindAllChildren();
            string originalSelection = null;
            foreach (var item in items)
            {
                if (item.Patterns.SelectionItem.IsSupported &&
                    item.Patterns.SelectionItem.Pattern.IsSelected)
                {
                    originalSelection = item.Name;
                    break;
                }
            }

            Console.WriteLine($"COUNT:{items.Length}");
            foreach (var item in items)
            {
                if (item.Patterns.SelectionItem.IsSupported)
                    item.Patterns.SelectionItem.Pattern.Select();
                else
                    item.Click();
                Thread.Sleep(SettleDelayMs);

                var nameBox = FindByAutomationId(window, "ProfileNameBox").AsTextBox();
                var portBox = FindByAutomationId(window, "PortBox").AsTextBox();
                Console.WriteLine($"ALIAS:{nameBox.Text}|PORT:{portBox.Text}");
            }

            if (!string.IsNullOrEmpty(originalSelection))
            {
                var restore = list.FindFirstDescendant(x => x.ByName(originalSelection));
                restore?.Patterns.SelectionItem.Pattern.Select();
            }

            return 0;
        }

        private static int GetApiKeyVisibility(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            var keyBox = FindByAutomationId(window, "ApiKeyBox");
            var showCheck = FindByAutomationId(window, "ShowKeyCheck").AsCheckBox();
            bool showChecked = showCheck.IsChecked.HasValue && showCheck.IsChecked.Value;
            string visibleText = GetEditValue(keyBox);
            Console.WriteLine($"CHECKED:{showChecked}");
            Console.WriteLine($"TEXT:{visibleText}");
            return 0;
        }

        private static int ToggleShowApiKey(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            var showCheck = FindByAutomationId(window, "ShowKeyCheck").AsCheckBox();
            InvokeElement(showCheck);
            Thread.Sleep(SettleDelayMs);
            Console.WriteLine("OK");
            return 0;
        }

        private static int GetRequirePasswordState(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            ScrollToBottomWithKeyboard(window);
            var check = FindByAutomationId(window, "RequirePasswordCheck").AsCheckBox();
            Console.WriteLine($"CHECKED:{check.IsChecked == true}");
            return 0;
        }

        private static int ToggleRequirePassword(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);
            ScrollToBottomWithKeyboard(window);
            var check = FindByAutomationId(window, "RequirePasswordCheck").AsCheckBox();
            InvokeElement(check);
            Thread.Sleep(SettleDelayMs);
            Console.WriteLine("OK");
            return 0;
        }

        private static AutomationElement FindDialogEditByName(UIA3Automation automation, Window window, string name, TimeSpan timeout)
        {
            return FindDialogElement(automation, window, name, true, timeout);
        }

        private static AutomationElement FindDialogButtonByName(UIA3Automation automation, Window window, string name, TimeSpan timeout)
        {
            return FindDialogElement(automation, window, name, false, timeout);
        }

        private static AutomationElement FindDialogElement(UIA3Automation automation, Window window, string name, bool editsOnly, TimeSpan timeout)
        {
            // ContentDialogs may render as a popup that is not a descendant of
            // the main window, so after the window search, scan the desktop's
            // top-level windows one by one. Every UIA call is wrapped so a
            // single misbehaving element or window (e.g. COMException
            // E_UNEXPECTED) is treated as "not found, keep polling" instead of
            // aborting the whole search.
            var desktop = automation.GetDesktop();
            var lastLivenessLog = DateTime.MinValue;
            return Retry.WhileNull(() =>
            {
                // Log app-process liveness every ~5s while polling so the CI
                // log pinpoints when the process dies relative to the search.
                if (DateTime.UtcNow - lastLivenessLog >= TimeSpan.FromSeconds(5))
                {
                    lastLivenessLog = DateTime.UtcNow;
                    LogAgentRedactorLiveness($"dialog poll for '{name}'");
                }

                try
                {
                    var el = editsOnly
                        ? window.FindFirstDescendant(x => x.ByControlType(ControlType.Edit).And(x.ByName(name)))
                        : window.FindFirstDescendant(x => x.ByName(name));
                    if (el != null) return el;
                }
                catch { }

                AutomationElement[] topLevel;
                try { topLevel = desktop.FindAllChildren(); }
                catch { return null; }

                foreach (var top in topLevel)
                {
                    try
                    {
                        var el = editsOnly
                            ? top.FindFirstDescendant(x => x.ByControlType(ControlType.Edit).And(x.ByName(name)))
                            : top.FindFirstDescendant(x => x.ByName(name));
                        if (el != null) return el;
                    }
                    catch { }
                }
                return null;
            }, timeout, TimeSpan.FromMilliseconds(RetryPollIntervalMs)).Result;
        }

        private static void LogAgentRedactorLiveness(string context)
        {
            try
            {
                int count = Process.GetProcessesByName("AgentRedactorUI").Length;
                Console.WriteLine($"DIAG liveness: AgentRedactor processes={count} ({context})");
            }
            catch { }
        }

        private static int AgentRedactorProcessCount()
        {
            try { return Process.GetProcessesByName("AgentRedactorUI").Length; }
            catch { return -1; }
        }

        private static void DumpUiTree(UIA3Automation automation, Window window)
        {
            // Diagnostic dump for CI logs: what is actually on screen when the
            // master password dialog cannot be found. Prints structure only
            // (control types, names, ids) — never field values, so no password
            // content can leak.
            DumpEnvironmentState(automation, window);

            const int maxLines = 300;
            int lines = 0;

            try
            {
                var check = FindByAutomationId(window, "RequirePasswordCheck")?.AsCheckBox();
                Console.WriteLine($"DIAG RequirePasswordCheck.IsChecked={check?.IsChecked}");
            }
            catch (Exception ex)
            {
                Console.WriteLine($"DIAG state read failed: {ex.Message}");
            }

            AutomationElement[] topLevel;
            try { topLevel = automation.GetDesktop().FindAllChildren(); }
            catch (Exception ex)
            {
                Console.WriteLine($"DIAG desktop enumeration failed: {ex.Message}");
                return;
            }

            Console.WriteLine($"DIAG top-level windows: {topLevel.Length}");
            foreach (var top in topLevel)
            {
                if (lines >= maxLines)
                {
                    Console.WriteLine("DIAG ... output truncated ...");
                    return;
                }

                string name, className, automationId;
                try
                {
                    name = top.Properties.Name.ValueOrDefault ?? "";
                    className = top.Properties.ClassName.ValueOrDefault ?? "";
                    automationId = top.Properties.AutomationId.ValueOrDefault ?? "";
                }
                catch (Exception ex)
                {
                    Console.WriteLine($"DIAG window <unreadable: {ex.Message}>");
                    lines++;
                    continue;
                }

                Console.WriteLine($"DIAG window Name='{name}' Class='{className}' Id='{automationId}'");
                lines++;

                string haystack = name + " " + className + " " + automationId;
                bool interesting =
                    haystack.IndexOf("Agent", StringComparison.OrdinalIgnoreCase) >= 0 ||
                    haystack.IndexOf("Redactor", StringComparison.OrdinalIgnoreCase) >= 0 ||
                    haystack.IndexOf("Xaml", StringComparison.OrdinalIgnoreCase) >= 0 ||
                    haystack.IndexOf("Popup", StringComparison.OrdinalIgnoreCase) >= 0 ||
                    haystack.IndexOf("Dialog", StringComparison.OrdinalIgnoreCase) >= 0;
                if (interesting)
                {
                    DumpDescendants(top, 1, 3, ref lines, maxLines);
                }
            }
        }

        private static void DumpEnvironmentState(UIA3Automation automation, Window window)
        {
            // Distinguish the three ARM64 failure hypotheses: (a) the app
            // crashed/exited, (b) an OOBE/SCOOBE desktop took over the input
            // desktop, (c) the app window is hidden but the process is alive.

            // (a) Process state.
            try
            {
                var processes = Process.GetProcessesByName("AgentRedactorUI");
                if (processes.Length == 0)
                    Console.WriteLine("DIAG AgentRedactor processes: 0 (app exited or crashed)");
                else
                    Console.WriteLine($"DIAG AgentRedactor processes: {processes.Length}");
                foreach (var p in processes)
                {
                    try
                    {
                        string title = "";
                        try { title = p.MainWindowTitle ?? ""; } catch { }
                        string exited = "";
                        try { if (p.HasExited) exited = $" ExitCode={p.ExitCode}"; } catch { }
                        Console.WriteLine($"DIAG process Id={p.Id} Responding={p.Responding} MainWindowHandle=0x{p.MainWindowHandle.ToInt64():X} Title='{title}'{exited}");
                    }
                    catch (Exception ex)
                    {
                        Console.WriteLine($"DIAG process <unreadable: {ex.Message}>");
                    }
                }
            }
            catch (Exception ex)
            {
                Console.WriteLine($"DIAG process enumeration failed: {ex.Message}");
            }

            // Defender/SmartScreen involvement: if the app was killed by
            // SmartScreen/Smart App Control or crashed, a WerFault,
            // smartscreen, or SecurityHealth process may be around.
            try
            {
                int related = 0;
                foreach (var p in Process.GetProcesses())
                {
                    string pname;
                    try { pname = p.ProcessName ?? ""; } catch { continue; }
                    if (pname.IndexOf("WerFault", StringComparison.OrdinalIgnoreCase) < 0 &&
                        pname.IndexOf("smartscreen", StringComparison.OrdinalIgnoreCase) < 0 &&
                        pname.IndexOf("SecurityHealth", StringComparison.OrdinalIgnoreCase) < 0)
                        continue;
                    string ptitle = "";
                    try { ptitle = p.MainWindowTitle ?? ""; } catch { }
                    Console.WriteLine($"DIAG related process Name='{pname}' Id={p.Id} Title='{ptitle}'");
                    related++;
                }
                if (related == 0)
                    Console.WriteLine("DIAG related processes (WerFault/smartscreen/SecurityHealth): none");
            }
            catch (Exception ex)
            {
                Console.WriteLine($"DIAG related process enumeration failed: {ex.Message}");
            }

            // (b) Foreground window and input desktop name: an OOBE/SCOOBE
            // takeover would show a foreign foreground window and/or a
            // non-"Default" input desktop.
            try
            {
                var foreground = GetForegroundWindow();
                string foregroundTitle = "";
                if (foreground != IntPtr.Zero)
                {
                    var sb = new System.Text.StringBuilder(512);
                    if (GetWindowText(foreground, sb, sb.Capacity) > 0)
                        foregroundTitle = sb.ToString();
                }
                Console.WriteLine($"DIAG ForegroundWindow=0x{foreground.ToInt64():X} Title='{foregroundTitle}'");

                // Dump the foreground window's readable text (e.g. a SmartScreen
                // or 'Windows Security' prompt) so the CI log shows what it says.
                if (foreground != IntPtr.Zero)
                {
                    try
                    {
                        var fgElement = automation.FromHandle(foreground);
                        int fgLines = 0;
                        DumpNameBearingDescendants(fgElement, 1, 4, ref fgLines, 80);
                        if (fgLines >= 80)
                            Console.WriteLine("DIAG ... foreground text truncated ...");
                    }
                    catch (Exception ex)
                    {
                        Console.WriteLine($"DIAG foreground UIA dump failed: {ex.Message}");
                    }
                }
            }
            catch (Exception ex)
            {
                Console.WriteLine($"DIAG foreground window read failed: {ex.Message}");
            }

            try
            {
                const uint GENERIC_READ = 0x80000000;
                var inputDesktop = OpenInputDesktop(0, false, GENERIC_READ);
                if (inputDesktop == IntPtr.Zero)
                {
                    Console.WriteLine("DIAG input desktop: OpenInputDesktop failed");
                }
                else
                {
                    try
                    {
                        var name = new System.Text.StringBuilder(256);
                        string desktopName = GetUserObjectInformation(inputDesktop, 2 /* UOI_NAME */, name, name.Capacity * 2, out _)
                            ? name.ToString()
                            : "<unreadable>";
                        Console.WriteLine($"DIAG input desktop name='{desktopName}'");
                    }
                    finally
                    {
                        CloseDesktop(inputDesktop);
                    }
                }
            }
            catch (Exception ex)
            {
                Console.WriteLine($"DIAG input desktop read failed: {ex.Message}");
            }

            // (c) Win32 truth about the stored app window handle: UIA may stop
            // enumerating a window that Win32 still sees.
            try
            {
                var hwnd = window.Properties.NativeWindowHandle.ValueOrDefault;
                Console.WriteLine($"DIAG app hwnd=0x{hwnd.ToInt64():X} IsWindow={IsWindow(hwnd)} IsWindowVisible={IsWindowVisible(hwnd)} IsIconic={IsIconic(hwnd)}");
            }
            catch (Exception ex)
            {
                Console.WriteLine($"DIAG app window Win32 state read failed: {ex.Message}");
            }
        }

        private static void DumpNameBearingDescendants(AutomationElement parent, int depth, int maxDepth, ref int lines, int maxLines)
        {
            // Like DumpDescendants, but only prints elements that carry readable
            // text (non-empty Name) while still recursing through the rest.
            if (depth > maxDepth || lines >= maxLines) return;

            AutomationElement[] children;
            try { children = parent.FindAllChildren(); }
            catch { return; }

            foreach (var child in children)
            {
                if (lines >= maxLines) return;
                try
                {
                    string childName = child.Properties.Name.ValueOrDefault ?? "";
                    if (!string.IsNullOrWhiteSpace(childName))
                    {
                        string indent = new string(' ', depth * 2);
                        string childId = child.Properties.AutomationId.ValueOrDefault ?? "";
                        Console.WriteLine($"DIAG {indent}{child.ControlType} Name='{childName}' Id='{childId}'");
                        lines++;
                    }
                }
                catch { continue; }
                DumpNameBearingDescendants(child, depth + 1, maxDepth, ref lines, maxLines);
            }
        }

        private static void DumpDescendants(AutomationElement parent, int depth, int maxDepth, ref int lines, int maxLines)
        {
            if (depth > maxDepth || lines >= maxLines) return;

            AutomationElement[] children;
            try { children = parent.FindAllChildren(); }
            catch { return; }

            foreach (var child in children)
            {
                if (lines >= maxLines) return;
                try
                {
                    string indent = new string(' ', depth * 2);
                    string childName = child.Properties.Name.ValueOrDefault ?? "";
                    string childId = child.Properties.AutomationId.ValueOrDefault ?? "";
                    bool offscreen = child.Properties.IsOffscreen.ValueOrDefault;
                    Console.WriteLine($"DIAG {indent}{child.ControlType} Name='{childName}' Id='{childId}' Offscreen={offscreen}");
                    lines++;
                }
                catch { continue; }
                DumpDescendants(child, depth + 1, maxDepth, ref lines, maxLines);
            }
        }

        private static int GetContentDialogText(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);

            // ContentDialogs in WinUI 3 are rendered as popup siblings. Collect all
            // text blocks in the window and return the ones that look like dialog text.
            var textBlocks = window.FindAllDescendants(x => x.ByControlType(ControlType.Text));
            bool foundAny = false;
            foreach (var tb in textBlocks)
            {
                string text = tb.Properties.Name.ValueOrDefault;
                if (!string.IsNullOrWhiteSpace(text))
                {
                    foundAny = true;
                    Console.WriteLine($"TEXT:{text}");
                }
            }
            if (!foundAny)
                Console.WriteLine("NO_DIALOG");
            return 0;
        }

        private static int DismissContentDialog(UIA3Automation automation)
        {
            var window = PrepareWindow(automation);

            AutomationElement closeBtn = null;
            // Most validation/confirmation error dialogs use a close button named "OK".
            try { closeBtn = window.FindFirstDescendant(x => x.ByName("OK")); } catch { }
            if (closeBtn == null)
                try { closeBtn = window.FindFirstDescendant(x => x.ByAutomationId("CloseButton")); } catch { }
            if (closeBtn == null)
                try { closeBtn = window.FindFirstDescendant(x => x.ByAutomationId("PrimaryButton")); } catch { }

            if (closeBtn != null)
                InvokeElement(closeBtn);
            else
                throw new InvalidOperationException("Could not find a button to dismiss the content dialog.");

            Thread.Sleep(SettleDelayMs);
            Console.WriteLine("OK");
            return 0;
        }

        // --- Shared helpers ---

        private static int Click(UIA3Automation automation, string[] args)
        {
            string id = GetArg(args, "--id");
            if (string.IsNullOrEmpty(id)) return 1;
            var window = PrepareWindow(automation);
            var element = FindByAutomationId(window, id);
            if (element == null) throw new InvalidOperationException($"Control '{id}' not found.");
            InvokeElement(element);
            Thread.Sleep(SettleDelayMs);
            Console.WriteLine("OK");
            return 0;
        }

        private static int SelectComboItem(UIA3Automation automation, string[] args)
        {
            string id = GetArg(args, "--id");
            string itemText = GetArg(args, "--value");
            if (string.IsNullOrEmpty(id) || string.IsNullOrEmpty(itemText)) return 1;
            var window = PrepareWindow(automation);
            var comboEl = FindByAutomationId(window, id);
            if (comboEl == null) throw new InvalidOperationException($"Control '{id}' not found.");

            bool expanded = false;
            try
            {
                if (comboEl.Patterns.ExpandCollapse.IsSupported)
                {
                    comboEl.Patterns.ExpandCollapse.Pattern.Expand();
                    expanded = true;
                }
            }
            catch { }
            if (!expanded)
            {
                try { comboEl.Click(); } catch { }
            }
            Thread.Sleep(300);

            AutomationElement item = null;
            for (int attempt = 0; attempt < 20 && item == null; attempt++)
            {
                item = comboEl.FindFirstDescendant(x => x.ByControlType(ControlType.ListItem).And(x.ByName(itemText)))
                    ?? window.FindFirstDescendant(x => x.ByControlType(ControlType.ListItem).And(x.ByName(itemText)))
                    ?? automation.GetDesktop().FindFirstDescendant(x => x.ByControlType(ControlType.ListItem).And(x.ByName(itemText)));
                if (item == null) Thread.Sleep(100);
            }
            if (item == null)
            {
                var visible = window.FindAllDescendants(x => x.ByControlType(ControlType.ListItem))
                    .Take(25).Select(x => x.Name).ToArray();
                try { if (comboEl.Patterns.ExpandCollapse.IsSupported) comboEl.Patterns.ExpandCollapse.Pattern.Collapse(); } catch { }
                throw new InvalidOperationException(
                    $"Dropdown item '{itemText}' not found for '{id}'. Candidate ListItem names: {string.Join(" | ", visible)}");
            }

            if (item.Patterns.SelectionItem.IsSupported)
            {
                item.Patterns.SelectionItem.Pattern.Select();
            }
            else
            {
                item.Click();
            }
            Thread.Sleep(SettleDelayMs);
            Console.WriteLine("OK");
            return 0;
        }

        private static int SetText(UIA3Automation automation, string[] args)
        {
            string id = GetArg(args, "--id");
            string value = GetArg(args, "--value");
            if (string.IsNullOrEmpty(id) || value == null) return 1;
            var window = PrepareWindow(automation);
            var element = FindByAutomationId(window, id);
            if (element == null) throw new InvalidOperationException($"Control '{id}' not found.");
            SetTextBoxValue(element.AsTextBox(), value);
            Console.WriteLine("OK");
            return 0;
        }

        private static Window PrepareWindow(UIA3Automation automation)
        {
            var window = GetMainWindow(automation);
            if (window.FindFirstDescendant(x => x.ByAutomationId("SupportReportDescription")) == null)
                window.WaitUntilClickable(TimeSpan.FromSeconds(5));
            BringToForeground(window);
            MaximizeWindow(window);
            Thread.Sleep(WindowPrepareDelayMs);
            return window;
        }

        private static void SetCaseSensitive(Window window, bool caseSensitive)
        {
            var caseCheckElement = FindByAutomationId(window, "NewRuleCaseCheck");
            if (caseCheckElement != null)
            {
                var caseCheck = caseCheckElement.AsCheckBox();
                bool currentlyChecked = caseCheck.IsChecked.HasValue && caseCheck.IsChecked.Value;
                if (caseSensitive != currentlyChecked)
                {
                    InvokeElement(caseCheck);
                    Thread.Sleep(50);
                }
            }
        }

        private static string GetArg(string[] args, string name)
        {
            for (int i = 1; i < args.Length; i++)
            {
                if (args[i] == name && i + 1 < args.Length)
                {
                    return args[++i];
                }
            }
            return null;
        }

        private static void ParseArgs(string[] args, out string text, ref bool flag, string textArg, string flagArg)
        {
            text = null;
            for (int i = 1; i < args.Length; i++)
            {
                if (args[i] == textArg && i + 1 < args.Length)
                {
                    text = args[++i];
                }
                else if (args[i] == flagArg && i + 1 < args.Length)
                {
                    bool.TryParse(args[++i], out flag);
                }
            }
        }
    }
}
