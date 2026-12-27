using System.Collections.ObjectModel;
using System.Diagnostics;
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
    public bool IsFolder { get; init; }
    public bool IsSplitFolder { get; init; }
    public Visibility ChevronVisibility => (IsFolder && !IsSplitFolder) ? Visibility.Visible : Visibility.Collapsed;
    public Visibility SingleContentVisibility => IsSplitFolder ? Visibility.Collapsed : Visibility.Visible;
    public Visibility SplitContentVisibility => IsSplitFolder ? Visibility.Visible : Visibility.Collapsed;
    public Brush TileBackground { get; init; } = null!;
    public Brush TileBorderBrush { get; init; } = null!;
    public Brush IconForeground { get; init; } = null!;
    public override string ToString() => Title;
}

public sealed partial class OverviewPage : Page
{
    private readonly ObservableCollection<PreviewTileItem> _previewItems = new();
    private readonly ObservableCollection<PreviewTileItem> _footerPreviewItems = new();
    private readonly ObservableCollection<PreviewTileItem> _folderPreviewItems = new();
    private string? _openFolderId;
    private bool _initializing;
    private bool _isCompactLayout;
    private bool _savingOrder;

    public OverviewPage()
    {
        InitializeComponent();
        PreviewGridView.ItemsSource = _previewItems;
        PreviewFooterListView.ItemsSource = _footerPreviewItems;
        FolderPreviewListView.ItemsSource = _folderPreviewItems;
        Loaded += OverviewPage_Loaded;
        Unloaded += OverviewPage_Unloaded;
        ActualThemeChanged += (_, _) => BuildPreview();
    }

    private void OverviewPage_Loaded(object sender, RoutedEventArgs e)
    {
        App.Injector.StatusChanged += OnInjectorStatusChanged;
        App.Config.ConfigChanged += OnConfigChanged;
        App.Updater.StateChanged += OnUpdateStateChanged;
        Loc.LanguageChanged += OnLanguageChanged;
        UpdateResponsiveLayout(ActualWidth);
        ApplyLanguage();
        RefreshUI();
    }

    private void OverviewPage_Unloaded(object sender, RoutedEventArgs e)
    {
        App.Injector.StatusChanged -= OnInjectorStatusChanged;
        App.Config.ConfigChanged -= OnConfigChanged;
        App.Updater.StateChanged -= OnUpdateStateChanged;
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
        OvPreviewLegendText.Text = Loc.T("ov_preview_legend");
        FolderPreviewEmptyText.Text = Loc.T("ov_folder_empty");
        OvUpdateTitleText.Text = Loc.T("upd_title");
        OvDownloadUpdateText.Text = Loc.T("upd_download_btn");
        OpenReleaseBtn.Content = Loc.T("upd_release_btn");
        UpdateCompatWarning();
        RefreshUpdateUI();
    }

    private void UpdateCompatWarning()
    {
        bool inRange = UpdateService.IsCurrentOsSupported();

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
    private void OnUpdateStateChanged() => DispatcherQueue.TryEnqueue(RefreshUpdateUI);

    private void RefreshUpdateUI()
    {
        var res = App.Updater.LastResult;
        bool checking = res.State == UpdateCheckState.Checking;
        CheckUpdateBtn.IsEnabled = !checking;
        CheckUpdateBtn.Content = Loc.T(checking ? "upd_checking_btn" : "upd_check_btn");

        bool hasDirectDownload = (res.State == UpdateCheckState.UpdateAvailable || res.State == UpdateCheckState.CrossEditionAvailable)
                                 && !string.IsNullOrEmpty(res.DownloadUrl);
        DownloadUpdateBtn.Visibility = hasDirectDownload ? Visibility.Visible : Visibility.Collapsed;

        bool showReleaseBtn = res.State == UpdateCheckState.UpdateAvailable
                           || res.State == UpdateCheckState.CrossEditionAvailable
                           || res.State == UpdateCheckState.UnsupportedOs;
        OpenReleaseBtn.Visibility = showReleaseBtn ? Visibility.Visible : Visibility.Collapsed;

        UpdateStatusText.Text = res.State switch
        {
            UpdateCheckState.Checking => Loc.T("upd_checking"),
            UpdateCheckState.UpToDate => string.Format(Loc.T("upd_uptodate_fmt"), UpdateService.CurrentVersion),
            UpdateCheckState.UpdateAvailable => string.Format(Loc.T("upd_available_fmt"), res.LatestVersion, res.TargetTag),
            UpdateCheckState.CrossEditionAvailable => string.IsNullOrEmpty(res.LatestVersion)
                ? string.Format(Loc.T("upd_cross_no_ver_fmt"), res.TargetTag)
                : string.Format(Loc.T("upd_cross_fmt"), res.TargetTag, res.LatestVersion),
            UpdateCheckState.UnsupportedOs => Loc.T("upd_unsupported_os"),
            UpdateCheckState.Error => string.Format(Loc.T("upd_error_fmt"), res.ErrorMessage),
            _ => res.CheckedUtc.HasValue
                ? string.Format(Loc.T("upd_idle_checked_fmt"), UpdateService.CurrentVersion, res.CheckedUtc.Value.ToLocalTime().ToString("yyyy-MM-dd HH:mm"))
                : string.Format(Loc.T("upd_idle_fmt"), UpdateService.CurrentVersion)
        };
    }

    private async void CheckUpdate_Click(object sender, RoutedEventArgs e)
    {
        await App.Updater.CheckForUpdatesAsync(notifyIfFound: false);
    }

    private void DownloadUpdate_Click(object sender, RoutedEventArgs e)
    {
        var url = App.Updater.LastResult.DownloadUrl;
        if (!string.IsNullOrEmpty(url))
        {
            OpenUrl(url);
        }
    }

    private void OpenRelease_Click(object sender, RoutedEventArgs e)
    {
        var url = string.IsNullOrEmpty(App.Updater.LastResult.ReleaseUrl)
            ? UpdateService.ReleasesPageUrl
            : App.Updater.LastResult.ReleaseUrl;
        OpenUrl(url);
    }

    private static void OpenUrl(string url)
    {
        try
        {
            Process.Start(new ProcessStartInfo(url) { UseShellExecute = true });
        }
        catch { }
    }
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
        var systemBg = (Brush)Application.Current.Resources["AccentFillColorDefaultBrush"];
        var systemBorder = (Brush)Application.Current.Resources["AccentControlElevationBorderBrush"];
        var systemFg = (Brush)Application.Current.Resources["TextOnAccentFillColorPrimaryBrush"];

        _previewItems.Clear();

        var folderIds = new HashSet<string>(
            cfg.CustomActions
               .Where(a => string.Equals(a.ActionType, "folder", StringComparison.OrdinalIgnoreCase))
               .Select(a => a.Id),
            StringComparer.OrdinalIgnoreCase);

        var nativeById = allTiles.ToDictionary(t => t.Id, StringComparer.OrdinalIgnoreCase);
        var customById = cfg.CustomActions
            .Where(a => a.Enabled && a.Placement != "footer" &&
                        (string.Equals(a.ActionType, "folder", StringComparison.OrdinalIgnoreCase) ||
                         string.IsNullOrEmpty(a.FolderId) || !folderIds.Contains(a.FolderId)))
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
                IsFolder = false,
                TileBackground = systemBg,
                TileBorderBrush = systemBorder,
                IconForeground = systemFg
            });
        }

        void AddCustom(string id)
        {
            if (!cfg.Enabled) return;
            if (!addedCustom.Add(id)) return;
            if (!customById.TryGetValue(id, out var act)) return;
            string? imgPath = IconService.ResolveThemeIconPath(act.IconDarkPath, act.IconLightPath, ActualTheme);
            bool isFolder = string.Equals(act.ActionType, "folder", StringComparison.OrdinalIgnoreCase);
            bool isSplitFolder = isFolder && !string.IsNullOrEmpty(act.FolderActionType);
            _previewItems.Add(new PreviewTileItem
            {
                Id = act.Id,
                Title = Loc.ResolveActionDisplayTitle(act),
                Glyph = act.Glyph,
                CustomImageSource = imgPath != null ? new BitmapImage(new Uri(imgPath)) : null,
                IsCustom = true,
                IsFolder = isFolder,
                IsSplitFolder = isSplitFolder,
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
        foreach (var act in customById.Values) AddCustom(act.Id);

        _footerPreviewItems.Clear();
        if (cfg.Enabled)
        {
            foreach (var act in cfg.CustomActions.Where(a => a.Enabled && a.ActionType != "folder" && string.IsNullOrEmpty(a.FolderId) && a.Placement == "footer"))
            {
                string? imgPath = IconService.ResolveThemeIconPath(act.IconDarkPath, act.IconLightPath, ActualTheme);
                _footerPreviewItems.Add(new PreviewTileItem
                {
                    Id = act.Id,
                    Title = Loc.ResolveActionDisplayTitle(act),
                    Glyph = act.Glyph,
                    CustomImageSource = imgPath != null ? new BitmapImage(new Uri(imgPath)) : null,
                    IsCustom = true,
                    IsFolder = false
                });
            }
        }

        BuildFolderPreview();
    }

    private void BuildFolderPreview()
    {
        if (string.IsNullOrEmpty(_openFolderId))
        {
            MainPreviewPanel.Visibility = Visibility.Visible;
            FolderPreviewPanel.Visibility = Visibility.Collapsed;
            return;
        }

        var cfg = App.Config.Current;
        var folder = cfg.CustomActions.FirstOrDefault(a =>
            string.Equals(a.Id, _openFolderId, StringComparison.OrdinalIgnoreCase) &&
            string.Equals(a.ActionType, "folder", StringComparison.OrdinalIgnoreCase));

        if (folder == null || !cfg.Enabled)
        {
            _openFolderId = null;
            MainPreviewPanel.Visibility = Visibility.Visible;
            FolderPreviewPanel.Visibility = Visibility.Collapsed;
            return;
        }

        MainPreviewPanel.Visibility = Visibility.Collapsed;
        FolderPreviewPanel.Visibility = Visibility.Visible;
        FolderPreviewTitleText.Text = folder.Title;

        _folderPreviewItems.Clear();
        var children = cfg.CustomActions
            .Where(a => a.Enabled &&
                        !string.Equals(a.ActionType, "folder", StringComparison.OrdinalIgnoreCase) &&
                        string.Equals(a.FolderId, folder.Id, StringComparison.OrdinalIgnoreCase))
            .ToList();

        foreach (var act in children)
        {
            string? imgPath = IconService.ResolveThemeIconPath(act.IconDarkPath, act.IconLightPath, ActualTheme);
            _folderPreviewItems.Add(new PreviewTileItem
            {
                Id = act.Id,
                Title = Loc.ResolveActionDisplayTitle(act),
                Glyph = act.Glyph,
                CustomImageSource = imgPath != null ? new BitmapImage(new Uri(imgPath)) : null,
                IsCustom = true,
                IsFolder = false
            });
        }

        FolderPreviewEmptyText.Visibility = _folderPreviewItems.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    private void PreviewGridView_ItemClick(object sender, ItemClickEventArgs e)
    {
        if (e.ClickedItem is PreviewTileItem item && item.IsFolder)
        {
            _openFolderId = item.Id;
            BuildFolderPreview();
        }
    }

    private void FolderPreviewBack_Click(object sender, RoutedEventArgs e)
    {
        _openFolderId = null;
        BuildFolderPreview();
    }

    private void PreviewFooterListView_DragItemsCompleted(ListViewBase sender, DragItemsCompletedEventArgs args)
    {
        try
        {
            _savingOrder = true;
            var all = App.Config.Current.CustomActions;
            var newOrderIds = _footerPreviewItems.Select(x => x.Id).ToList();
            var idSet = new HashSet<string>(newOrderIds, StringComparer.OrdinalIgnoreCase);
            var byId = all.ToDictionary(a => a.Id, StringComparer.OrdinalIgnoreCase);

            var reordered = new List<Models.CustomActionItem>(all.Count);
            int nextSlot = 0;
            foreach (var item in all)
            {
                if (idSet.Contains(item.Id))
                {
                    if (nextSlot < newOrderIds.Count && byId.TryGetValue(newOrderIds[nextSlot++], out var replacement))
                    {
                        reordered.Add(replacement);
                    }
                }
                else
                {
                    reordered.Add(item);
                }
            }
            App.Config.Current.CustomActions = reordered;
            App.Config.Save();
        }
        finally
        {
            _savingOrder = false;
        }
    }

    private void FolderPreviewListView_DragItemsCompleted(ListViewBase sender, DragItemsCompletedEventArgs args)
    {
        if (string.IsNullOrEmpty(_openFolderId)) return;
        try
        {
            _savingOrder = true;
            var all = App.Config.Current.CustomActions;
            var newOrderIds = _folderPreviewItems.Select(x => x.Id).ToList();
            var idSet = new HashSet<string>(newOrderIds, StringComparer.OrdinalIgnoreCase);
            var byId = all.ToDictionary(a => a.Id, StringComparer.OrdinalIgnoreCase);

            var reordered = new List<Models.CustomActionItem>(all.Count);
            int nextSlot = 0;
            foreach (var item in all)
            {
                if (idSet.Contains(item.Id))
                {
                    if (nextSlot < newOrderIds.Count && byId.TryGetValue(newOrderIds[nextSlot++], out var replacement))
                    {
                        reordered.Add(replacement);
                    }
                }
                else
                {
                    reordered.Add(item);
                }
            }
            App.Config.Current.CustomActions = reordered;
            App.Config.Save();
        }
        finally
        {
            _savingOrder = false;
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
