using System.Collections.ObjectModel;
using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using WinControlBar.App.Services;

namespace WinControlBar.App.Views;

public sealed class PreviewTileItem
{
    public string Id { get; init; } = "";
    public string Title { get; init; } = "";
    public string Glyph { get; init; } = "\uE713";
    public ImageSource? CustomImageSource { get; init; }
    public Visibility GlyphVisibility => CustomImageSource == null ? Visibility.Visible : Visibility.Collapsed;
    public Visibility ImageVisibility => CustomImageSource != null ? Visibility.Visible : Visibility.Collapsed;
    public bool IsCustom { get; init; }
    public Brush TileBackground { get; init; } = null!;
    public Brush TileBorderBrush { get; init; } = null!;
    public Brush IconForeground { get; init; } = null!;
}

public sealed partial class OverviewPage : Page
{
    private readonly ObservableCollection<PreviewTileItem> _previewItems = new();
    private bool _initializing;
    private bool _isCompactLayout;
    private bool _savingOrder;

    public OverviewPage()
    {
        InitializeComponent();
        PreviewGridView.ItemsSource = _previewItems;
        Loaded += OverviewPage_Loaded;
        Unloaded += OverviewPage_Unloaded;
        ActualThemeChanged += (_, _) => BuildPreview();
    }

    private void OverviewPage_Loaded(object sender, RoutedEventArgs e)
    {
        App.Injector.StatusChanged += OnInjectorStatusChanged;
        App.Config.ConfigChanged += OnConfigChanged;
        Loc.LanguageChanged += OnLanguageChanged;
        UpdateResponsiveLayout(ActualWidth);
        ApplyLanguage();
        RefreshUI();
    }

    private void OverviewPage_Unloaded(object sender, RoutedEventArgs e)
    {
        App.Injector.StatusChanged -= OnInjectorStatusChanged;
        App.Config.ConfigChanged -= OnConfigChanged;
        Loc.LanguageChanged -= OnLanguageChanged;
    }

    private void OnLanguageChanged() => DispatcherQueue.TryEnqueue(() =>
    {
        ApplyLanguage();
        RefreshUI();
    });

    private void ApplyLanguage()
    {
        OvTitleText.Text = Loc.T("ov_title");
        OvDescText.Text = Loc.T("ov_desc");
        OvEnableTitleText.Text = Loc.T("ov_enable_title");
        OvEnableDescText.Text = Loc.T("ov_enable_desc");
        OvEngineTitleText.Text = Loc.T("ov_engine_title");
        OvOpenCcText.Text = Loc.T("ov_open_cc");
        ResetHookBtn.Content = Loc.T("ov_reset_hook");
        DetachHookBtn.Content = Loc.T("ov_detach_hook");
        OvPreviewTitleText.Text = Loc.T("ov_preview_title");
        OvPreviewDescText.Text = Loc.T("ov_preview_desc");
        UpdateCompatWarning();
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct OSVERSIONINFOW
    {
        public uint dwOSVersionInfoSize;
        public uint dwMajorVersion;
        public uint dwMinorVersion;
        public uint dwBuildNumber;
        public uint dwPlatformId;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
        public string szCSDVersion;
    }

    [DllImport("ntdll.dll")]
    private static extern int RtlGetVersion(ref OSVERSIONINFOW versionInfo);

    private static (uint major, uint build) GetRealWindowsVersion()
    {
        var info = new OSVERSIONINFOW { dwOSVersionInfoSize = (uint)Marshal.SizeOf<OSVERSIONINFOW>() };
        if (RtlGetVersion(ref info) == 0)
        {
            return (info.dwMajorVersion, info.dwBuildNumber);
        }
        var v = Environment.OSVersion.Version;
        return ((uint)v.Major, (uint)v.Build);
    }

    private void UpdateCompatWarning()
    {
        var (major, build) = GetRealWindowsVersion();

        bool inRange = major == 10 && build >= 22000 && build < 26100;

        if (inRange)
        {
            CompatWarningBar.IsOpen = false;
            return;
        }

        CompatWarningBar.Title = Loc.T("ov_compat_title");
        CompatWarningBar.Message = Loc.T("ov_compat_out_of_range");
        CompatWarningBar.IsOpen = true;
    }

    private void Page_SizeChanged(object sender, SizeChangedEventArgs e)
    {
        UpdateResponsiveLayout(e.NewSize.Width);
    }

    private void UpdateResponsiveLayout(double width)
    {
        bool compact = width < 760;
        if (compact == _isCompactLayout && width > 0) return;
        _isCompactLayout = compact;

        if (compact)
        {
            PreviewCol.Width = new GridLength(0);
            Grid.SetRow(PreviewSection, 1);
            Grid.SetColumn(PreviewSection, 0);
            Grid.SetColumnSpan(ControlsSection, 2);
            Grid.SetColumnSpan(PreviewSection, 2);
            PreviewSection.HorizontalAlignment = HorizontalAlignment.Left;
        }
        else
        {
            PreviewCol.Width = new GridLength(356);
            Grid.SetRow(PreviewSection, 0);
            Grid.SetColumn(PreviewSection, 1);
            Grid.SetColumnSpan(ControlsSection, 1);
            Grid.SetColumnSpan(PreviewSection, 1);
            PreviewSection.HorizontalAlignment = HorizontalAlignment.Stretch;
        }
    }

    private void OnInjectorStatusChanged() => DispatcherQueue.TryEnqueue(RefreshStatus);
    private void OnConfigChanged()
    {
        if (_savingOrder) return;
        DispatcherQueue.TryEnqueue(RefreshUI);
    }

    private void RefreshStatus()
    {
        StatusText.Text = App.Injector.StatusMessage;
        StatusDot.Fill = new SolidColorBrush(App.Injector.IsConnected ? Colors.LimeGreen : Colors.Orange);
    }

    private void RefreshUI()
    {
        _initializing = true;
        MasterToggle.IsOn = App.Config.Current.Enabled;
        _initializing = false;

        RefreshStatus();
        BuildPreview();
    }

    private void BuildPreview()
    {
        var cfg = App.Config.Current;
        var allTiles = App.Config.GetMergedTiles();
        var hidden = new HashSet<string>(cfg.HiddenTileIds, StringComparer.OrdinalIgnoreCase);

        var neutralBg = (Brush)Application.Current.Resources["ControlFillColorDefaultBrush"];
        var neutralBorder = (Brush)Application.Current.Resources["ControlStrokeColorDefaultBrush"];
        var neutralFg = (Brush)Application.Current.Resources["TextFillColorPrimaryBrush"];

        _previewItems.Clear();

        var nativeById = allTiles.ToDictionary(t => t.Id, StringComparer.OrdinalIgnoreCase);
        var customById = cfg.CustomActions
            .Where(a => a.Enabled && a.Placement != "footer")
            .ToDictionary(a => a.Id, StringComparer.OrdinalIgnoreCase);

        var addedNative = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var addedCustom = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        void AddNative(string id)
        {
            if (cfg.Enabled && hidden.Contains(id)) return;
            if (!addedNative.Add(id)) return;
            if (!nativeById.TryGetValue(id, out var tile)) return;
            _previewItems.Add(new PreviewTileItem
            {
                Id = tile.Id,
                Title = tile.Title,
                Glyph = tile.Glyph,
                IsCustom = false,
                TileBackground = neutralBg,
                TileBorderBrush = neutralBorder,
                IconForeground = neutralFg
            });
        }

        void AddCustom(string id)
        {
            if (!cfg.Enabled) return;
            if (!addedCustom.Add(id)) return;
            if (!customById.TryGetValue(id, out var act)) return;
            string? imgPath = IconService.ResolveThemeIconPath(act.IconDarkPath, act.IconLightPath, ActualTheme);
            _previewItems.Add(new PreviewTileItem
            {
                Id = act.Id,
                Title = act.Title,
                Glyph = act.Glyph,
                CustomImageSource = imgPath != null ? new BitmapImage(new Uri(imgPath)) : null,
                IsCustom = true,
                TileBackground = neutralBg,
                TileBorderBrush = neutralBorder,
                IconForeground = neutralFg
            });
        }

        if (cfg.TileOrder != null)
        {
            foreach (var entry in cfg.TileOrder)
            {
                if (entry.StartsWith("custom:", StringComparison.OrdinalIgnoreCase))
                    AddCustom(entry["custom:".Length..]);
                else
                    AddNative(entry);
            }
        }

        foreach (var tile in allTiles) AddNative(tile.Id);
        foreach (var act in cfg.CustomActions.Where(a => a.Enabled && a.Placement != "footer")) AddCustom(act.Id);

        PreviewFooterPanel.Children.Clear();
        if (cfg.Enabled)
        {
            foreach (var act in cfg.CustomActions.Where(a => a.Enabled && a.Placement == "footer"))
            {
                var sp = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 5 };
                sp.Children.Add(IconService.CreateIconElement(act.Glyph, act.IconDarkPath, act.IconLightPath, ActualTheme, 13));
                sp.Children.Add(new TextBlock { Text = act.Title, FontSize = 11, VerticalAlignment = VerticalAlignment.Center });
                PreviewFooterPanel.Children.Add(new Button
                {
                    Height = 30,
                    Padding = new Thickness(8, 0, 8, 0),
                    Content = sp,
                    IsHitTestVisible = false
                });
            }
        }
    }

    private void PreviewGridView_DragItemsCompleted(ListViewBase sender, DragItemsCompletedEventArgs args)
    {
        try
        {
            _savingOrder = true;

            var unifiedOrder = _previewItems
                .Select(x => x.IsCustom ? $"custom:{x.Id}" : x.Id)
                .ToList();

            var presentNative = new HashSet<string>(
                _previewItems.Where(x => !x.IsCustom).Select(x => x.Id),
                StringComparer.OrdinalIgnoreCase);
            foreach (var t in App.Config.GetMergedTiles())
            {
                if (!presentNative.Contains(t.Id)) unifiedOrder.Add(t.Id);
            }
            App.Config.Current.TileOrder = unifiedOrder;

            var draggedCustomIds = _previewItems.Where(x => x.IsCustom).Select(x => x.Id).ToList();
            var byId = App.Config.Current.CustomActions.ToDictionary(a => a.Id, StringComparer.OrdinalIgnoreCase);
            var reorderedCustom = new List<Models.CustomActionItem>();
            foreach (var cid in draggedCustomIds)
            {
                if (byId.TryGetValue(cid, out var item)) reorderedCustom.Add(item);
            }
            var addedSet = new HashSet<string>(draggedCustomIds, StringComparer.OrdinalIgnoreCase);
            foreach (var a in App.Config.Current.CustomActions)
            {
                if (!addedSet.Contains(a.Id)) reorderedCustom.Add(a);
            }
            App.Config.Current.CustomActions = reorderedCustom;

            App.Config.Save();
        }
        finally
        {
            _savingOrder = false;
        }
    }

    private void MasterToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_initializing) return;
        App.Config.Current.Enabled = MasterToggle.IsOn;
        App.Config.Save();
        if (MasterToggle.IsOn)
        {
            App.Injector.ResumeFromDetached();
        }
    }

    private void OpenControlCenter_Click(object sender, RoutedEventArgs e)
    {
        HookInjectorService.OpenControlCenter();
    }

    private async void ResetHook_Click(object sender, RoutedEventArgs e)
    {
        ResetHookBtn.IsEnabled = false;
        DetachHookBtn.IsEnabled = false;
        try
        {
            App.Config.Current.Enabled = true;
            App.Config.Save(notifyHook: false);
            await App.Injector.ResetAndReconnectAsync();
        }
        finally
        {
            ResetHookBtn.IsEnabled = true;
            DetachHookBtn.IsEnabled = true;
        }
    }

    private async void DetachHook_Click(object sender, RoutedEventArgs e)
    {
        ResetHookBtn.IsEnabled = false;
        DetachHookBtn.IsEnabled = false;
        try
        {
            await App.Injector.DetachTakeoverAsync();
        }
        finally
        {
            ResetHookBtn.IsEnabled = true;
            DetachHookBtn.IsEnabled = true;
        }
    }
}
