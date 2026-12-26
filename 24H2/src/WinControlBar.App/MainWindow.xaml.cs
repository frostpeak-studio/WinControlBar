using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using WinControlBar.App.Services;
using WinControlBar.App.Views;
using Windows.Graphics;
using WinRT.Interop;

namespace WinControlBar.App;

public sealed partial class MainWindow : Window
{
    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(IntPtr hwnd);

    private readonly AppWindow _appWindow;
    private readonly TrayIconService _tray;
    private readonly TrayMenuWindow _trayMenu;
    private readonly CancellationTokenSource _openFolderCts = new();
    private EventWaitHandle? _openFolderEvent;
    private bool _reallyExiting;

    public MainWindow(bool startHidden)
    {
        InitializeComponent();

        SystemBackdrop = new MicaBackdrop();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);

        IntPtr hwnd = WindowNative.GetWindowHandle(this);
        WindowId windowId = Win32Interop.GetWindowIdFromWindow(hwnd);
        _appWindow = AppWindow.GetFromWindowId(windowId);

        var iconPath = Path.Combine(AppContext.BaseDirectory, "WinControlBar.ico");
        if (File.Exists(iconPath))
        {
            _appWindow.SetIcon(iconPath);
            TitleBarIcon.Source = new BitmapImage(new Uri(iconPath));
        }

        uint dpi = GetDpiForWindow(hwnd);
        double scale = dpi > 0 ? dpi / 96.0 : 1.0;
        var displayArea = DisplayArea.GetFromWindowId(windowId, DisplayAreaFallback.Primary);
        var work = displayArea.WorkArea;

        int targetW = (int)Math.Min(1040 * scale, work.Width * 0.88);
        int targetH = (int)Math.Min(720 * scale, work.Height * 0.88);
        targetW = Math.Max(targetW, Math.Min((int)(640 * scale), work.Width));
        targetH = Math.Max(targetH, Math.Min((int)(480 * scale), work.Height));

        int posX = work.X + (work.Width - targetW) / 2;
        int posY = work.Y + (work.Height - targetH) / 2;
        _appWindow.MoveAndResize(new RectInt32(posX, posY, targetW, targetH));

        double logicalW = targetW / scale;
        if (logicalW < 920)
        {
            NavView.IsPaneOpen = false;
        }

        _appWindow.Closing += AppWindow_Closing;

        _trayMenu = new TrayMenuWindow();
        _trayMenu.SettingsClicked += () => DispatcherQueue.TryEnqueue(ShowAndBringToFront);
        _trayMenu.ResetClicked += () => DispatcherQueue.TryEnqueue(async () =>
        {
            App.Config.Current.Enabled = true;
            App.Config.Save(notifyHook: false);
            await App.Injector.ResetAndReconnectAsync();
        });
        _trayMenu.StopAndExitClicked += () => DispatcherQueue.TryEnqueue(async () =>
        {
            await App.Injector.DetachTakeoverAsync();
            ExitApplication();
        });

        _tray = new TrayIconService(hwnd, App.Config.Current.ShowTrayIcon);
        _tray.ShowRequested += () => DispatcherQueue.TryEnqueue(ShowAndBringToFront);
        _tray.ContextMenuRequested += (x, y) => DispatcherQueue.TryEnqueue(() => _trayMenu.ShowAtCursor(x, y));

        App.Injector.NotificationRequested += OnNotificationRequested;
        App.Updater.NotificationRequested += OnUpdateNotificationRequested;
        Loc.LanguageChanged += OnLanguageChanged;
        NavView.Loaded += (_, _) => ApplyLanguage();
        ApplyLanguage();
        StartOpenFolderListener();

        if (startHidden)
        {
            _appWindow.Hide();
        }

        ContentFrame.Navigate(typeof(OverviewPage));
    }

    private void OnNotificationRequested(string title, string body) =>
        DispatcherQueue.TryEnqueue(() => _tray.ShowNotification(title, body, isWarning: true));

    private void OnUpdateNotificationRequested(string title, string body) =>
        DispatcherQueue.TryEnqueue(() => _tray.ShowNotification(title, body, isWarning: false));

    private void OnLanguageChanged() =>
        DispatcherQueue.TryEnqueue(ApplyLanguage);

    private void ApplyLanguage()
    {
        TitleBadgeText.Text = Loc.T("title_badge");
        NavOverview.Content = Loc.T("nav_overview");
        NavTiles.Content = Loc.T("nav_tiles");
        NavActions.Content = Loc.T("nav_actions");
        if (NavView.SettingsItem is NavigationViewItem settingsItem)
        {
            settingsItem.Content = Loc.T("nav_settings");
        }
        UpdateDynamicNavPaneWidth();
    }

    private void UpdateDynamicNavPaneWidth()
    {
        var labels = new[]
        {
            Loc.T("nav_overview"),
            Loc.T("nav_tiles"),
            Loc.T("nav_actions"),
            Loc.T("nav_settings")
        };
        double maxTextWidth = 0;
        var probe = new TextBlock { FontSize = 14 };
        var inf = new Windows.Foundation.Size(double.PositiveInfinity, double.PositiveInfinity);
        foreach (var text in labels)
        {
            probe.Text = text;
            probe.Measure(inf);
            if (probe.DesiredSize.Width > maxTextWidth) maxTextWidth = probe.DesiredSize.Width;
        }
        NavView.OpenPaneLength = Math.Ceiling(maxTextWidth) + 76;
    }

    private void AppWindow_Closing(AppWindow sender, AppWindowClosingEventArgs args)
    {
        if (!_reallyExiting && App.Config.Current.MinimizeToTray)
        {
            args.Cancel = true;
            _appWindow.Hide();
            return;
        }
        CleanupBeforeExit();
    }

    public void ShowAndBringToFront()
    {
        _appWindow.Show();
        Activate();
    }

    public void SetTrayIconVisible(bool visible)
    {
        _tray.SetVisible(visible);
        if (!visible) _trayMenu.HideMenu();
    }

    public void ExitApplication()
    {
        _reallyExiting = true;
        CleanupBeforeExit();
        Close();
    }

    private void StartOpenFolderListener()
    {
        try
        {
            _openFolderEvent = new EventWaitHandle(false, EventResetMode.AutoReset, "Local\\WinControlBar_OpenFolder");
            var token = _openFolderCts.Token;
            var ev = _openFolderEvent;
            _ = Task.Run(() =>
            {
                var handles = new WaitHandle[] { ev, token.WaitHandle };
                while (!token.IsCancellationRequested)
                {
                    int idx = WaitHandle.WaitAny(handles);
                    if (idx != 0) break;
                    string folderId = "";
                    try
                    {
                        string path = Path.Combine(ConfigService.DataDir, "open_folder.txt");
                        if (File.Exists(path))
                        {
                            folderId = File.ReadAllText(path).Trim();
                            File.Delete(path);
                        }
                    }
                    catch { }
                    DispatcherQueue.TryEnqueue(() => OpenFolderSettings(folderId));
                }
            });
        }
        catch { }
    }

    public void OpenFolderSettings(string folderId)
    {
        ShowAndBringToFront();
        CustomActionsPage.PendingExpandFolderId = folderId;
        if (ContentFrame.Content is CustomActionsPage cap)
        {
            NavView.SelectedItem = NavActions;
            cap.FocusFolder(folderId);
        }
        else
        {
            NavView.SelectedItem = NavActions;
            if (ContentFrame.Content is not CustomActionsPage)
            {
                ContentFrame.Navigate(typeof(CustomActionsPage));
            }
        }
    }

    private void CleanupBeforeExit()
    {
        _openFolderCts.Cancel();
        _openFolderEvent?.Dispose();
        _openFolderEvent = null;
        Loc.LanguageChanged -= OnLanguageChanged;
        App.Injector.NotificationRequested -= OnNotificationRequested;
        App.Updater.NotificationRequested -= OnUpdateNotificationRequested;
        _trayMenu.Cleanup();
        _tray.Dispose();
        App.Injector.Dispose();
    }

    private void NavView_SelectionChanged(NavigationView sender, NavigationViewSelectionChangedEventArgs args)
    {
        if (args.IsSettingsSelected)
        {
            ContentFrame.Navigate(typeof(SettingsPage));
            return;
        }

        if (args.SelectedItem is NavigationViewItem item && item.Tag is string tag)
        {
            switch (tag)
            {
                case "overview": ContentFrame.Navigate(typeof(OverviewPage)); break;
                case "tiles": ContentFrame.Navigate(typeof(TilesPage)); break;
                case "actions": ContentFrame.Navigate(typeof(CustomActionsPage)); break;
            }
        }
    }
}
