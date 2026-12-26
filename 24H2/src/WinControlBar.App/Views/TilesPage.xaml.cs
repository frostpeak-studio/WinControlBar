using System.Runtime.InteropServices;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using WinControlBar.App.Models;
using WinControlBar.App.Services;

namespace WinControlBar.App.Views;

public sealed partial class TilesPage : Page
{
    private bool _initializing;
    private List<KnownTileInfo> _tiles = new();
    private (bool okHl, bool okVcp, bool okGamma)? _lastProbe;

    public TilesPage()
    {
        InitializeComponent();
        Loaded += TilesPage_Loaded;
        Unloaded += TilesPage_Unloaded;
        ActualThemeChanged += (_, _) => RenderTileList();
    }

    private void TilesPage_Loaded(object sender, RoutedEventArgs e)
    {
        Loc.LanguageChanged += OnLanguageChanged;
        ApplyLanguage();
        Populate();
    }

    private void TilesPage_Unloaded(object sender, RoutedEventArgs e)
    {
        Loc.LanguageChanged -= OnLanguageChanged;
    }

    private void OnLanguageChanged() => DispatcherQueue.TryEnqueue(() =>
    {
        ApplyLanguage();
        _tiles = App.Config.GetMergedTiles();
        RenderTileList();
        RenderProbeResult();
    });

    private void ApplyLanguage()
    {
        TlTitleText.Text = Loc.T("tl_title");
        TlDescText.Text = Loc.T("tl_desc");
        TlMaxRowsTitleText.Text = Loc.T("tl_max_rows_title");
        TlMaxRowsDescText.Text = Loc.T("tl_max_rows_desc");
        string rowFmt = Loc.T("tl_row_fmt");
        Row1Item.Content = string.Format(rowFmt, 1);
        Row2Item.Content = string.Format(rowFmt, 2);
        Row3Item.Content = string.Format(rowFmt, 3);
        Row4Item.Content = string.Format(rowFmt, 4);
        Row5Item.Content = string.Format(rowFmt, 5);
        TlBrightTitleText.Text = Loc.T("tl_bright_title");
        TlBrightDescText.Text = Loc.T("tl_bright_desc");
        BrightOffItem.Content = Loc.T("tl_b_off");
        BrightDdcHlItem.Content = Loc.T("tl_b_ddc_hl");
        BrightDdcVcpItem.Content = Loc.T("tl_b_ddc_vcp");
        BrightGammaItem.Content = Loc.T("tl_b_gamma");
        BrightOverlayItem.Content = Loc.T("tl_b_overlay");
        ProbeBtn.Content = Loc.T("tl_probe");
        TlHideDisabledBrightTitleText.Text = Loc.T("tl_hide_disabled_bright_title");
        TlHideDisabledBrightDescText.Text = Loc.T("tl_hide_disabled_bright_desc");
        TlListTitleText.Text = Loc.T("tl_list_title");
        TlRescanText.Text = Loc.T("tl_rescan");
    }

    private void RenderProbeResult()
    {
        if (_lastProbe is not { } p) return;
        BrightnessProbeResult.Text = string.Format(
            Loc.T("tl_probe_fmt"),
            p.okHl ? Loc.T("tl_supported") : Loc.T("tl_unsupported"),
            p.okVcp ? Loc.T("tl_supported") : Loc.T("tl_unsupported"),
            p.okGamma ? Loc.T("tl_gamma_ok") : Loc.T("tl_gamma_no"),
            Loc.T("tl_overlay_ok"));
    }

    private void Populate()
    {
        _initializing = true;
        MaxRowsCombo.SelectedIndex = Math.Clamp(App.Config.Current.MaxVisibleRows, 1, 5) - 1;

        string mode = App.Config.Current.BrightnessMode ?? "off";
        for (int i = 0; i < BrightnessModeCombo.Items.Count; i++)
        {
            if (BrightnessModeCombo.Items[i] is ComboBoxItem cbi && string.Equals(cbi.Tag as string, mode, StringComparison.OrdinalIgnoreCase))
            {
                BrightnessModeCombo.SelectedIndex = i;
                break;
            }
        }
        if (BrightnessModeCombo.SelectedIndex < 0) BrightnessModeCombo.SelectedIndex = 0;
        HideDisabledBrightToggle.IsOn = App.Config.Current.HideDisabledBrightnessSliders;

        _tiles = App.Config.GetMergedTiles();
        RenderTileList();
        _initializing = false;
    }

    private void RenderTileList()
    {
        TilesListPanel.Children.Clear();
        var hidden = new HashSet<string>(App.Config.Current.HiddenTileIds, StringComparer.OrdinalIgnoreCase);

        foreach (var tile in _tiles)
        {
            var card = new Border
            {
                Background = (Brush)Application.Current.Resources["CardBackgroundFillColorDefaultBrush"],
                BorderBrush = (Brush)Application.Current.Resources["CardStrokeColorDefaultBrush"],
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(8),
                Padding = new Thickness(14, 10, 14, 10)
            };

            var grid = new Grid { ColumnSpacing = 12 };
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

            var iconBox = new Border
            {
                Width = 34,
                Height = 34,
                CornerRadius = new CornerRadius(6),
                Background = (Brush)Application.Current.Resources["SubtleFillColorSecondaryBrush"],
                Child = new FontIcon { Glyph = tile.Glyph, FontSize = 15 }
            };
            Grid.SetColumn(iconBox, 0);

            var info = new StackPanel { Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
            info.Children.Add(new TextBlock
            {
                Text = tile.Title,
                Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"]
            });
            info.Children.Add(new TextBlock
            {
                Text = $"{tile.Description} ({tile.Id})",
                FontSize = 11,
                Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
                TextTrimming = TextTrimming.CharacterEllipsis
            });
            Grid.SetColumn(info, 1);

            var sw = new ToggleSwitch
            {
                IsOn = !hidden.Contains(tile.Id),
                OnContent = "",
                OffContent = "",
                MinWidth = 0,
                VerticalAlignment = VerticalAlignment.Center
            };
            sw.Toggled += (_, _) =>
            {
                if (_initializing) return;
                if (sw.IsOn)
                {
                    App.Config.Current.HiddenTileIds.RemoveAll(id =>
                        string.Equals(id, tile.Id, StringComparison.OrdinalIgnoreCase));
                }
                else if (!App.Config.Current.HiddenTileIds.Any(id =>
                    string.Equals(id, tile.Id, StringComparison.OrdinalIgnoreCase)))
                {
                    App.Config.Current.HiddenTileIds.Add(tile.Id);
                }
                App.Config.Save();
            };
            Grid.SetColumn(sw, 2);

            grid.Children.Add(iconBox);
            grid.Children.Add(info);
            grid.Children.Add(sw);
            card.Child = grid;
            TilesListPanel.Children.Add(card);
        }
    }

    private async void RescanTiles_Click(object sender, RoutedEventArgs e)
    {
        RescanTilesBtn.IsEnabled = false;
        try
        {
            if (!App.Injector.IsConnected)
            {
                App.Injector.TryAttach();
            }
            App.Config.SignalHookReload();
            await Task.Delay(350);
            _tiles = App.Config.GetMergedTiles();
            RenderTileList();
        }
        finally
        {
            RescanTilesBtn.IsEnabled = true;
        }
    }

    private void MaxRowsCombo_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_initializing) return;
        if (MaxRowsCombo.SelectedItem is ComboBoxItem cbi && int.TryParse(cbi.Tag as string, out int rows))
        {
            App.Config.Current.MaxVisibleRows = Math.Clamp(rows, 1, 5);
            App.Config.Save();
        }
    }

    private void BrightnessModeCombo_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_initializing) return;
        if (BrightnessModeCombo.SelectedItem is ComboBoxItem cbi && cbi.Tag is string tag)
        {
            App.Config.Current.BrightnessMode = tag;
            App.Config.Save();
        }
    }

    private void HideDisabledBrightToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_initializing) return;
        App.Config.Current.HideDisabledBrightnessSliders = HideDisabledBrightToggle.IsOn;
        App.Config.Save();
    }

    private void ProbeBrightness_Click(object sender, RoutedEventArgs e)
    {
        bool okHl = false, okVcp = false, okGamma = false;
        try
        {
            IntPtr hMon = MonitorFromPoint(new POINT { X = 10, Y = 10 }, 2);
            if (GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, out uint cnt) && cnt > 0)
            {
                var arr = new PHYSICAL_MONITOR[cnt];
                if (GetPhysicalMonitorsFromHMONITOR(hMon, cnt, arr))
                {
                    okHl = GetMonitorBrightness(arr[0].hPhysicalMonitor, out _, out _, out _);
                    okVcp = GetVCPFeatureAndVCPFeatureReply(arr[0].hPhysicalMonitor, 0x10, out _, out _, out _);
                    DestroyPhysicalMonitors(cnt, arr);
                }
            }
            IntPtr dc = GetDC(IntPtr.Zero);
            var ramp = new ushort[256 * 3];
            okGamma = GetDeviceGammaRamp(dc, ramp);
            ReleaseDC(IntPtr.Zero, dc);
        }
        catch { }

        _lastProbe = (okHl, okVcp, okGamma);
        RenderProbeResult();
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct POINT { public int X, Y; }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Auto)]
    private struct PHYSICAL_MONITOR
    {
        public IntPtr hPhysicalMonitor;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
        public string szPhysicalMonitorDescription;
    }

    [DllImport("user32.dll")] private static extern IntPtr MonitorFromPoint(POINT pt, uint flags);
    [DllImport("user32.dll")] private static extern IntPtr GetDC(IntPtr hWnd);
    [DllImport("user32.dll")] private static extern int ReleaseDC(IntPtr hWnd, IntPtr hDC);
    [DllImport("gdi32.dll")] private static extern bool GetDeviceGammaRamp(IntPtr hDC, [Out] ushort[] lpRamp);
    [DllImport("dxva2.dll")] private static extern bool GetNumberOfPhysicalMonitorsFromHMONITOR(IntPtr hMon, out uint count);
    [DllImport("dxva2.dll")] private static extern bool GetPhysicalMonitorsFromHMONITOR(IntPtr hMon, uint size, [Out] PHYSICAL_MONITOR[] arr);
    [DllImport("dxva2.dll")] private static extern bool DestroyPhysicalMonitors(uint size, [In] PHYSICAL_MONITOR[] arr);
    [DllImport("dxva2.dll")] private static extern bool GetMonitorBrightness(IntPtr hMon, out uint mn, out uint cur, out uint mx);
    [DllImport("dxva2.dll")] private static extern bool GetVCPFeatureAndVCPFeatureReply(IntPtr hMon, byte code, out uint vct, out uint cur, out uint mx);
}
