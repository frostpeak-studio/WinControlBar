using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Markup;
using Microsoft.UI.Xaml.Media;
using WinControlBar.App.Models;
using WinControlBar.App.Services;
using Windows.Storage.Pickers;
using WinRT.Interop;

namespace WinControlBar.App.Views;

public sealed partial class CustomActionsPage : Page
{
    private const int MaxFooterButtons = 3;

    private static DataTemplate? _glyphItemTemplate;
    private static ItemsPanelTemplate? _glyphPanelTemplate;
    private static Style? _glyphItemStyle;

    public CustomActionsPage()
    {
        InitializeComponent();
        Loaded += CustomActionsPage_Loaded;
        Unloaded += CustomActionsPage_Unloaded;
        ActualThemeChanged += (_, _) => Populate();
    }

    private void CustomActionsPage_Loaded(object sender, RoutedEventArgs e)
    {
        Loc.LanguageChanged += OnLanguageChanged;
        ApplyLanguage();
        Populate();
    }

    private void CustomActionsPage_Unloaded(object sender, RoutedEventArgs e)
    {
        Loc.LanguageChanged -= OnLanguageChanged;
    }

    private void OnLanguageChanged() => DispatcherQueue.TryEnqueue(() =>
    {
        ApplyLanguage();
        Populate();
    });

    private void ApplyLanguage()
    {
        CaTitleText.Text = Loc.T("ca_title");
        CaDescText.Text = Loc.T("ca_desc");
        CaAddText.Text = Loc.T("ca_add");
    }

    private int CountEnabledFooterButtons(CustomActionItem? exclude = null) =>
        App.Config.Current.CustomActions.Count(a => a != exclude && a.Enabled && a.Placement == "footer");

    private async Task ShowFooterLimitDialogAsync()
    {
        var dlg = new ContentDialog
        {
            Title = Loc.T("ca_limit_title"),
            Content = Loc.T("ca_limit_body"),
            CloseButtonText = Loc.T("ca_ok"),
            XamlRoot = XamlRoot
        };
        await dlg.ShowAsync();
    }

    private static DataTemplate GetGlyphItemTemplate()
    {
        _glyphItemTemplate ??= (DataTemplate)XamlReader.Load(
            "<DataTemplate xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation'>" +
            "  <Grid HorizontalAlignment='Stretch' VerticalAlignment='Stretch'>" +
            "    <FontIcon FontFamily='Segoe Fluent Icons' Glyph='{Binding}' FontSize='16' HorizontalAlignment='Center' VerticalAlignment='Center'/>" +
            "  </Grid>" +
            "</DataTemplate>");
        return _glyphItemTemplate;
    }

    private static ItemsPanelTemplate GetGlyphPanelTemplate()
    {
        _glyphPanelTemplate ??= (ItemsPanelTemplate)XamlReader.Load(
            "<ItemsPanelTemplate xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation'>" +
            "  <ItemsWrapGrid Orientation='Horizontal' ItemWidth='44' ItemHeight='44'/>" +
            "</ItemsPanelTemplate>");
        return _glyphPanelTemplate;
    }

    private static Style GetGlyphItemStyle()
    {
        _glyphItemStyle ??= (Style)XamlReader.Load(
            "<Style xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' TargetType='GridViewItem'>" +
            "  <Setter Property='MinWidth' Value='0'/>" +
            "  <Setter Property='MinHeight' Value='0'/>" +
            "  <Setter Property='Padding' Value='0'/>" +
            "  <Setter Property='Margin' Value='2'/>" +
            "  <Setter Property='HorizontalContentAlignment' Value='Stretch'/>" +
            "  <Setter Property='VerticalContentAlignment' Value='Stretch'/>" +
            "</Style>");
        return _glyphItemStyle;
    }

    private void Populate()
    {
        ActionsListPanel.Children.Clear();
        var list = App.Config.Current.CustomActions;

        foreach (var act in list)
        {
            var card = new Border
            {
                Background = (Brush)Application.Current.Resources["CardBackgroundFillColorDefaultBrush"],
                BorderBrush = (Brush)Application.Current.Resources["CardStrokeColorDefaultBrush"],
                BorderThickness = new Thickness(1),
                CornerRadius = new CornerRadius(8),
                Padding = new Thickness(14, 12, 14, 12)
            };

            var rootStack = new StackPanel { Spacing = 8 };

            var topRow = new Grid { ColumnSpacing = 8 };
            topRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            topRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            topRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            topRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            topRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

            var iconBox = new Border
            {
                Width = 34,
                Height = 34,
                Margin = new Thickness(0, 0, 4, 0),
                CornerRadius = new CornerRadius(6),
                Background = (Brush)Application.Current.Resources["SubtleFillColorSecondaryBrush"],
                Child = IconService.CreateIconElement(act.Glyph, act.IconDarkPath, act.IconLightPath, ActualTheme, 16)
            };
            Grid.SetColumn(iconBox, 0);

            var info = new StackPanel { Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
            info.Children.Add(new TextBlock
            {
                Text = act.Title,
                Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"],
                TextWrapping = TextWrapping.Wrap
            });
            info.Children.Add(new TextBlock
            {
                Text = $"[{act.ActionType}] {act.Target}",
                FontSize = 11,
                Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
                TextTrimming = TextTrimming.CharacterEllipsis
            });
            Grid.SetColumn(info, 1);

            var sw = new ToggleSwitch
            {
                IsOn = act.Enabled,
                OnContent = "",
                OffContent = "",
                MinWidth = 0,
                VerticalAlignment = VerticalAlignment.Center
            };
            bool revertingSw = false;
            sw.Toggled += async (_, _) =>
            {
                if (revertingSw) return;
                if (sw.IsOn && act.Placement == "footer" && CountEnabledFooterButtons(act) >= MaxFooterButtons)
                {
                    revertingSw = true;
                    sw.IsOn = false;
                    revertingSw = false;
                    await ShowFooterLimitDialogAsync();
                    return;
                }
                act.Enabled = sw.IsOn;
                App.Config.Save();
            };
            Grid.SetColumn(sw, 2);

            var editBtn = new Button
            {
                Content = new FontIcon { Glyph = "\uE70F", FontSize = 14 },
                Padding = new Thickness(7),
                VerticalAlignment = VerticalAlignment.Center
            };
            ToolTipService.SetToolTip(editBtn, Loc.T("ca_edit"));
            editBtn.Click += async (_, _) => await ShowActionEditorDialogAsync(act);
            Grid.SetColumn(editBtn, 3);

            var delBtn = new Button
            {
                Content = new FontIcon { Glyph = "\uE74D", FontSize = 14 },
                Padding = new Thickness(7),
                VerticalAlignment = VerticalAlignment.Center
            };
            ToolTipService.SetToolTip(delBtn, Loc.T("ca_delete"));
            delBtn.Click += (_, _) =>
            {
                App.Config.Current.CustomActions.Remove(act);
                App.Config.Save();
                Populate();
            };
            Grid.SetColumn(delBtn, 4);

            topRow.Children.Add(iconBox);
            topRow.Children.Add(info);
            topRow.Children.Add(sw);
            topRow.Children.Add(editBtn);
            topRow.Children.Add(delBtn);

            var optRow = new Grid { ColumnSpacing = 14, Margin = new Thickness(46, 0, 0, 0) };
            optRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            optRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            optRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

            var placementCombo = new ComboBox
            {
                MinWidth = 96,
                VerticalAlignment = VerticalAlignment.Center
            };
            placementCombo.Items.Add(Loc.T("ca_place_tile"));
            placementCombo.Items.Add(Loc.T("ca_place_footer"));
            placementCombo.SelectedIndex = act.Placement == "footer" ? 1 : 0;
            bool revertingCombo = false;
            placementCombo.SelectionChanged += async (_, _) =>
            {
                if (revertingCombo) return;
                bool wantFooter = placementCombo.SelectedIndex == 1;
                if (wantFooter && act.Enabled && CountEnabledFooterButtons(act) >= MaxFooterButtons)
                {
                    revertingCombo = true;
                    placementCombo.SelectedIndex = 0;
                    revertingCombo = false;
                    await ShowFooterLimitDialogAsync();
                    return;
                }
                act.Placement = wantFooter ? "footer" : "tile";
                App.Config.Save();
            };
            Grid.SetColumn(placementCombo, 0);

            var runAsAdminCheck = new CheckBox
            {
                Content = new TextBlock { Text = Loc.T("ca_run_as_admin"), TextWrapping = TextWrapping.Wrap },
                IsChecked = act.RunAsAdmin,
                MinWidth = 0,
                VerticalAlignment = VerticalAlignment.Center
            };
            runAsAdminCheck.Checked += (_, _) => { act.RunAsAdmin = true; App.Config.Save(); };
            runAsAdminCheck.Unchecked += (_, _) => { act.RunAsAdmin = false; App.Config.Save(); };
            Grid.SetColumn(runAsAdminCheck, 1);

            var closeCheck = new CheckBox
            {
                Content = new TextBlock { Text = Loc.T("ca_close_first"), TextWrapping = TextWrapping.Wrap },
                IsChecked = act.CloseBeforeExecute,
                MinWidth = 0,
                VerticalAlignment = VerticalAlignment.Center
            };
            closeCheck.Checked += (_, _) => { act.CloseBeforeExecute = true; App.Config.Save(); };
            closeCheck.Unchecked += (_, _) => { act.CloseBeforeExecute = false; App.Config.Save(); };
            Grid.SetColumn(closeCheck, 2);

            optRow.Children.Add(placementCombo);
            optRow.Children.Add(runAsAdminCheck);
            optRow.Children.Add(closeCheck);

            rootStack.Children.Add(topRow);
            rootStack.Children.Add(optRow);
            card.Child = rootStack;
            ActionsListPanel.Children.Add(card);
        }
    }

    private async void AddAction_Click(object sender, RoutedEventArgs e)
    {
        await ShowActionEditorDialogAsync(null);
    }

    private async Task ShowActionEditorDialogAsync(CustomActionItem? existing)
    {
        bool isEdit = existing != null;
        string selectedGlyph = existing?.Glyph ?? "\uE8EF";
        string selectedDarkPath = existing?.IconDarkPath ?? "";
        string selectedLightPath = existing?.IconLightPath ?? "";

        var dlgNoticeBar = new InfoBar
        {
            IsOpen = false,
            Severity = InfoBarSeverity.Informational,
            IsClosable = true
        };

        var titleBox = new TextBox
        {
            Header = Loc.T("ca_dlg_name"),
            PlaceholderText = Loc.T("ca_dlg_name_ph"),
            Text = existing?.Title ?? Loc.T("ca_dlg_name_def")
        };

        var previewBox = new Border
        {
            Width = 38,
            Height = 38,
            CornerRadius = new CornerRadius(6),
            Background = (Brush)Application.Current.Resources["SubtleFillColorSecondaryBrush"],
            BorderBrush = (Brush)Application.Current.Resources["ControlStrokeColorDefaultBrush"],
            BorderThickness = new Thickness(1)
        };

        void RefreshPreview()
        {
            previewBox.Child = IconService.CreateIconElement(selectedGlyph, selectedDarkPath, selectedLightPath, ActualTheme, 18);
        }
        RefreshPreview();

        var pickBtn = new Button
        {
            Content = Loc.T("ca_icon_pick"),
            VerticalAlignment = VerticalAlignment.Center
        };

        var flyout = new Flyout();
        var flyoutRoot = new Grid { RowSpacing = 10, MinWidth = 280, MaxWidth = 420 };
        flyoutRoot.RowDefinitions.Add(new RowDefinition { Height = new GridLength(248) });
        flyoutRoot.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        flyoutRoot.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

        var allGlyphs = IconService.GetAllSystemFluentGlyphs();
        var glyphGrid = new GridView
        {
            ItemsSource = allGlyphs,
            ItemTemplate = GetGlyphItemTemplate(),
            ItemsPanel = GetGlyphPanelTemplate(),
            ItemContainerStyle = GetGlyphItemStyle(),
            SelectionMode = ListViewSelectionMode.Single,
            IsItemClickEnabled = true,
            HorizontalAlignment = HorizontalAlignment.Stretch,
            Height = 248
        };
        ScrollViewer.SetHorizontalScrollMode(glyphGrid, ScrollMode.Disabled);
        ScrollViewer.SetHorizontalScrollBarVisibility(glyphGrid, ScrollBarVisibility.Disabled);
        ScrollViewer.SetVerticalScrollBarVisibility(glyphGrid, ScrollBarVisibility.Auto);

        if (!IconService.HasCustomIcon(selectedDarkPath, selectedLightPath))
        {
            int idx = -1;
            for (int i = 0; i < allGlyphs.Count; i++)
            {
                if (allGlyphs[i] == selectedGlyph) { idx = i; break; }
            }
            if (idx >= 0) glyphGrid.SelectedIndex = idx;
        }

        glyphGrid.ItemClick += (_, args) =>
        {
            if (args.ClickedItem is string g)
            {
                selectedGlyph = g;
                selectedDarkPath = "";
                selectedLightPath = "";
                RefreshPreview();
                flyout.Hide();
            }
        };
        Grid.SetRow(glyphGrid, 0);

        var divider = new Border
        {
            Height = 1,
            Background = (Brush)Application.Current.Resources["DividerStrokeColorDefaultBrush"]
        };
        Grid.SetRow(divider, 1);

        var customIconBtn = new Button
        {
            HorizontalAlignment = HorizontalAlignment.Stretch,
            Content = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                Spacing = 8,
                HorizontalAlignment = HorizontalAlignment.Center,
                Children =
                {
                    new FontIcon { Glyph = "\uEB9F", FontSize = 14 },
                    new TextBlock { Text = Loc.T("ca_icon_custom") }
                }
            }
        };
        customIconBtn.Click += async (_, _) =>
        {
            flyout.Hide();
            try
            {
                var picker = new FileOpenPicker
                {
                    ViewMode = PickerViewMode.Thumbnail,
                    SuggestedStartLocation = PickerLocationId.PicturesLibrary
                };
                picker.FileTypeFilter.Add(".png");
                picker.FileTypeFilter.Add(".jpg");
                picker.FileTypeFilter.Add(".jpeg");
                picker.FileTypeFilter.Add(".bmp");
                picker.FileTypeFilter.Add(".ico");
                picker.FileTypeFilter.Add(".webp");
                picker.FileTypeFilter.Add(".gif");

                if (App.MainWindowInstance != null)
                {
                    IntPtr hwnd = WindowNative.GetWindowHandle(App.MainWindowInstance);
                    InitializeWithWindow.Initialize(picker, hwnd);
                }

                var file = await picker.PickSingleFileAsync();
                if (file == null) return;

                var imported = await IconService.ImportCustomImageAsync(file.Path);
                selectedDarkPath = imported.DarkPath;
                selectedLightPath = imported.LightPath;
                RefreshPreview();

                if (imported.WasCropped)
                {
                    dlgNoticeBar.Severity = InfoBarSeverity.Informational;
                    dlgNoticeBar.Title = Loc.T("ca_icon_cropped_title");
                    dlgNoticeBar.Message = Loc.T("ca_icon_cropped_msg");
                    dlgNoticeBar.IsOpen = true;

                    CropNoticeBar.Severity = InfoBarSeverity.Informational;
                    CropNoticeBar.Title = Loc.T("ca_icon_cropped_title");
                    CropNoticeBar.Message = Loc.T("ca_icon_cropped_msg");
                    CropNoticeBar.IsOpen = true;
                }
            }
            catch (Exception ex)
            {
                dlgNoticeBar.Severity = InfoBarSeverity.Error;
                dlgNoticeBar.Title = Loc.T("ca_icon_err_title");
                dlgNoticeBar.Message = ex.Message;
                dlgNoticeBar.IsOpen = true;
            }
        };
        Grid.SetRow(customIconBtn, 2);

        flyoutRoot.Children.Add(glyphGrid);
        flyoutRoot.Children.Add(divider);
        flyoutRoot.Children.Add(customIconBtn);

        flyout.Opening += (_, _) =>
        {
            double w = Math.Clamp(ActualWidth * 0.56, 280, 420);
            flyoutRoot.Width = w;
        };
        flyout.Content = flyoutRoot;
        pickBtn.Flyout = flyout;

        var iconSection = new StackPanel { Spacing = 6 };
        iconSection.Children.Add(new TextBlock { Text = Loc.T("ca_dlg_icon") });
        var iconRow = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10 };
        iconRow.Children.Add(previewBox);
        iconRow.Children.Add(pickBtn);
        iconSection.Children.Add(iconRow);

        var placementCombo = new ComboBox { Header = Loc.T("ca_dlg_place"), HorizontalAlignment = HorizontalAlignment.Stretch };
        placementCombo.Items.Add(Loc.T("ca_place_tile"));
        placementCombo.Items.Add(Loc.T("ca_place_footer"));
        placementCombo.SelectedIndex = existing?.Placement == "footer" ? 1 : 0;

        var typeCombo = new ComboBox { Header = Loc.T("ca_dlg_type"), HorizontalAlignment = HorizontalAlignment.Stretch };
        typeCombo.Items.Add(Loc.T("ca_dlg_type_exe"));
        typeCombo.Items.Add(Loc.T("ca_dlg_type_uri"));
        typeCombo.Items.Add(Loc.T("ca_dlg_type_builtin"));
        typeCombo.Items.Add(Loc.T("ca_dlg_type_cmd"));
        typeCombo.SelectedIndex = existing?.ActionType switch
        {
            "exe" => 0,
            "uri" => 1,
            "builtin" => 2,
            "command" => 3,
            _ => 0
        };

        var targetBox = new TextBox
        {
            Header = Loc.T("ca_dlg_target"),
            PlaceholderText = Loc.T("ca_dlg_target_ph"),
            Text = existing?.Target ?? "calc.exe"
        };

        var runAsAdminCheck = new CheckBox
        {
            Content = Loc.T("ca_run_as_admin"),
            IsChecked = existing?.RunAsAdmin ?? false
        };

        var closeCheck = new CheckBox
        {
            Content = Loc.T("ca_close_first"),
            IsChecked = existing?.CloseBeforeExecute ?? false
        };

        var panel = new StackPanel { Spacing = 12, MinWidth = 320, MaxWidth = 440 };
        panel.Children.Add(dlgNoticeBar);
        panel.Children.Add(titleBox);
        panel.Children.Add(iconSection);
        panel.Children.Add(placementCombo);
        panel.Children.Add(typeCombo);
        panel.Children.Add(targetBox);
        panel.Children.Add(runAsAdminCheck);
        panel.Children.Add(closeCheck);

        var dialog = new ContentDialog
        {
            Title = isEdit ? Loc.T("ca_dlg_edit_title") : Loc.T("ca_dlg_title"),
            Content = new ScrollViewer
            {
                Content = panel,
                VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
                HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled
            },
            PrimaryButtonText = isEdit ? Loc.T("ca_dlg_save") : Loc.T("ca_dlg_add"),
            CloseButtonText = Loc.T("ca_dlg_cancel"),
            DefaultButton = ContentDialogButton.Primary,
            XamlRoot = XamlRoot
        };

        var result = await dialog.ShowAsync();
        if (result != ContentDialogResult.Primary) return;

        bool isFooter = placementCombo.SelectedIndex == 1;
        bool willBeEnabled = existing?.Enabled ?? true;
        if (isFooter && willBeEnabled && CountEnabledFooterButtons(existing) >= MaxFooterButtons)
        {
            await ShowFooterLimitDialogAsync();
            return;
        }

        string actionType = typeCombo.SelectedIndex switch
        {
            0 => "exe",
            1 => "uri",
            2 => "builtin",
            _ => "command"
        };

        string finalTitle = string.IsNullOrWhiteSpace(titleBox.Text) ? Loc.T("ca_dlg_custom_def") : titleBox.Text.Trim();
        string finalTarget = targetBox.Text.Trim();
        string finalPlacement = isFooter ? "footer" : "tile";
        bool finalRunAsAdmin = runAsAdminCheck.IsChecked == true;
        bool finalClose = closeCheck.IsChecked == true;

        if (existing != null)
        {
            existing.Title = finalTitle;
            existing.Glyph = selectedGlyph;
            existing.IconDarkPath = selectedDarkPath;
            existing.IconLightPath = selectedLightPath;
            existing.ActionType = actionType;
            existing.Target = finalTarget;
            existing.Placement = finalPlacement;
            existing.RunAsAdmin = finalRunAsAdmin;
            existing.CloseBeforeExecute = finalClose;
        }
        else
        {
            App.Config.Current.CustomActions.Add(new CustomActionItem
            {
                Id = Guid.NewGuid().ToString("N")[..8],
                Title = finalTitle,
                Glyph = selectedGlyph,
                IconDarkPath = selectedDarkPath,
                IconLightPath = selectedLightPath,
                ActionType = actionType,
                Target = finalTarget,
                Placement = finalPlacement,
                RunAsAdmin = finalRunAsAdmin,
                CloseBeforeExecute = finalClose,
                Enabled = true
            });
        }

        App.Config.Save();
        Populate();
    }
}
