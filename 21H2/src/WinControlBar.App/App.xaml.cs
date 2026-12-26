using System.Runtime.InteropServices;
using Microsoft.UI.Xaml;
using WinControlBar.App.Services;

namespace WinControlBar.App;

public partial class App : Application
{
    private const int SW_SHOW = 5;
    private const int SW_RESTORE = 9;

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr FindWindowW(string? lpClassName, string? lpWindowName);

    [DllImport("user32.dll")]
    private static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);

    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(IntPtr hWnd);

    private static Mutex? _singleInstanceMutex;

    public static ConfigService Config { get; private set; } = null!;
    public static HookInjectorService Injector { get; private set; } = null!;
    public static UpdateService Updater { get; private set; } = null!;
    public static MainWindow? MainWindowInstance { get; private set; }

    public App()
    {
        _singleInstanceMutex = new Mutex(true, "Local\\WinControlBar_SingleInstance", out bool createdNew);
        if (!createdNew)
        {
            IntPtr existing = FindWindowW(null, "WinControlBar");
            if (existing != IntPtr.Zero)
            {
                ShowWindow(existing, SW_SHOW);
                ShowWindow(existing, SW_RESTORE);
                SetForegroundWindow(existing);
            }
            Environment.Exit(0);
            return;
        }

        InitializeComponent();
        Config = new ConfigService();
        Loc.SetLanguage(Config.Current.Language, raiseEvent: false);
        Injector = new HookInjectorService(Config);
        Updater = new UpdateService(Config);
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        bool startInBackground = Environment.GetCommandLineArgs()
            .Any(a => string.Equals(a, "--background", StringComparison.OrdinalIgnoreCase));

        MainWindowInstance = new MainWindow(startInBackground);
        Injector.StartWatching();
        Updater.StartBackgroundCheckIfDue();

        if (!startInBackground)
        {
            MainWindowInstance.Activate();
        }
    }
}
