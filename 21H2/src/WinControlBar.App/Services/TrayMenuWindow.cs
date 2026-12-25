using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Windows.Foundation;
using Windows.Graphics;
using WinRT.Interop;

namespace WinControlBar.App.Services;

public sealed class TrayMenuWindow : Window
{
    private const int GWL_EXSTYLE = -20;
    private const int WS_EX_TOOLWINDOW = 0x00000080;
    private const int WS_EX_LAYERED = 0x00080000;
    private const uint LWA_ALPHA = 0x00000002;

    [StructLayout(LayoutKind.Sequential)]
    private struct POINT { public int X; public int Y; }

    [DllImport("user32.dll", EntryPoint = "GetWindowLongPtrW")]
    private static extern IntPtr GetWindowLongPtr(IntPtr hWnd, int nIndex);

    [DllImport("user32.dll", EntryPoint = "SetWindowLongPtrW")]
    private static extern IntPtr SetWindowLongPtr(IntPtr hWnd, int nIndex, IntPtr dwNewLong);

    [DllImport("user32.dll")]
    private static extern bool SetLayeredWindowAttributes(IntPtr hwnd, uint crKey, byte bAlpha, uint dwFlags);

    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    private static extern bool ScreenToClient(IntPtr hWnd, ref POINT lpPoint);

    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(IntPtr hwnd);

    private readonly AppWindow _appWindow;
    private readonly IntPtr _hwnd;
    private readonly Grid _anchor;
    private readonly MenuFlyout _flyout;
    private readonly MenuFlyoutItem _settingsItem;
    private readonly MenuFlyoutItem _resetItem;
    private readonly MenuFlyoutItem _stopExitItem;

    public event Action? SettingsClicked;
    public event Action? ResetClicked;
    public event Action? StopAndExitClicked;

    public TrayMenuWindow()
    {
        _hwnd = WindowNative.GetWindowHandle(this);
        var windowId = Win32Interop.GetWindowIdFromWindow(_hwnd);
        _appWindow = AppWindow.GetFromWindowId(windowId);
        _appWindow.IsShownInSwitchers = false;

        if (_appWindow.Presenter is OverlappedPresenter presenter)
        {
            presenter.SetBorderAndTitleBar(false, false);
            presenter.IsAlwaysOnTop = true;
            presenter.IsResizable = false;
            presenter.IsMaximizable = false;
            presenter.IsMinimizable = false;
        }

        IntPtr exStyle = GetWindowLongPtr(_hwnd, GWL_EXSTYLE);
        SetWindowLongPtr(_hwnd, GWL_EXSTYLE, (IntPtr)(exStyle.ToInt64() | WS_EX_TOOLWINDOW | WS_EX_LAYERED));
        SetLayeredWindowAttributes(_hwnd, 0, 0, LWA_ALPHA);

        _anchor = new Grid
        {
            HorizontalAlignment = HorizontalAlignment.Stretch,
            VerticalAlignment = VerticalAlignment.Stretch
        };
        Content = _anchor;

        _settingsItem = new MenuFlyoutItem { Icon = new FontIcon { Glyph = "\uE713" } };
        _settingsItem.Click += (_, _) => SettingsClicked?.Invoke();

        _resetItem = new MenuFlyoutItem { Icon = new FontIcon { Glyph = "\uE72C" } };
        _resetItem.Click += (_, _) => ResetClicked?.Invoke();

        _stopExitItem = new MenuFlyoutItem { Icon = new FontIcon { Glyph = "\uE7E8" } };
        _stopExitItem.Click += (_, _) => StopAndExitClicked?.Invoke();

        _flyout = new MenuFlyout
        {
            ShouldConstrainToRootBounds = false
        };
        _flyout.Items.Add(_settingsItem);
        _flyout.Items.Add(_resetItem);
        _flyout.Items.Add(new MenuFlyoutSeparator());
        _flyout.Items.Add(_stopExitItem);

        _flyout.Closed += (_, _) => HideMenu();

        ApplyLanguage();
        Loc.LanguageChanged += OnLanguageChanged;
        _appWindow.Hide();
    }

    private void OnLanguageChanged() => DispatcherQueue.TryEnqueue(ApplyLanguage);

    private void ApplyLanguage()
    {
        _settingsItem.Text = Loc.T("tray_settings");
        _resetItem.Text = Loc.T("tray_reset");
        _stopExitItem.Text = Loc.T("tray_stop_exit");
    }

    public void ShowAtCursor(int cursorX, int cursorY)
    {
        ApplyLanguage();

        _appWindow.Move(new PointInt32(cursorX, cursorY));
        _appWindow.Show();
        SetForegroundWindow(_hwnd);
        Activate();

        DispatcherQueue.TryEnqueue(() =>
        {
            try
            {
                var pt = new POINT { X = cursorX, Y = cursorY };
                ScreenToClient(_hwnd, ref pt);
                uint dpi = GetDpiForWindow(_hwnd);
                double scale = dpi > 0 ? dpi / 96.0 : 1.0;

                _flyout.ShowAt(_anchor, new FlyoutShowOptions
                {
                    Position = new Point(pt.X / scale, pt.Y / scale),
                    ShowMode = FlyoutShowMode.Standard
                });
            }
            catch { }
        });
    }

    public void HideMenu()
    {
        try { _flyout.Hide(); } catch { }
        try { _appWindow.Hide(); } catch { }
    }

    public void Cleanup()
    {
        Loc.LanguageChanged -= OnLanguageChanged;
        try { _flyout.Hide(); } catch { }
        try { Close(); } catch { }
    }
}
