using System.Diagnostics;
using System.Runtime.InteropServices;

namespace WinControlBar.App.Services;

public sealed class HookInjectorService : IDisposable
{
    private static readonly Guid ClsidWinControlBarHook = new("C4B1A920-6E54-4B3D-9A1F-802411260001");

    private const uint WM_NULL = 0x0000;
    private const uint SMTO_BLOCK = 0x0001;
    private const uint SMTO_ABORTIFHUNG = 0x0002;

    private delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

    [DllImport("user32.dll")]
    private static extern bool EnumWindows(EnumWindowsProc lpEnumFunc, IntPtr lParam);

    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

    [DllImport("user32.dll")]
    private static extern bool IsWindowVisible(IntPtr hWnd);

    [DllImport("user32.dll")]
    private static extern bool IsWindow(IntPtr hWnd);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr FindWindowW(string? lpClassName, string? lpWindowName);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetClassNameW(IntPtr hWnd, [Out] char[] lpClassName, int nMaxCount);

    [DllImport("user32.dll")]
    private static extern bool IsHungAppWindow(IntPtr hWnd);

    [DllImport("user32.dll", SetLastError = true)]
    private static extern IntPtr SendMessageTimeoutW(
        IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam,
        uint fuFlags, uint uTimeout, out IntPtr lpdwResult);

    [DllImport("Windows.UI.Xaml.dll", CharSet = CharSet.Unicode)]
    private static extern int InitializeXamlDiagnosticsEx(
        string endPointName,
        uint pid,
        string wszDllXamlDiagnostics,
        string wszTAPDllName,
        Guid tapClsid,
        string wszInitializationData);

    private readonly ConfigService _configService;
    private readonly PeriodicTimer _timer = new(TimeSpan.FromMilliseconds(3000));
    private readonly CancellationTokenSource _cts = new();
    private int _attachedPid;
    private string _attachedProcessName = "";
    private string _statusMessage = Loc.T("status_waiting");
    private IntPtr _cachedTargetHwnd;
    private int _cachedTargetPid;

    private int _lastExplorerPid;
    private readonly List<DateTime> _explorerRestarts = new();
    private bool _suppressCrashCheck;
    private bool _detached;
    private int _consecutiveHangCount;
    private DateTime _lastHangResetUtc = DateTime.MinValue;

    public bool IsConnected => _attachedPid > 0;
    public int AttachedPid => _attachedPid;
    public string AttachedProcessName => _attachedProcessName;
    public string StatusMessage => _statusMessage;

    public event Action? StatusChanged;
    public event Action<string, string>? NotificationRequested;

    public HookInjectorService(ConfigService configService)
    {
        _configService = configService;
        _lastExplorerPid = GetExplorerPid();
        Loc.LanguageChanged += RefreshLocalizedStatus;
    }

    public string HookDllPath => Path.Combine(AppContext.BaseDirectory, "WinControlBar.Hook.dll");

    public void StartWatching()
    {
        _ = Task.Run(WatchLoopAsync);
    }

    private void RefreshLocalizedStatus()
    {
        if (_detached)
            UpdateStatus(Loc.T("status_detached"));
        else if (_attachedPid > 0)
            UpdateStatus(string.Format(Loc.T("status_connected"), _attachedProcessName, _attachedPid));
        else
            UpdateStatus(Loc.T("status_waiting"));
    }

    public void ResumeFromDetached()
    {
        if (!_detached) return;
        _detached = false;
        _ = Task.Run(() => TryAttach());
    }

    public async Task DetachTakeoverAsync()
    {
        _suppressCrashCheck = true;
        _detached = true;
        _configService.Current.Enabled = false;
        _configService.Save(notifyHook: true);

        int oldPid = _attachedPid;
        _attachedPid = 0;
        _attachedProcessName = "";

        try
        {
            if (oldPid > 0)
            {
                try
                {
                    var old = Process.GetProcessById(oldPid);
                    if (!old.HasExited) old.Kill(false);
                }
                catch { }
            }
            else
            {
                foreach (var name in new[] { "ShellExperienceHost" })
                {
                    foreach (var p in Process.GetProcessesByName(name))
                    {
                        try { p.Kill(false); } catch { }
                    }
                }
            }
        }
        catch { }

        await Task.Delay(300);
        UpdateStatus(Loc.T("status_detached"));
        _suppressCrashCheck = false;
    }

    private void CheckExplorerCrashGuard()
    {
        if (_suppressCrashCheck || !_configService.Current.Enabled)
        {
            _lastExplorerPid = GetExplorerPid();
            return;
        }

        int curPid = GetExplorerPid();
        if (curPid <= 0) return;

        if (_lastExplorerPid > 0 && curPid != _lastExplorerPid)
        {
            var now = DateTime.UtcNow;
            _explorerRestarts.RemoveAll(t => (now - t).TotalSeconds > 30.0);
            _explorerRestarts.Add(now);

            if (_explorerRestarts.Count >= 2)
            {
                _explorerRestarts.Clear();
                _configService.Current.Enabled = false;
                _configService.Save(notifyHook: true);
                NotificationRequested?.Invoke(Loc.T("crash_title"), Loc.T("crash_body"));
            }
        }
        _lastExplorerPid = curPid;
    }

    private async Task WatchLoopAsync()
    {
        TryAttach();
        try
        {
            while (await _timer.WaitForNextTickAsync(_cts.Token))
            {
                CheckExplorerCrashGuard();
                if (_detached) continue;

                if (_attachedPid > 0)
                {
                    bool alive = false;
                    try
                    {
                        using var p = Process.GetProcessById(_attachedPid);
                        alive = !p.HasExited;
                    }
                    catch { }

                    if (alive)
                    {
                        if (_configService.Current.Enabled && !_suppressCrashCheck &&
                            (DateTime.UtcNow - _lastHangResetUtc).TotalSeconds >= 15.0 &&
                            IsProcessWindowHung(_attachedPid))
                        {
                            _consecutiveHangCount++;
                            if (_consecutiveHangCount >= 2)
                            {
                                _consecutiveHangCount = 0;
                                _lastHangResetUtc = DateTime.UtcNow;
                                await ResetAndReconnectAsync();
                            }
                        }
                        else
                        {
                            _consecutiveHangCount = 0;
                        }
                        continue;
                    }

                    _consecutiveHangCount = 0;
                    _attachedPid = 0;
                    _attachedProcessName = "";
                    UpdateStatus(Loc.T("status_restarting"));
                }
                TryAttach();
            }
        }
        catch (OperationCanceledException) { }
    }

    public bool TryAttach()
    {
        if (!File.Exists(HookDllPath))
        {
            UpdateStatus(string.Format(Loc.T("status_missing_dll"), Path.GetFileName(HookDllPath)));
            return false;
        }

        using Process? target = FindTargetProcess("ShellExperienceHost");
        if (target == null)
        {
            UpdateStatus(Loc.T("status_no_target"));
            return false;
        }

        if (_attachedPid == target.Id) return true;

        try
        {
            int hr = InitializeXamlDiagnosticsEx(
                "VisualDiagConnection1",
                (uint)target.Id,
                "",
                HookDllPath,
                ClsidWinControlBarHook,
                ConfigService.DataDir);

            if (hr == 0)
            {
                _attachedPid = target.Id;
                _attachedProcessName = target.ProcessName + ".exe";
                UpdateStatus(string.Format(Loc.T("status_connected"), _attachedProcessName, _attachedPid));
                _configService.SignalHookReload();
                return true;
            }

            UpdateStatus(string.Format(Loc.T("status_failed"), target.ProcessName + ".exe", hr));
            return false;
        }
        catch (Exception ex)
        {
            UpdateStatus(string.Format(Loc.T("status_exception"), ex.Message));
            return false;
        }
    }

    public async Task ResetAndReconnectAsync()
    {
        _suppressCrashCheck = true;
        _detached = false;
        UpdateStatus(Loc.T("status_resetting"));
        int oldPid = _attachedPid;
        _attachedPid = 0;
        _attachedProcessName = "";

        try
        {
            if (oldPid > 0)
            {
                try
                {
                    var old = Process.GetProcessById(oldPid);
                    if (!old.HasExited) old.Kill(false);
                }
                catch { }
            }
            else
            {
                foreach (var name in new[] { "ShellExperienceHost" })
                {
                    foreach (var p in Process.GetProcessesByName(name))
                    {
                        try { p.Kill(false); } catch { }
                    }
                }
            }
        }
        catch { }

        await Task.Delay(700);
        for (int i = 0; i < 6; i++)
        {
            await Task.Delay(500);
            if (TryAttach()) break;
        }
        _suppressCrashCheck = false;
    }

    public static void OpenControlCenter()
    {
        try
        {
            Process.Start(new ProcessStartInfo("ms-actioncenter:controlcenter//") { UseShellExecute = true });
        }
        catch { }
    }

    private bool IsProcessWindowHung(int pid)
    {
        try
        {
            IntPtr targetHwnd = IntPtr.Zero;
            if (_cachedTargetPid == pid && _cachedTargetHwnd != IntPtr.Zero && IsWindow(_cachedTargetHwnd))
            {
                GetWindowThreadProcessId(_cachedTargetHwnd, out uint cachedPid);
                if (cachedPid == (uint)pid) targetHwnd = _cachedTargetHwnd;
            }

            if (targetHwnd == IntPtr.Zero)
            {
                IntPtr coreHwnd = IntPtr.Zero;
                IntPtr fallbackHwnd = IntPtr.Zero;
                var clsBuf = new char[128];
                EnumWindows((hWnd, _) =>
                {
                    GetWindowThreadProcessId(hWnd, out uint winPid);
                    if (winPid == (uint)pid)
                    {
                        int len = GetClassNameW(hWnd, clsBuf, clsBuf.Length);
                        string cls = len > 0 ? new string(clsBuf, 0, len) : "";
                        if (cls.Equals("Windows.UI.Core.CoreWindow", StringComparison.OrdinalIgnoreCase) || IsWindowVisible(hWnd))
                        {
                            coreHwnd = hWnd;
                            return false;
                        }
                        if (fallbackHwnd == IntPtr.Zero) fallbackHwnd = hWnd;
                    }
                    return true;
                }, IntPtr.Zero);

                targetHwnd = coreHwnd != IntPtr.Zero ? coreHwnd : fallbackHwnd;
                _cachedTargetHwnd = targetHwnd;
                _cachedTargetPid = pid;
            }

            if (targetHwnd == IntPtr.Zero) return false;
            if (IsHungAppWindow(targetHwnd)) return true;

            IntPtr res = SendMessageTimeoutW(
                targetHwnd, WM_NULL, IntPtr.Zero, IntPtr.Zero,
                SMTO_ABORTIFHUNG | SMTO_BLOCK, 1500, out _);
            return res == IntPtr.Zero;
        }
        catch
        {
            return false;
        }
    }

    private static int GetExplorerPid()
    {
        try
        {
            IntPtr trayHwnd = FindWindowW("Shell_TrayWnd", null);
            if (trayHwnd != IntPtr.Zero)
            {
                GetWindowThreadProcessId(trayHwnd, out uint trayPid);
                if (trayPid != 0) return (int)trayPid;
            }

            var procs = Process.GetProcessesByName("explorer");
            int pid = 0;
            foreach (var p in procs)
            {
                try
                {
                    if (pid == 0 && !p.HasExited) pid = p.Id;
                }
                catch { }
                finally { p.Dispose(); }
            }
            return pid;
        }
        catch { return 0; }
    }

    private static Process? FindTargetProcess(string name)
    {
        try
        {
            var procs = Process.GetProcessesByName(name);
            Process? chosen = null;
            foreach (var p in procs)
            {
                try
                {
                    if (chosen == null && !p.HasExited) { chosen = p; continue; }
                }
                catch { }
                p.Dispose();
            }
            return chosen;
        }
        catch { return null; }
    }

    private void UpdateStatus(string msg)
    {
        if (_statusMessage == msg) return;
        _statusMessage = msg;
        StatusChanged?.Invoke();
    }

    public void Dispose()
    {
        Loc.LanguageChanged -= RefreshLocalizedStatus;
        _cts.Cancel();
        _timer.Dispose();
        _cts.Dispose();
    }
}
