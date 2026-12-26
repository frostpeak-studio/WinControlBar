using System.Diagnostics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using WinControlBar.App.Services;

namespace WinControlBar.App.Views;

public sealed partial class SettingsPage : Page
{
    private bool _initializing;

    public SettingsPage()
    {
        InitializeComponent();
        Loaded += SettingsPage_Loaded;
        Unloaded += SettingsPage_Unloaded;
    }

    private void SettingsPage_Loaded(object sender, RoutedEventArgs e)
    {
        Loc.LanguageChanged += OnLanguageChanged;
        _initializing = true;
        SelectCurrentLanguageInCombo();
        AutoStartToggle.IsOn = StartupService.IsAutoStartEnabled();
        TrayToggle.IsOn = App.Config.Current.MinimizeToTray;
        ShowTrayToggle.IsOn = App.Config.Current.ShowTrayIcon;
        RememberPosToggle.IsOn = App.Config.Current.RememberScrollPosition;
        _initializing = false;
        ApplyLanguage();
    }

    private void SettingsPage_Unloaded(object sender, RoutedEventArgs e)
    {
        Loc.LanguageChanged -= OnLanguageChanged;
    }

    private void OnLanguageChanged() => DispatcherQueue.TryEnqueue(ApplyLanguage);

    private void ApplyLanguage()
    {
        StTitleText.Text = Loc.T("st_title");
        LangLabelText.Text = Loc.T("st_lang_label");
        LangDescText.Text = Loc.T("st_lang_desc");
        AutoStartTitleText.Text = Loc.T("st_autostart_title");
        AutoStartDescText.Text = Loc.T("st_autostart_desc");
        TrayTitleText.Text = Loc.T("st_tray_title");
        TrayDescText.Text = Loc.T("st_tray_desc");
        ShowTrayTitleText.Text = Loc.T("st_show_tray_title");
        ShowTrayDescText.Text = Loc.T("st_show_tray_desc");
        RememberPosTitleText.Text = Loc.T("st_remember_pos_title");
        RememberPosDescText.Text = Loc.T("st_remember_pos_desc");
        DataTitleText.Text = Loc.T("st_data_title");
        DataDirText.Text = string.Format(Loc.T("st_data_dir_fmt"), ConfigService.DataDir);
        OpenDataDirBtn.Content = Loc.T("st_open_dir");
        ResetDefaultsBtn.Content = Loc.T("st_reset_cfg");
        ExitAppBtn.Content = Loc.T("st_exit");
        AboutTitleText.Text = Loc.T("st_about_title");
        AboutVerText.Text = Loc.T("st_about_ver");
        LicenseSubtitleText.Text = Loc.T("st_license_sub");
        LicenseBodyText.Text = Loc.T("st_license_body");
        CopyrightTitleText.Text = Loc.T("st_copyright_title");
    }

    private void SelectCurrentLanguageInCombo()
    {
        for (int i = 0; i < LangCombo.Items.Count; i++)
        {
            if (LangCombo.Items[i] is ComboBoxItem cbi &&
                cbi.Tag is string tag &&
                string.Equals(tag, Loc.CurrentLanguage, StringComparison.OrdinalIgnoreCase))
            {
                LangCombo.SelectedIndex = i;
                return;
            }
        }
        LangCombo.SelectedIndex = 0;
    }

    private void LangCombo_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_initializing) return;
        if (LangCombo.SelectedItem is ComboBoxItem cbi && cbi.Tag is string tag)
        {
            App.Config.Current.Language = tag;
            App.Config.Save(notifyHook: true);
            Loc.SetLanguage(tag);
        }
    }

    private void AutoStartToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_initializing) return;
        StartupService.SetAutoStart(AutoStartToggle.IsOn);
    }

    private void TrayToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_initializing) return;
        App.Config.Current.MinimizeToTray = TrayToggle.IsOn;
        App.Config.Save(notifyHook: false);
    }

    private void ShowTrayToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_initializing) return;
        App.Config.Current.ShowTrayIcon = ShowTrayToggle.IsOn;
        App.Config.Save(notifyHook: false);
        App.MainWindowInstance?.SetTrayIconVisible(ShowTrayToggle.IsOn);
    }

    private void RememberPosToggle_Toggled(object sender, RoutedEventArgs e)
    {
        if (_initializing) return;
        App.Config.Current.RememberScrollPosition = RememberPosToggle.IsOn;
        App.Config.Save(notifyHook: true);
    }

    private void OpenDataDir_Click(object sender, RoutedEventArgs e)
    {
        Directory.CreateDirectory(ConfigService.DataDir);
        Process.Start(new ProcessStartInfo("explorer.exe", ConfigService.DataDir) { UseShellExecute = true });
    }

    private void ResetDefaults_Click(object sender, RoutedEventArgs e)
    {
        Loc.SetLanguage("");
        App.Config.ResetDefaults();
        _initializing = true;
        SelectCurrentLanguageInCombo();
        TrayToggle.IsOn = App.Config.Current.MinimizeToTray;
        ShowTrayToggle.IsOn = App.Config.Current.ShowTrayIcon;
        RememberPosToggle.IsOn = App.Config.Current.RememberScrollPosition;
        App.MainWindowInstance?.SetTrayIconVisible(ShowTrayToggle.IsOn);
        _initializing = false;
        ApplyLanguage();
    }

    private void ExitApp_Click(object sender, RoutedEventArgs e)
    {
        App.MainWindowInstance?.ExitApplication();
    }

    private void CopyrightCard_Click(object sender, RoutedEventArgs e)
    {
        Process.Start(new ProcessStartInfo("https://frostpeak.studio") { UseShellExecute = true });
    }

    private void StudioBucketCard_Click(object sender, RoutedEventArgs e)
    {
        Process.Start(new ProcessStartInfo("https://bucket.frostpeak.app/Studio/WinControlBar/") { UseShellExecute = true });
    }

    private void GitHubCard_Click(object sender, RoutedEventArgs e)
    {
        Process.Start(new ProcessStartInfo("https://github.com/frostpeak-studio/WinControlBar") { UseShellExecute = true });
    }
}
