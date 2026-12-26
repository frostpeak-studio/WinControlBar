using System.Runtime.InteropServices;

namespace WinControlBar.App.Services;

public sealed class TrayIconService : IDisposable
{
    private const int WM_APP = 0x8000;
    private const int WM_TRAYICON = WM_APP + 101;
    private const int WM_LBUTTONDBLCLK = 0x0203;
    private const int WM_RBUTTONUP = 0x0205;
    private const int WM_LBUTTONUP = 0x0202;

    private const uint NIF_MESSAGE = 0x00000001;
    private const uint NIF_ICON = 0x00000002;
    private const uint NIF_TIP = 0x00000004;
    private const uint NIF_INFO = 0x00000010;
    private const uint NIIF_INFO = 0x00000001;
    private const uint NIIF_WARNING = 0x00000002;
    private const uint NIM_ADD = 0x00000000;
    private const uint NIM_MODIFY = 0x00000001;
    private const uint NIM_DELETE = 0x00000002;

    private const uint IMAGE_ICON = 1;
    private const uint LR_LOADFROMFILE = 0x0010;

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct NOTIFYICONDATAW
    {
        public uint cbSize;
        public IntPtr hWnd;
        public uint uID;
        public uint uFlags;
        public uint uCallbackMessage;
        public IntPtr hIcon;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
        public string szTip;
        public uint dwState;
        public uint dwStateMask;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)]
        public string szInfo;
        public uint uTimeoutOrVersion;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 64)]
        public string szInfoTitle;
        public uint dwInfoFlags;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct POINT { public int X; public int Y; }

    private delegate IntPtr SubclassProc(IntPtr hWnd, uint uMsg, IntPtr wParam, IntPtr lParam, UIntPtr uIdSubclass, UIntPtr dwRefData);

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    private static extern bool Shell_NotifyIconW(uint dwMessage, ref NOTIFYICONDATAW lpData);

    [DllImport("user32.dll")]
    private static extern IntPtr LoadIconW(IntPtr hInstance, IntPtr lpIconName);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr LoadImageW(IntPtr hInst, string name, uint type, int cx, int cy, uint fuLoad);

    [DllImport("user32.dll")]
    private static extern bool DestroyIcon(IntPtr hIcon);

    [DllImport("user32.dll")]
    private static extern bool GetCursorPos(out POINT lpPoint);

    [DllImport("comctl32.dll")]
    private static extern bool SetWindowSubclass(IntPtr hWnd, SubclassProc pfnSubclass, UIntPtr uIdSubclass, UIntPtr dwRefData);

    [DllImport("comctl32.dll")]
    private static extern bool RemoveWindowSubclass(IntPtr hWnd, SubclassProc pfnSubclass, UIntPtr uIdSubclass);

    [DllImport("comctl32.dll")]
    private static extern IntPtr DefSubclassProc(IntPtr hWnd, uint uMsg, IntPtr wParam, IntPtr lParam);

    private readonly IntPtr _hwnd;
    private readonly SubclassProc _subclassDelegate;
    private IntPtr _customIcon;
    private IntPtr _hIcon;
    private bool _added;

    public event Action? ShowRequested;
    public event Action<int, int>? ContextMenuRequested;

    public TrayIconService(IntPtr hwnd, bool initiallyVisible)
    {
        _hwnd = hwnd;
        _subclassDelegate = WndProc;
        SetWindowSubclass(_hwnd, _subclassDelegate, 1, UIntPtr.Zero);

        var iconPath = Path.Combine(AppContext.BaseDirectory, "WinControlBar.ico");
        if (File.Exists(iconPath))
        {
            _customIcon = LoadImageW(IntPtr.Zero, iconPath, IMAGE_ICON, 32, 32, LR_LOADFROMFILE);
        }
        _hIcon = _customIcon != IntPtr.Zero ? _customIcon : LoadIconW(IntPtr.Zero, (IntPtr)32512);

        SetVisible(initiallyVisible);
        Loc.LanguageChanged += UpdateTooltip;
    }

    public void SetVisible(bool visible)
    {
        if (visible && !_added)
        {
            var nid = new NOTIFYICONDATAW
            {
                cbSize = (uint)Marshal.SizeOf<NOTIFYICONDATAW>(),
                hWnd = _hwnd,
                uID = 1,
                uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP,
                uCallbackMessage = WM_TRAYICON,
                hIcon = _hIcon,
                szTip = Loc.T("tray_tip")
            };
            _added = Shell_NotifyIconW(NIM_ADD, ref nid);
        }
        else if (!visible && _added)
        {
            var nid = new NOTIFYICONDATAW
            {
                cbSize = (uint)Marshal.SizeOf<NOTIFYICONDATAW>(),
                hWnd = _hwnd,
                uID = 1
            };
            Shell_NotifyIconW(NIM_DELETE, ref nid);
            _added = false;
        }
    }

    private void UpdateTooltip()
    {
        if (!_added) return;
        var nid = new NOTIFYICONDATAW
        {
            cbSize = (uint)Marshal.SizeOf<NOTIFYICONDATAW>(),
            hWnd = _hwnd,
            uID = 1,
            uFlags = NIF_TIP,
            szTip = Loc.T("tray_tip")
        };
        Shell_NotifyIconW(NIM_MODIFY, ref nid);
    }

    public void ShowNotification(string title, string body, bool isWarning = true)
    {
        bool tempAdded = false;
        if (!_added)
        {
            SetVisible(true);
            tempAdded = _added;
        }
        if (!_added) return;

        var nid = new NOTIFYICONDATAW
        {
            cbSize = (uint)Marshal.SizeOf<NOTIFYICONDATAW>(),
            hWnd = _hwnd,
            uID = 1,
            uFlags = NIF_INFO,
            szInfoTitle = title.Length > 63 ? title[..63] : title,
            szInfo = body.Length > 255 ? body[..255] : body,
            dwInfoFlags = isWarning ? NIIF_WARNING : NIIF_INFO
        };
        Shell_NotifyIconW(NIM_MODIFY, ref nid);

        if (tempAdded)
        {
            _ = Task.Run(async () =>
            {
                await Task.Delay(6000);
                if (!App.Config.Current.ShowTrayIcon) SetVisible(false);
            });
        }
    }

    private IntPtr WndProc(IntPtr hWnd, uint uMsg, IntPtr wParam, IntPtr lParam, UIntPtr uIdSubclass, UIntPtr dwRefData)
    {
        if (uMsg == WM_TRAYICON)
        {
            int evt = (int)lParam.ToInt64() & 0xFFFF;
            if (evt == WM_LBUTTONDBLCLK || evt == WM_LBUTTONUP)
            {
                ShowRequested?.Invoke();
            }
            else if (evt == WM_RBUTTONUP)
            {
                GetCursorPos(out var pt);
                ContextMenuRequested?.Invoke(pt.X, pt.Y);
            }
            return IntPtr.Zero;
        }
        return DefSubclassProc(hWnd, uMsg, wParam, lParam);
    }

    public void Dispose()
    {
        Loc.LanguageChanged -= UpdateTooltip;
        SetVisible(false);
        RemoveWindowSubclass(_hwnd, _subclassDelegate, 1);
        if (_customIcon != IntPtr.Zero)
        {
            DestroyIcon(_customIcon);
            _customIcon = IntPtr.Zero;
        }
    }
}
