using System.Diagnostics;
using System.Runtime.InteropServices;

namespace WinControlBar.App.Services;

public sealed class HookInjectorService : IDisposable
{
    private static readonly Guid ClsidWinControlBarHook = new("C4B1A920-6E54-4B3D-9A1F-802411260001");

    private const uint WM_NULL = 0x0000;
    private const uint SMTO_BLOCK = 0x0001;
    private const uint SMTO_ABORTIFHUNG = 0x0002;
    private const uint DEVICE_NOTIFY_CALLBACK = 2;
    private const uint PBT_APMSUSPEND = 0x0004;
    private const uint PBT_APMRESUMESUSPEND = 0x0007;
    private const uint PBT_APMRESUMEAUTOMATIC = 0x0012;
    private const uint DESKTOP_READOBJECTS = 0x0001;
    private const int UOI_NAME = 2;

    private delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);
    private delegate uint DeviceNotifyCallbackRoutine(IntPtr context, uint type, IntPtr setting);

    [StructLayout(LayoutKind.Sequential)]
    private struct DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS
    {
        public DeviceNotifyCallbackRoutine Callback;
        public IntPtr Context;
    }

    [DllImport("powrprof.dll")]
    private static extern uint PowerRegisterSuspendResumeNotification(
        uint flags,
        ref DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS recipient,
        out IntPtr registrationHandle);

    [DllImport("powrprof.dll")]
    private static extern uint PowerUnregisterSuspendResumeNotification(IntPtr registrationHandle);

    [DllImport("user32.dll", SetLastError = true)]
    private static extern IntPtr OpenInputDesktop(uint dwFlags, bool fInherit, uint dwDesiredAccess);

    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool CloseDesktop(IntPtr hDesktop);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool GetUserObjectInformationW(
        IntPtr hObj, int nIndex, [Out] char[] pvInfo, uint nLength, out uint lpnLengthNeeded);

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
    private int _consecutiveAttachFailures;
    private int _diagSeq;
    private DateTime _lastHangResetUtc = DateTime.MinValue;
    private DateTime _lastResumeUtc = DateTime.MinValue;
    private volatile bool _isPowerSuspended;
    private bool _wasSessionLocked;
    private IntPtr _powerNotifyHandle;
    private DeviceNotifyCallbackRoutine? _powerCallbackKeepAlive;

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
        RegisterPowerNotifications();
    }

    private void RegisterPowerNotifications()
    {
        try
        {
            _powerCallbackKeepAlive = OnPowerEvent;
            var param = new DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS
            {
                Callback = _powerCallbackKeepAlive,
                Context = IntPtr.Zero
            };
            PowerRegisterSuspendResumeNotification(DEVICE_NOTIFY_CALLBACK, ref param, out _powerNotifyHandle);
        }
        catch { }
    }

    private uint OnPowerEvent(IntPtr context, uint type, IntPtr setting)
    {
        if (type == PBT_APMSUSPEND)
        {
            _isPowerSuspended = true;
            _consecutiveHangCount = 0;
            _consecutiveAttachFailures = 0;
        }
        else if (type == PBT_APMRESUMEAUTOMATIC || type == PBT_APMRESUMESUSPEND)
        {
            _isPowerSuspended = false;
            _lastResumeUtc = DateTime.UtcNow;
            _consecutiveHangCount = 0;
            _consecutiveAttachFailures = 0;
            _ = Task.Run(async () =>
            {
                try
                {
                    await Task.Delay(2500, _cts.Token);
                    if (_detached || _isPowerSuspended || IsSessionLocked()) return;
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
                            _configService.SignalHookReload();
                            return;
                        }
                        _attachedPid = 0;
                        _attachedProcessName = "";
                    }
                    TryAttach();
                }
                catch { }
            });
        }
        return 0;
    }

    private static bool IsSessionLocked()
    {
        IntPtr hDesk = IntPtr.Zero;
        try
        {
            hDesk = OpenInputDesktop(0, false, DESKTOP_READOBJECTS);
            if (hDesk == IntPtr.Zero) return true;
            var buf = new char[64];
            if (GetUserObjectInformationW(hDesk, UOI_NAME, buf, (uint)(buf.Length * 2), out uint needed) && needed >= 2)
            {
                int chars = (int)(needed / 2);
                string name = new string(buf, 0, Math.Min(chars, buf.Length)).TrimEnd('\0');
                return !string.Equals(name, "Default", StringComparison.OrdinalIgnoreCase);
            }
            return false;
        }
        catch
        {
            return false;
        }
        finally
        {
            if (hDesk != IntPtr.Zero) CloseDesktop(hDesk);
        }
    }

    private static bool IsProcessSuspended(Process p)
    {
        try
        {
            var threads = p.Threads;
            if (threads.Count == 0) return false;
            foreach (ProcessThread t in threads)
            {
                if (t.ThreadState != System.Diagnostics.ThreadState.Wait || t.WaitReason != ThreadWaitReason.Suspended)
                    return false;
            }
            return true;
        }
        catch
        {
            return false;
        }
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
                if (_isPowerSuspended)
                {
                    _consecutiveHangCount = 0;
                    continue;
                }

                bool locked = IsSessionLocked();
                if (locked)
                {
                    _wasSessionLocked = true;
                    _consecutiveHangCount = 0;
                    continue;
                }
                if (_wasSessionLocked)
                {
                    _wasSessionLocked = false;
                    _lastResumeUtc = DateTime.UtcNow;
                    _consecutiveHangCount = 0;
                    _consecutiveAttachFailures = 0;
                    if (_attachedPid > 0) _configService.SignalHookReload();
                }

                CheckExplorerCrashGuard();
                if (_detached) continue;

                if (_attachedPid > 0)
                {
                    bool alive = false;
                    bool suspended = false;
                    try
                    {
                        using var p = Process.GetProcessById(_attachedPid);
                        alive = !p.HasExited;
                        if (alive) suspended = IsProcessSuspended(p);
                    }
                    catch { }

                    if (alive)
                    {
                        bool inResumeGrace = (DateTime.UtcNow - _lastResumeUtc).TotalSeconds < 15.0;
                        if (_configService.Current.Enabled && !_suppressCrashCheck &&
                            !suspended && !inResumeGrace &&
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

                if (!TryAttach())
                {
                    _consecutiveAttachFailures++;
                    if (_configService.Current.Enabled && !_suppressCrashCheck &&
                        _consecutiveAttachFailures >= 3 &&
                        (DateTime.UtcNow - _lastHangResetUtc).TotalSeconds >= 30.0)
                    {
                        _consecutiveAttachFailures = 0;
                        _lastHangResetUtc = DateTime.UtcNow;
                        await ResetAndReconnectAsync();
                    }
                }
                else
                {
                    _consecutiveAttachFailures = 0;
                }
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
        if (IsProcessSuspended(target)) return false;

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
            int mySession = Process.GetCurrentProcess().SessionId;
            var procs = Process.GetProcessesByName(name);
            Process? chosen = null;
            foreach (var p in procs)
            {
                try
                {
                    if (chosen == null && !p.HasExited && p.SessionId == mySession)
                    {
                        chosen = p;
                        continue;
                    }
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
        if (_powerNotifyHandle != IntPtr.Zero)
        {
            try { PowerUnregisterSuspendResumeNotification(_powerNotifyHandle); } catch { }
            _powerNotifyHandle = IntPtr.Zero;
        }
        _cts.Cancel();
        _timer.Dispose();
        _cts.Dispose();
    }
}
