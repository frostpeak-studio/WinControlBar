using System.Runtime.InteropServices;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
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
    public static string? PendingExpandFolderId { get; set; }
    private readonly HashSet<string> _expandedFolderIds = new(StringComparer.OrdinalIgnoreCase);

    public void FocusFolder(string folderId)
    {
        if (string.IsNullOrWhiteSpace(folderId)) return;
        PendingExpandFolderId = folderId;
        _expandedFolderIds.Add(folderId);
        Populate();
    }

    private sealed record BuiltinActionDef(string Key, string LocKey, string DefaultGlyph, bool IsStateful = false, bool IsMonitor = false);

    private static readonly BuiltinActionDef[] BuiltinActions =
    {

        new("mute_mic",          "ca_bi_mute_mic",          "\uE720", IsStateful: true),
        new("keep_awake",        "ca_bi_keep_awake",        "\uEA80", IsStateful: true),
        new("system_proxy",      "ca_bi_system_proxy",      "\uE774", IsStateful: true),

        new("monitor_cpu",       "ca_bi_monitor_cpu",       "\uE950", IsMonitor: true),
        new("monitor_gpu",       "ca_bi_monitor_gpu",       "\uF211", IsMonitor: true),
        new("monitor_ram",       "ca_bi_monitor_ram",       "\uE964", IsMonitor: true),

        new("screenshot",        "ca_bi_screenshot",        "\uE350"),
        new("screen_record",     "ca_bi_screen_record",     "\uEE51"),
        new("clipboard_history", "ca_bi_clipboard_history", "\uE77F"),
        new("empty_recycle_bin", "ca_bi_empty_recycle_bin", "\uE74D"),
        new("restart_explorer",  "ca_bi_restart_explorer",  "\uE72C"),

        new("taskmgr",           "ca_bi_taskmgr",           "\uE9D9"),
        new("settings_display",  "ca_bi_settings_display",  "\uE7F8"),
        new("settings_sound",    "ca_bi_settings_sound",    "\uE767"),

        new("lock",              "ca_bi_lock",              "\uE72E"),
        new("screenoff",         "ca_bi_screenoff",         "\uE7F4"),
        new("sleep",             "ca_bi_sleep",             "\uE708"),
        new("hibernate",         "ca_bi_hibernate",         "\uE7E8"),
    };

    private static BuiltinActionDef? FindBuiltinDef(string? key) =>
        BuiltinActions.FirstOrDefault(b => string.Equals(b.Key, key, StringComparison.OrdinalIgnoreCase));

    private static async Task<(string glyph, string darkPath, string lightPath)> ResolveRecommendedIconAsync(
        string actionType, string target)
    {
        switch (actionType)
        {
            case "exe":
                if (IconService.IsExecutableTarget(target))
                {
                    var extracted = await IconService.TryImportExecutableIconAsync(target);
                    if (extracted != null)
                        return ("\uE737", extracted.DarkPath, extracted.LightPath);
                    return ("\uE737", "", "");
                }
                return string.IsNullOrWhiteSpace(target)
                    ? ("\uE737", "", "")
                    : ("\uE8A5", "", "");
            case "command":
                return ("\uE756", "", "");
            case "uri":
                return ("\uE713", "", "");
            case "hotkey":
                return ("\uE7B8", "", "");
            case "webhook":
                return ("\uF22C", "", "");
            case "builtin":
                var def = BuiltinActions.FirstOrDefault(b =>
                    string.Equals(b.Key, target, StringComparison.OrdinalIgnoreCase));
                return (def?.DefaultGlyph ?? "\uE735", "", "");
            default:
                return ("\uE8B7", "", "");
        }
    }

    private static string FormatActionSummary(string actionType, string target, string webhookMethod = "POST", string webhookOffUrl = "")
    {
        if (string.Equals(actionType, "builtin", StringComparison.OrdinalIgnoreCase))
        {
            var def = FindBuiltinDef(target);
            return def != null ? $"[builtin] {Loc.T(def.LocKey)}" : $"[builtin] {target}";
        }
        if (string.Equals(actionType, "webhook", StringComparison.OrdinalIgnoreCase))
        {
            string m = string.IsNullOrWhiteSpace(webhookMethod) ? "POST" : webhookMethod.ToUpperInvariant();
            string badge = !string.IsNullOrWhiteSpace(webhookOffUrl) ? $"webhook · {Loc.T("ca_wh_toggle_badge")}" : $"webhook · {m}";
            return $"[{badge}] {target}";
        }
        if (string.Equals(actionType, "hotkey", StringComparison.OrdinalIgnoreCase))
        {
            return $"[hotkey] {FormatHotkeyDisplay(target)}";
        }
        return $"[{actionType}] {target}";
    }

    private static string FormatActionSummary(CustomActionItem act) =>
        FormatActionSummary(act.ActionType, act.Target, act.WebhookMethod, act.WebhookOffUrl);

    private static string FormatHotkeyDisplay(string? combo)
    {
        if (string.IsNullOrWhiteSpace(combo)) return Loc.T("ca_dlg_hotkey_empty");
        var parts = combo.Split('+', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);
        return parts.Length == 0 ? Loc.T("ca_dlg_hotkey_empty") : string.Join(" + ", parts);
    }

    private static string VkToCanonicalToken(uint vk) => vk switch
    {
        0xA2 or 0xA3 or 0x11 => "Ctrl",
        0xA0 or 0xA1 or 0x10 => "Shift",
        0xA4 or 0xA5 or 0x12 => "Alt",
        0x5B or 0x5C => "Win",
        0x09 => "Tab",
        0x0D => "Enter",
        0x20 => "Space",
        0x08 => "Backspace",
        0x2E => "Delete",
        0x2D => "Insert",
        0x24 => "Home",
        0x23 => "End",
        0x21 => "PageUp",
        0x22 => "PageDown",
        0x26 => "Up",
        0x28 => "Down",
        0x25 => "Left",
        0x27 => "Right",
        0x2C => "PrtSc",
        0x14 => "CapsLock",
        0x13 => "Pause",
        0x90 => "NumLock",
        0x91 => "ScrollLock",
        0xB3 => "MediaPlayPause",
        0xB0 => "MediaNext",
        0xB1 => "MediaPrev",
        0xB2 => "MediaStop",
        0xAF => "VolUp",
        0xAE => "VolDown",
        0xAD => "VolMute",
        0xBD => "Minus",
        0xBB => "Equal",
        0xDB => "LBracket",
        0xDD => "RBracket",
        0xDC => "Backslash",
        0xBA => "Semicolon",
        0xDE => "Quote",
        0xBC => "Comma",
        0xBE => "Period",
        0xBF => "Slash",
        0xC0 => "Tilde",
        >= 0x41 and <= 0x5A => ((char)vk).ToString(),
        >= 0x30 and <= 0x39 => ((char)vk).ToString(),
        >= 0x70 and <= 0x87 => $"F{vk - 0x70 + 1}",
        >= 0x60 and <= 0x69 => $"Num{vk - 0x60}",
        _ => $"VK_{vk:X2}"
    };

    private delegate IntPtr LowLevelKeyboardProc(int nCode, IntPtr wParam, IntPtr lParam);

    [StructLayout(LayoutKind.Sequential)]
    private struct KBDLLHOOKSTRUCT
    {
        public uint vkCode;
        public uint scanCode;
        public uint flags;
        public uint time;
        public IntPtr dwExtraInfo;
    }

    [DllImport("user32.dll", SetLastError = true)]
    private static extern IntPtr SetWindowsHookExW(int idHook, LowLevelKeyboardProc lpfn, IntPtr hMod, uint dwThreadId);

    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool UnhookWindowsHookEx(IntPtr hhk);

    [DllImport("user32.dll")]
    private static extern IntPtr CallNextHookEx(IntPtr hhk, int nCode, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    private static extern IntPtr GetForegroundWindow();

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr GetModuleHandleW(string? lpModuleName);

    private Task<string> ShowHotkeyRecorderPopupAsync(string initialCombo)
    {
        var tcs = new TaskCompletionSource<string>();
        var keys = new List<string>();
        if (!string.IsNullOrWhiteSpace(initialCombo))
        {
            foreach (var p in initialCombo.Split('+', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
            {
                if (keys.Count < 4) keys.Add(p);
            }
        }

        var displayText = new TextBlock
        {
            FontSize = 22,
            FontWeight = FontWeights.SemiBold,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            TextAlignment = TextAlignment.Center,
            TextWrapping = TextWrapping.Wrap
        };

        void RefreshDisplay()
        {
            if (keys.Count == 0)
            {
                displayText.Text = Loc.T("ca_dlg_hotkey_press");
                displayText.Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
            }
            else
            {
                displayText.Text = string.Join(" + ", keys);
                displayText.Foreground = (Brush)Application.Current.Resources["TextFillColorPrimaryBrush"];
            }
        }
        RefreshDisplay();

        var clearBtn = new Button
        {
            Content = new FontIcon { Glyph = "\uE74D", FontSize = 14 },
            Padding = new Thickness(8),
            Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
            BorderThickness = new Thickness(0)
        };
        ToolTipService.SetToolTip(clearBtn, Loc.T("ca_dlg_hotkey_clear"));
        AutomationProperties.SetName(clearBtn, Loc.T("ca_dlg_hotkey_clear"));

        var closeBtn = new Button
        {
            Content = new FontIcon { Glyph = "\uE711", FontSize = 14 },
            Padding = new Thickness(8),
            Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent),
            BorderThickness = new Thickness(0)
        };
        ToolTipService.SetToolTip(closeBtn, Loc.T("ca_dlg_hotkey_close"));
        AutomationProperties.SetName(closeBtn, Loc.T("ca_dlg_hotkey_close"));

        var topRightBar = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Spacing = 4,
            HorizontalAlignment = HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Top
        };
        topRightBar.Children.Add(clearBtn);
        topRightBar.Children.Add(closeBtn);

        var hintText = new TextBlock
        {
            Text = Loc.T("ca_dlg_hotkey_hint"),
            FontSize = 12,
            Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Bottom,
            TextAlignment = TextAlignment.Center,
            Margin = new Thickness(0, 0, 0, 4)
        };

        var cardGrid = new Grid();
        cardGrid.Children.Add(displayText);
        cardGrid.Children.Add(topRightBar);
        cardGrid.Children.Add(hintText);

        var card = new Border
        {
            Width = 380,
            Height = 210,
            CornerRadius = new CornerRadius(10),
            Padding = new Thickness(16),
            Background = (Brush)Application.Current.Resources["SolidBackgroundFillColorBaseBrush"],
            BorderBrush = (Brush)Application.Current.Resources["SurfaceStrokeColorDefaultBrush"],
            BorderThickness = new Thickness(1),
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Child = cardGrid
        };

        var rootSize = XamlRoot?.Size ?? new Windows.Foundation.Size(960, 640);
        var backdrop = new Grid
        {
            Width = rootSize.Width,
            Height = rootSize.Height,
            Background = new SolidColorBrush(Windows.UI.Color.FromArgb(0x88, 0x00, 0x00, 0x00))
        };
        backdrop.Children.Add(card);

        var popup = new Popup
        {
            XamlRoot = XamlRoot,
            Child = backdrop,
            IsLightDismissEnabled = false
        };

        IntPtr hookHandle = IntPtr.Zero;
        LowLevelKeyboardProc? hookProc = null;
        long lastEscTicks = 0;
        var mainWin = App.MainWindowInstance;
        IntPtr mainHwnd = mainWin != null ? WindowNative.GetWindowHandle(mainWin) : IntPtr.Zero;
        Windows.Foundation.TypedEventHandler<object, WindowActivatedEventArgs>? onWinActivated = null;

        void CloseAndFinish()
        {
            if (mainWin != null && onWinActivated != null)
            {
                mainWin.Activated -= onWinActivated;
                onWinActivated = null;
            }
            if (hookHandle != IntPtr.Zero)
            {
                UnhookWindowsHookEx(hookHandle);
                hookHandle = IntPtr.Zero;
            }
            hookProc = null;
            popup.IsOpen = false;
            tcs.TrySetResult(string.Join("+", keys));
        }

        if (mainWin != null)
        {
            onWinActivated = (_, args) =>
            {
                if (args.WindowActivationState == WindowActivationState.Deactivated)
                {
                    DispatcherQueue.TryEnqueue(CloseAndFinish);
                }
            };
            mainWin.Activated += onWinActivated;
        }

        clearBtn.Click += (_, _) =>
        {
            keys.Clear();
            lastEscTicks = 0;
            RefreshDisplay();
        };
        closeBtn.Click += (_, _) => CloseAndFinish();
        popup.Closed += (_, _) => CloseAndFinish();
        backdrop.Unloaded += (_, _) => CloseAndFinish();

        const int WH_KEYBOARD_LL = 13;
        const int WM_KEYDOWN = 0x0100;
        const int WM_SYSKEYDOWN = 0x0104;
        const int WM_KEYUP = 0x0101;
        const int WM_SYSKEYUP = 0x0105;

        hookProc = (nCode, wParam, lParam) =>
        {
            if (nCode >= 0 && (mainHwnd == IntPtr.Zero || GetForegroundWindow() == mainHwnd))
            {
                int msg = wParam.ToInt32();
                if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN)
                {
                    var kb = Marshal.PtrToStructure<KBDLLHOOKSTRUCT>(lParam);
                    uint vk = kb.vkCode;
                    DispatcherQueue.TryEnqueue(() =>
                    {
                        if (vk == 0x1B)
                        {
                            long now = Environment.TickCount64;
                            if (lastEscTicks != 0 && (now - lastEscTicks) <= 800)
                            {
                                keys.Clear();
                                lastEscTicks = 0;
                                RefreshDisplay();
                            }
                            else
                            {
                                lastEscTicks = now;
                            }
                            return;
                        }
                        lastEscTicks = 0;
                        string token = VkToCanonicalToken(vk);
                        if (keys.Count < 4 && !keys.Contains(token, StringComparer.OrdinalIgnoreCase))
                        {
                            keys.Add(token);
                            RefreshDisplay();
                        }
                    });
                    return (IntPtr)1;
                }
                if (msg == WM_KEYUP || msg == WM_SYSKEYUP)
                {
                    return (IntPtr)1;
                }
            }
            return CallNextHookEx(hookHandle, nCode, wParam, lParam);
        };

        hookHandle = SetWindowsHookExW(WH_KEYBOARD_LL, hookProc, GetModuleHandleW(null), 0);
        popup.IsOpen = true;
        return tcs.Task;
    }

    private sealed class ActionEditorFields
    {
        public StackPanel Container { get; init; } = new();
        public Func<string> GetActionType { get; init; } = () => "exe";
        public Func<string> GetTarget { get; init; } = () => "";
        public Func<string> GetWebhookMethod { get; init; } = () => "POST";
        public Func<string> GetWebhookHeaders { get; init; } = () => "";
        public Func<string> GetWebhookBody { get; init; } = () => "";
        public Func<string> GetWebhookOffUrl { get; init; } = () => "";
        public Func<string> GetWebhookOffMethod { get; init; } = () => "POST";
        public Func<string> GetWebhookOffHeaders { get; init; } = () => "";
        public Func<string> GetWebhookOffBody { get; init; } = () => "";
        public Func<string> GetWebhookStatusUrl { get; init; } = () => "";
        public Func<string> GetWebhookStatusMethod { get; init; } = () => "GET";
        public Func<string> GetWebhookStatusHeaders { get; init; } = () => "";
        public Func<string> GetWebhookStatusBody { get; init; } = () => "";
        public Func<int> GetWebhookPollIntervalSec { get; init; } = () => 5;
        public Func<string> GetWebhookMatchType { get; init; } = () => "contains";
        public Func<string> GetWebhookMatchValue { get; init; } = () => "";
        public Func<string> GetMonitorSpeed { get; init; } = () => "medium";
        public Func<bool> GetRunAsAdmin { get; init; } = () => false;
        public Func<bool> GetCloseBeforeExecute { get; init; } = () => false;
    }

    private ActionEditorFields BuildActionEditorFields(
        string initialActionType,
        string initialTarget,
        string initialWebhookMethod,
        string initialWebhookHeaders,
        string initialWebhookBody,
        string initialMonitorSpeed,
        bool initialRunAsAdmin,
        bool initialCloseBeforeExecute,
        Action<string, BuiltinActionDef?>? onActionSelectionChanged = null,
        string initialWebhookOffUrl = "",
        string initialWebhookOffMethod = "POST",
        string initialWebhookOffHeaders = "",
        string initialWebhookOffBody = "",
        string initialWebhookStatusUrl = "",
        string initialWebhookStatusMethod = "GET",
        string initialWebhookStatusHeaders = "",
        string initialWebhookStatusBody = "",
        int initialWebhookPollIntervalSec = 5,
        string initialWebhookMatchType = "contains",
        string initialWebhookMatchValue = "")
    {

        var typeCombo = new ComboBox { Header = Loc.T("ca_dlg_type"), HorizontalAlignment = HorizontalAlignment.Stretch };
        typeCombo.Items.Add(Loc.T("ca_dlg_type_exe"));
        typeCombo.Items.Add(Loc.T("ca_dlg_type_cmd"));
        typeCombo.Items.Add(Loc.T("ca_dlg_type_uri"));
        typeCombo.Items.Add(Loc.T("ca_dlg_type_hotkey"));
        typeCombo.Items.Add(Loc.T("ca_dlg_type_webhook"));
        typeCombo.Items.Add(Loc.T("ca_dlg_type_builtin"));
        typeCombo.SelectedIndex = initialActionType switch
        {
            "exe" => 0,
            "command" => 1,
            "uri" => 2,
            "hotkey" => 3,
            "webhook" => 4,
            "builtin" => 5,
            _ => 0
        };

        var targetHeader = new TextBlock { Text = Loc.T("ca_dlg_target") };
        var targetBox = new TextBox
        {
            PlaceholderText = Loc.T("ca_dlg_target_exe_ph"),
            Text = (initialActionType == "builtin" || initialActionType == "hotkey" || initialActionType == "webhook") ? "" : initialTarget
        };
        var browseBtn = new Button
        {
            Content = Loc.T("ca_dlg_browse"),
            VerticalAlignment = VerticalAlignment.Stretch
        };
        browseBtn.Click += async (_, _) =>
        {
            try
            {
                var picker = new FileOpenPicker
                {
                    ViewMode = PickerViewMode.List,
                    SuggestedStartLocation = PickerLocationId.ComputerFolder
                };
                picker.FileTypeFilter.Add("*");
                if (App.MainWindowInstance != null)
                {
                    IntPtr hwnd = WindowNative.GetWindowHandle(App.MainWindowInstance);
                    InitializeWithWindow.Initialize(picker, hwnd);
                }
                var file = await picker.PickSingleFileAsync();
                if (file != null) targetBox.Text = file.Path;
            }
            catch { }
        };
        var targetInputGrid = new Grid { ColumnSpacing = 8 };
        targetInputGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        targetInputGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        Grid.SetColumn(targetBox, 0);
        Grid.SetColumn(browseBtn, 1);
        targetInputGrid.Children.Add(targetBox);
        targetInputGrid.Children.Add(browseBtn);
        var standardTargetPanel = new StackPanel { Spacing = 6 };
        standardTargetPanel.Children.Add(targetHeader);
        standardTargetPanel.Children.Add(targetInputGrid);

        string recordedHotkey = initialActionType == "hotkey" ? initialTarget : "";
        var hotkeyPreviewBox = new TextBox
        {
            IsReadOnly = true,
            Text = FormatHotkeyDisplay(recordedHotkey)
        };
        var recordHotkeyBtn = new Button
        {
            Content = Loc.T("ca_dlg_hotkey_record"),
            VerticalAlignment = VerticalAlignment.Stretch
        };
        recordHotkeyBtn.Click += async (_, _) =>
        {
            recordedHotkey = await ShowHotkeyRecorderPopupAsync(recordedHotkey);
            hotkeyPreviewBox.Text = FormatHotkeyDisplay(recordedHotkey);
        };
        var hotkeyRowGrid = new Grid { ColumnSpacing = 8 };
        hotkeyRowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        hotkeyRowGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        Grid.SetColumn(hotkeyPreviewBox, 0);
        Grid.SetColumn(recordHotkeyBtn, 1);
        hotkeyRowGrid.Children.Add(hotkeyPreviewBox);
        hotkeyRowGrid.Children.Add(recordHotkeyBtn);
        var hotkeyPanel = new StackPanel { Spacing = 6 };
        hotkeyPanel.Children.Add(new TextBlock { Text = Loc.T("ca_dlg_type_hotkey") });
        hotkeyPanel.Children.Add(hotkeyRowGrid);

        var builtinCombo = new ComboBox
        {
            Header = Loc.T("ca_dlg_builtin_select"),
            HorizontalAlignment = HorizontalAlignment.Stretch
        };
        int selBuiltin = 0;
        for (int i = 0; i < BuiltinActions.Length; i++)
        {
            builtinCombo.Items.Add(new ComboBoxItem { Content = Loc.T(BuiltinActions[i].LocKey), Tag = BuiltinActions[i].Key });
            if (string.Equals(initialTarget, BuiltinActions[i].Key, StringComparison.OrdinalIgnoreCase))
                selBuiltin = i;
        }
        builtinCombo.SelectedIndex = selBuiltin;

        var monitorSpeedCombo = new ComboBox
        {
            Header = Loc.T("ca_dlg_monitor_speed"),
            HorizontalAlignment = HorizontalAlignment.Stretch
        };
        monitorSpeedCombo.Items.Add(new ComboBoxItem { Content = Loc.T("ca_speed_slow"), Tag = "slow" });
        monitorSpeedCombo.Items.Add(new ComboBoxItem { Content = Loc.T("ca_speed_medium"), Tag = "medium" });
        monitorSpeedCombo.Items.Add(new ComboBoxItem { Content = Loc.T("ca_speed_fast"), Tag = "fast" });
        monitorSpeedCombo.SelectedIndex = initialMonitorSpeed?.ToLowerInvariant() switch
        {
            "slow" => 0,
            "fast" => 2,
            _ => 1
        };

        string[] methods = { "POST", "GET", "PUT", "DELETE" };
        ComboBox MakeMethodCombo(string initMethod)
        {
            var cb = new ComboBox
            {
                Header = Loc.T("ca_dlg_webhook_method"),
                HorizontalAlignment = HorizontalAlignment.Stretch
            };
            int sel = 0;
            for (int i = 0; i < methods.Length; i++)
            {
                cb.Items.Add(methods[i]);
                if (string.Equals(initMethod, methods[i], StringComparison.OrdinalIgnoreCase)) sel = i;
            }
            cb.SelectedIndex = sel;
            return cb;
        }
        TextBox MakeMultilineBox(string headerKey, string phKey, string text, double minH, double maxH) => new()
        {
            Header = Loc.T(headerKey),
            PlaceholderText = Loc.T(phKey),
            AcceptsReturn = true,
            TextWrapping = TextWrapping.Wrap,
            MinHeight = minH,
            MaxHeight = maxH,
            Text = text
        };
        Expander MakeWhExpander(string headerKey, UIElement content) => new()
        {
            Header = Loc.T(headerKey),
            Content = content,
            HorizontalAlignment = HorizontalAlignment.Stretch,
            HorizontalContentAlignment = HorizontalAlignment.Stretch,
            IsExpanded = false
        };

        var webhookMethodCombo = MakeMethodCombo(initialWebhookMethod);
        var webhookUrlBox = new TextBox
        {
            Header = Loc.T("ca_dlg_webhook_url"),
            PlaceholderText = Loc.T("ca_dlg_webhook_url_ph"),
            Text = initialActionType == "webhook" ? initialTarget : ""
        };
        var webhookHeadersBox = MakeMultilineBox("ca_dlg_webhook_headers", "ca_dlg_webhook_headers_ph", initialWebhookHeaders, 60, 110);
        var webhookBodyBox = MakeMultilineBox("ca_dlg_webhook_body", "ca_dlg_webhook_body_ph", initialWebhookBody, 68, 130);
        var whOnContent = new StackPanel { Spacing = 10 };
        whOnContent.Children.Add(webhookMethodCombo);
        whOnContent.Children.Add(webhookUrlBox);
        whOnContent.Children.Add(webhookHeadersBox);
        whOnContent.Children.Add(webhookBodyBox);
        var whOnExpander = MakeWhExpander("ca_dlg_wh_on_section", whOnContent);

        var whOffHint = new TextBlock
        {
            Text = Loc.T("ca_dlg_wh_off_hint"),
            FontSize = 12,
            Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
            TextWrapping = TextWrapping.Wrap
        };
        var whOffMethodCombo = MakeMethodCombo(string.IsNullOrWhiteSpace(initialWebhookOffMethod) ? "POST" : initialWebhookOffMethod);
        var whOffUrlBox = new TextBox
        {
            Header = Loc.T("ca_dlg_webhook_url"),
            PlaceholderText = Loc.T("ca_dlg_webhook_url_ph"),
            Text = initialWebhookOffUrl
        };
        var whOffHeadersBox = MakeMultilineBox("ca_dlg_webhook_headers", "ca_dlg_webhook_headers_ph", initialWebhookOffHeaders, 56, 100);
        var whOffBodyBox = MakeMultilineBox("ca_dlg_webhook_body", "ca_dlg_webhook_body_ph", initialWebhookOffBody, 60, 110);
        var whOffContent = new StackPanel { Spacing = 10 };
        whOffContent.Children.Add(whOffHint);
        whOffContent.Children.Add(whOffMethodCombo);
        whOffContent.Children.Add(whOffUrlBox);
        whOffContent.Children.Add(whOffHeadersBox);
        whOffContent.Children.Add(whOffBodyBox);
        var whOffExpander = MakeWhExpander("ca_dlg_wh_off_section", whOffContent);

        var whStatusMethodCombo = MakeMethodCombo(string.IsNullOrWhiteSpace(initialWebhookStatusMethod) ? "GET" : initialWebhookStatusMethod);
        var whStatusUrlBox = new TextBox
        {
            Header = Loc.T("ca_dlg_wh_status_url"),
            PlaceholderText = Loc.T("ca_dlg_wh_status_url_ph"),
            Text = initialWebhookStatusUrl
        };
        var whStatusHeadersBox = MakeMultilineBox("ca_dlg_webhook_headers", "ca_dlg_webhook_headers_ph", initialWebhookStatusHeaders, 52, 96);
        var whStatusBodyBox = MakeMultilineBox("ca_dlg_webhook_body", "ca_dlg_webhook_body_ph", initialWebhookStatusBody, 52, 96);
        var whPollCombo = new ComboBox
        {
            Header = Loc.T("ca_dlg_wh_poll"),
            HorizontalAlignment = HorizontalAlignment.Stretch
        };
        int[] pollValues = { 0, 2, 5, 10, 30 };
        string[] pollKeys = { "ca_wh_poll_open", "ca_wh_poll_2s", "ca_wh_poll_5s", "ca_wh_poll_10s", "ca_wh_poll_30s" };
        int selPoll = 2;
        for (int i = 0; i < pollValues.Length; i++)
        {
            whPollCombo.Items.Add(new ComboBoxItem { Content = Loc.T(pollKeys[i]), Tag = pollValues[i] });
            if (initialWebhookPollIntervalSec == pollValues[i]) selPoll = i;
        }
        whPollCombo.SelectedIndex = selPoll;

        var whMatchTypeCombo = new ComboBox
        {
            Header = Loc.T("ca_dlg_wh_match_type"),
            HorizontalAlignment = HorizontalAlignment.Stretch
        };
        string[] matchTags = { "contains", "equals", "not_contains", "json_field", "status_code" };
        string[] matchKeys = { "ca_wh_match_contains", "ca_wh_match_equals", "ca_wh_match_not_contains", "ca_wh_match_json", "ca_wh_match_status" };
        int selMatch = 0;
        for (int i = 0; i < matchTags.Length; i++)
        {
            whMatchTypeCombo.Items.Add(new ComboBoxItem { Content = Loc.T(matchKeys[i]), Tag = matchTags[i] });
            if (string.Equals(initialWebhookMatchType, matchTags[i], StringComparison.OrdinalIgnoreCase)) selMatch = i;
        }
        whMatchTypeCombo.SelectedIndex = selMatch;

        var whMatchValBox = new TextBox
        {
            Header = Loc.T("ca_dlg_wh_match_val"),
            PlaceholderText = Loc.T("ca_dlg_wh_match_val_ph"),
            Text = initialWebhookMatchValue
        };

        var whStatusContent = new StackPanel { Spacing = 10 };
        whStatusContent.Children.Add(whStatusMethodCombo);
        whStatusContent.Children.Add(whStatusUrlBox);
        whStatusContent.Children.Add(whStatusHeadersBox);
        whStatusContent.Children.Add(whStatusBodyBox);
        whStatusContent.Children.Add(whPollCombo);
        whStatusContent.Children.Add(whMatchTypeCombo);
        whStatusContent.Children.Add(whMatchValBox);

        var whStatusExpander = MakeWhExpander("ca_dlg_wh_status_section", whStatusContent);

        var webhookPanel = new StackPanel { Spacing = 8 };
        webhookPanel.Children.Add(whOnExpander);
        webhookPanel.Children.Add(whOffExpander);
        webhookPanel.Children.Add(whStatusExpander);

        var runAsAdminCheck = new CheckBox
        {
            Content = Loc.T("ca_run_as_admin"),
            IsChecked = initialRunAsAdmin
        };
        var closeCheck = new CheckBox
        {
            Content = Loc.T("ca_close_first"),
            IsChecked = initialCloseBeforeExecute
        };

        string GetSelectedType() => typeCombo.SelectedIndex switch
        {
            0 => "exe",
            1 => "command",
            2 => "uri",
            3 => "hotkey",
            4 => "webhook",
            _ => "builtin"
        };

        void UpdateVisibility()
        {
            string t = GetSelectedType();
            standardTargetPanel.Visibility = (t == "exe" || t == "command" || t == "uri") ? Visibility.Visible : Visibility.Collapsed;
            browseBtn.Visibility = (t == "exe") ? Visibility.Visible : Visibility.Collapsed;
            hotkeyPanel.Visibility = (t == "hotkey") ? Visibility.Visible : Visibility.Collapsed;
            webhookPanel.Visibility = (t == "webhook") ? Visibility.Visible : Visibility.Collapsed;
            builtinCombo.Visibility = (t == "builtin") ? Visibility.Visible : Visibility.Collapsed;

            if (t == "exe") targetBox.PlaceholderText = Loc.T("ca_dlg_target_exe_ph");
            else if (t == "command") targetBox.PlaceholderText = Loc.T("ca_dlg_target_cmd_ph");
            else if (t == "uri") targetBox.PlaceholderText = Loc.T("ca_dlg_target_uri_ph");

            string biKey = (builtinCombo.SelectedItem as ComboBoxItem)?.Tag as string ?? "";
            bool isMonitor = (t == "builtin") &&
                (biKey == "monitor_cpu" || biKey == "monitor_gpu" || biKey == "monitor_ram");
            monitorSpeedCombo.Visibility = isMonitor ? Visibility.Visible : Visibility.Collapsed;
            runAsAdminCheck.Visibility = (t == "exe" || t == "command" || (t == "builtin" && biKey == "taskmgr"))
                ? Visibility.Visible : Visibility.Collapsed;

            bool showBody = webhookMethodCombo.SelectedIndex != 1;
            webhookBodyBox.Visibility = showBody ? Visibility.Visible : Visibility.Collapsed;
            whOffBodyBox.Visibility = (whOffMethodCombo.SelectedIndex != 1) ? Visibility.Visible : Visibility.Collapsed;
            whStatusBodyBox.Visibility = (whStatusMethodCombo.SelectedIndex != 1) ? Visibility.Visible : Visibility.Collapsed;
        }

        void NotifySelection(bool fromUserChange)
        {
            string t = GetSelectedType();
            BuiltinActionDef? def = null;
            if (t == "builtin")
            {
                int biIdx = builtinCombo.SelectedIndex;
                if (biIdx >= 0 && biIdx < BuiltinActions.Length) def = BuiltinActions[biIdx];
            }
            if (fromUserChange && def != null && def.IsStateful)
            {
                closeCheck.IsChecked = false;
            }
            onActionSelectionChanged?.Invoke(t, def);
        }

        typeCombo.SelectionChanged += (_, _) =>
        {
            UpdateVisibility();
            NotifySelection(fromUserChange: true);
        };
        builtinCombo.SelectionChanged += (_, _) =>
        {
            UpdateVisibility();
            NotifySelection(fromUserChange: true);
        };
        webhookMethodCombo.SelectionChanged += (_, _) => UpdateVisibility();
        whOffMethodCombo.SelectionChanged += (_, _) => UpdateVisibility();
        whStatusMethodCombo.SelectionChanged += (_, _) => UpdateVisibility();

        UpdateVisibility();
        NotifySelection(fromUserChange: false);

        var container = new StackPanel { Spacing = 12 };
        container.Children.Add(typeCombo);
        container.Children.Add(standardTargetPanel);
        container.Children.Add(hotkeyPanel);
        container.Children.Add(builtinCombo);
        container.Children.Add(monitorSpeedCombo);
        container.Children.Add(webhookPanel);
        container.Children.Add(closeCheck);
        container.Children.Add(runAsAdminCheck);

        return new ActionEditorFields
        {
            Container = container,
            GetActionType = GetSelectedType,
            GetTarget = () =>
            {
                string t = GetSelectedType();
                if (t == "builtin") return (builtinCombo.SelectedItem as ComboBoxItem)?.Tag as string ?? "screenshot";
                if (t == "hotkey") return recordedHotkey;
                if (t == "webhook") return webhookUrlBox.Text.Trim();
                return targetBox.Text.Trim();
            },
            GetWebhookMethod = () => webhookMethodCombo.SelectedItem as string ?? "POST",
            GetWebhookHeaders = () => webhookHeadersBox.Text ?? "",
            GetWebhookBody = () => webhookMethodCombo.SelectedIndex == 1 ? "" : (webhookBodyBox.Text ?? ""),
            GetWebhookOffUrl = () => whOffUrlBox.Text.Trim(),
            GetWebhookOffMethod = () => whOffMethodCombo.SelectedItem as string ?? "POST",
            GetWebhookOffHeaders = () => whOffHeadersBox.Text ?? "",
            GetWebhookOffBody = () => whOffMethodCombo.SelectedIndex == 1 ? "" : (whOffBodyBox.Text ?? ""),
            GetWebhookStatusUrl = () => whStatusUrlBox.Text.Trim(),
            GetWebhookStatusMethod = () => whStatusMethodCombo.SelectedItem as string ?? "GET",
            GetWebhookStatusHeaders = () => whStatusHeadersBox.Text ?? "",
            GetWebhookStatusBody = () => whStatusMethodCombo.SelectedIndex == 1 ? "" : (whStatusBodyBox.Text ?? ""),
            GetWebhookPollIntervalSec = () => (whPollCombo.SelectedItem as ComboBoxItem)?.Tag is int pv ? pv : 5,
            GetWebhookMatchType = () => (whMatchTypeCombo.SelectedItem as ComboBoxItem)?.Tag as string ?? "contains",
            GetWebhookMatchValue = () => whMatchValBox.Text ?? "",
            GetMonitorSpeed = () => (monitorSpeedCombo.SelectedItem as ComboBoxItem)?.Tag as string ?? "medium",
            GetRunAsAdmin = () => runAsAdminCheck.Visibility == Visibility.Visible && runAsAdminCheck.IsChecked == true,
            GetCloseBeforeExecute = () => closeCheck.IsChecked == true
        };
    }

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
        CaAddFolderText.Text = Loc.T("ca_add_folder");
        CaAddText.Text = Loc.T("ca_add");
        AutomationProperties.SetName(AddFolderBtn, Loc.T("ca_add_folder"));
        AutomationProperties.SetName(AddActionBtn, Loc.T("ca_add"));
    }

    private int CountEnabledFooterButtons(CustomActionItem? exclude = null) =>
        App.Config.Current.CustomActions.Count(a => a != exclude && a.Enabled && a.ActionType != "folder" && string.IsNullOrEmpty(a.FolderId) && a.Placement == "footer");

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
        FoldersListPanel.Children.Clear();
        ActionsListPanel.Children.Clear();
        var list = App.Config.Current.CustomActions;

        var folders = list.Where(a => string.Equals(a.ActionType, "folder", StringComparison.OrdinalIgnoreCase)).ToList();
        var folderIds = new HashSet<string>(folders.Select(f => f.Id), StringComparer.OrdinalIgnoreCase);

        FoldersListPanel.Visibility = folders.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
        foreach (var folder in folders)
        {
            var children = list.Where(a => !string.Equals(a.ActionType, "folder", StringComparison.OrdinalIgnoreCase) &&
                                           string.Equals(a.FolderId, folder.Id, StringComparison.OrdinalIgnoreCase)).ToList();
            FoldersListPanel.Children.Add(BuildFolderExpander(folder, children));
        }

        var topLevel = list.Where(a =>
            !string.Equals(a.ActionType, "folder", StringComparison.OrdinalIgnoreCase) &&
            (string.IsNullOrEmpty(a.FolderId) || !folderIds.Contains(a.FolderId))).ToList();

        foreach (var act in topLevel.Where(a => !string.Equals(a.Placement, "footer", StringComparison.OrdinalIgnoreCase)))
        {
            ActionsListPanel.Children.Add(BuildActionCard(act, inFolder: false));
        }
        foreach (var act in topLevel.Where(a => string.Equals(a.Placement, "footer", StringComparison.OrdinalIgnoreCase)))
        {
            ActionsListPanel.Children.Add(BuildActionCard(act, inFolder: false));
        }
    }

    private UIElement BuildFolderExpander(CustomActionItem folder, List<CustomActionItem> children)
    {
        var headerGrid = new Grid { ColumnSpacing = 8, Margin = new Thickness(0, 10, 0, 10) };
        headerGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        headerGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        headerGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        headerGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        headerGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var iconBox = new Border
        {
            Width = 34,
            Height = 34,
            Margin = new Thickness(0, 0, 4, 0),
            CornerRadius = new CornerRadius(6),
            Background = (Brush)Application.Current.Resources["SubtleFillColorSecondaryBrush"],
            Child = IconService.CreateIconElement(folder.Glyph, folder.IconDarkPath, folder.IconLightPath, ActualTheme, 16)
        };
        Grid.SetColumn(iconBox, 0);

        var info = new StackPanel { Spacing = 2, VerticalAlignment = VerticalAlignment.Center };
        info.Children.Add(new TextBlock
        {
            Text = folder.Title,
            Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"],
            TextWrapping = TextWrapping.Wrap
        });
        string folderSub = string.Format(Loc.T("ca_folder_sub_fmt"), children.Count);
        if (!string.IsNullOrEmpty(folder.FolderActionType))
        {
            folderSub += " · " + FormatActionSummary(folder.FolderActionType, folder.Target, folder.WebhookMethod, folder.WebhookOffUrl);
        }
        info.Children.Add(new TextBlock
        {
            Text = folderSub,
            FontSize = 11,
            Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
            TextTrimming = TextTrimming.CharacterEllipsis
        });
        Grid.SetColumn(info, 1);

        var sw = new ToggleSwitch
        {
            IsOn = folder.Enabled,
            OnContent = "",
            OffContent = "",
            MinWidth = 0,
            VerticalAlignment = VerticalAlignment.Center
        };
        sw.Toggled += (_, _) =>
        {
            folder.Enabled = sw.IsOn;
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
        editBtn.Click += async (_, _) => await ShowFolderEditorDialogAsync(folder);
        Grid.SetColumn(editBtn, 3);

        var delBtn = new Button
        {
            Content = new FontIcon { Glyph = "\uE74D", FontSize = 14 },
            Padding = new Thickness(7),
            VerticalAlignment = VerticalAlignment.Center
        };
        ToolTipService.SetToolTip(delBtn, Loc.T("ca_delete"));
        delBtn.Click += async (_, _) => await ShowDeleteFolderDialogAsync(folder);
        Grid.SetColumn(delBtn, 4);

        headerGrid.Children.Add(iconBox);
        headerGrid.Children.Add(info);
        headerGrid.Children.Add(sw);
        headerGrid.Children.Add(editBtn);
        headerGrid.Children.Add(delBtn);

        var contentPanel = new StackPanel { Spacing = 8 };
        if (children.Count == 0)
        {
            contentPanel.Children.Add(new TextBlock
            {
                Text = Loc.T("ca_folder_empty_hint"),
                FontSize = 12,
                Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
                TextWrapping = TextWrapping.Wrap
            });
        }
        else
        {
            foreach (var child in children)
            {
                contentPanel.Children.Add(BuildActionCard(child, inFolder: true));
            }
        }

        bool focusThis = !string.IsNullOrWhiteSpace(PendingExpandFolderId) &&
            string.Equals(PendingExpandFolderId, folder.Id, StringComparison.OrdinalIgnoreCase);
        if (focusThis)
        {
            _expandedFolderIds.Add(folder.Id);
            PendingExpandFolderId = null;
        }

        var exp = new Expander
        {
            IsExpanded = _expandedFolderIds.Contains(folder.Id),
            HorizontalAlignment = HorizontalAlignment.Stretch,
            HorizontalContentAlignment = HorizontalAlignment.Stretch,
            CornerRadius = new CornerRadius(8),
            Header = headerGrid,
            Content = contentPanel
        };
        exp.Expanding += (_, _) => _expandedFolderIds.Add(folder.Id);
        exp.Collapsed += (_, _) => _expandedFolderIds.Remove(folder.Id);
        if (focusThis)
        {
            exp.Loaded += (_, _) => exp.StartBringIntoView();
        }
        return exp;
    }

    private UIElement BuildActionCard(CustomActionItem act, bool inFolder)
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
            Text = Loc.ResolveActionDisplayTitle(act),
            Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"],
            TextWrapping = TextWrapping.Wrap
        });
        info.Children.Add(new TextBlock
        {
            Text = FormatActionSummary(act),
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
            if (!inFolder && sw.IsOn && act.Placement == "footer" && CountEnabledFooterButtons(act) >= MaxFooterButtons)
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
        int colIdx = 0;
        if (!inFolder)
        {
            optRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            var placementCombo = new ComboBox
            {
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
                Populate();
            };
            Grid.SetColumn(placementCombo, colIdx++);
            optRow.Children.Add(placementCombo);
        }

        bool supportsAdmin = string.Equals(act.ActionType, "exe", StringComparison.OrdinalIgnoreCase)
            || string.Equals(act.ActionType, "command", StringComparison.OrdinalIgnoreCase)
            || (string.Equals(act.ActionType, "builtin", StringComparison.OrdinalIgnoreCase)
                && string.Equals(act.Target, "taskmgr", StringComparison.OrdinalIgnoreCase));

        optRow.ColumnDefinitions.Add(new ColumnDefinition { Width = supportsAdmin ? GridLength.Auto : new GridLength(1, GridUnitType.Star) });

        var closeCheck = new CheckBox
        {
            Content = new TextBlock { Text = Loc.T("ca_close_first"), TextWrapping = TextWrapping.Wrap },
            IsChecked = act.CloseBeforeExecute,
            MinWidth = 0,
            VerticalAlignment = VerticalAlignment.Center
        };
        closeCheck.Checked += (_, _) => { act.CloseBeforeExecute = true; App.Config.Save(); };
        closeCheck.Unchecked += (_, _) => { act.CloseBeforeExecute = false; App.Config.Save(); };
        Grid.SetColumn(closeCheck, colIdx++);
        optRow.Children.Add(closeCheck);

        if (supportsAdmin)
        {
            optRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            var runAsAdminCheck = new CheckBox
            {
                Content = new TextBlock { Text = Loc.T("ca_run_as_admin"), TextWrapping = TextWrapping.Wrap },
                IsChecked = act.RunAsAdmin,
                MinWidth = 0,
                VerticalAlignment = VerticalAlignment.Center
            };
            runAsAdminCheck.Checked += (_, _) => { act.RunAsAdmin = true; App.Config.Save(); };
            runAsAdminCheck.Unchecked += (_, _) => { act.RunAsAdmin = false; App.Config.Save(); };
            Grid.SetColumn(runAsAdminCheck, colIdx);
            optRow.Children.Add(runAsAdminCheck);
        }

        rootStack.Children.Add(topRow);
        rootStack.Children.Add(optRow);
        card.Child = rootStack;
        return card;
    }

    private async Task ShowDeleteFolderDialogAsync(CustomActionItem folder)
    {
        var children = App.Config.Current.CustomActions
            .Where(a => !string.Equals(a.ActionType, "folder", StringComparison.OrdinalIgnoreCase) &&
                        string.Equals(a.FolderId, folder.Id, StringComparison.OrdinalIgnoreCase))
            .ToList();

        var dlg = new ContentDialog
        {
            Title = Loc.T("ca_del_folder_title"),
            Content = children.Count > 0
                ? string.Format(Loc.T("ca_del_folder_body_fmt"), folder.Title, children.Count)
                : string.Format(Loc.T("ca_del_folder_empty_body_fmt"), folder.Title),
            PrimaryButtonText = Loc.T("ca_del_folder_with_children"),
            SecondaryButtonText = Loc.T("ca_del_folder_ungroup"),
            CloseButtonText = Loc.T("ca_dlg_cancel"),
            DefaultButton = ContentDialogButton.Close,
            XamlRoot = XamlRoot
        };

        var result = await dlg.ShowAsync();
        if (result == ContentDialogResult.Primary)
        {
            App.Config.Current.CustomActions.Remove(folder);
            foreach (var c in children)
            {
                App.Config.Current.CustomActions.Remove(c);
            }
            App.Config.Save();
            Populate();
        }
        else if (result == ContentDialogResult.Secondary)
        {
            App.Config.Current.CustomActions.Remove(folder);
            foreach (var c in children)
            {
                c.FolderId = "";
            }
            App.Config.Save();
            Populate();
        }
    }

    private async void AddFolder_Click(object sender, RoutedEventArgs e)
    {
        await ShowFolderEditorDialogAsync(null);
    }

    private async Task ShowFolderEditorDialogAsync(CustomActionItem? existing)
    {
        bool isEdit = existing != null;
        string selectedGlyph = existing?.Glyph ?? "\uE8B7";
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
            Header = Loc.T("ca_dlg_folder_name"),
            PlaceholderText = Loc.T("ca_dlg_folder_name_ph"),
            Text = existing?.Title ?? Loc.T("ca_dlg_folder_name_def")
        };

        bool hasPrimaryAction = !string.IsNullOrEmpty(existing?.FolderActionType);

        var enableActionHeader = new StackPanel { Spacing = 2 };
        enableActionHeader.Children.Add(new TextBlock { Text = Loc.T("ca_dlg_folder_enable_act") });
        enableActionHeader.Children.Add(new TextBlock
        {
            Text = Loc.T("ca_dlg_folder_enable_act_desc"),
            FontSize = 11,
            Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"],
            TextWrapping = TextWrapping.Wrap
        });

        var enableActionToggle = new ToggleSwitch
        {
            Header = enableActionHeader,
            IsOn = hasPrimaryAction,
            OnContent = "",
            OffContent = "",
            MinWidth = 0
        };

        Action? folderRefreshIcon = null;
        UIElement? folderIconSectionRef = null;
        void SetFolderIconLocked(bool locked, BuiltinActionDef? biDef)
        {
            if (locked && biDef != null)
            {
                selectedGlyph = biDef.DefaultGlyph;
                selectedDarkPath = "";
                selectedLightPath = "";
                folderRefreshIcon?.Invoke();
            }
            if (folderIconSectionRef is Panel ip)
            {
                foreach (var child in ip.Children)
                {
                    if (child is Panel row)
                    {
                        foreach (var rc in row.Children)
                            if (rc is Control c) c.IsEnabled = !locked;
                    }
                }
            }
        }

        bool updatingActionTitleAuto = false;
        string savedActionTitle = existing?.FolderActionTitle ?? "";
        var actionTitleBox = new TextBox
        {
            Header = Loc.T("ca_dlg_folder_act_name"),
            PlaceholderText = Loc.T("ca_dlg_name_ph"),
            Text = savedActionTitle
        };
        actionTitleBox.TextChanged += (_, _) =>
        {
            if (!updatingActionTitleAuto && actionTitleBox.IsEnabled) savedActionTitle = actionTitleBox.Text;
        };

        void UpdateFolderActionTitleLock(bool enabled, string selType, BuiltinActionDef? biDef)
        {
            bool lockTitle = enabled && selType == "builtin" && biDef != null && (biDef.IsStateful || biDef.IsMonitor);
            updatingActionTitleAuto = true;
            if (lockTitle && biDef != null)
            {
                actionTitleBox.Text = Loc.T(biDef.LocKey);
                actionTitleBox.IsEnabled = false;
            }
            else
            {
                if (!actionTitleBox.IsEnabled) actionTitleBox.Text = savedActionTitle;
                actionTitleBox.IsEnabled = true;
            }
            updatingActionTitleAuto = false;
        }

        var actionFields = BuildActionEditorFields(
            initialActionType: string.IsNullOrEmpty(existing?.FolderActionType) ? "exe" : existing.FolderActionType,
            initialTarget: existing?.Target ?? "",
            initialWebhookMethod: existing?.WebhookMethod ?? "POST",
            initialWebhookHeaders: existing?.WebhookHeaders ?? "",
            initialWebhookBody: existing?.WebhookBody ?? "",
            initialMonitorSpeed: existing?.MonitorSpeed ?? "medium",
            initialRunAsAdmin: existing?.RunAsAdmin ?? false,
            initialCloseBeforeExecute: existing != null && hasPrimaryAction ? existing.CloseBeforeExecute : true,
            onActionSelectionChanged: (selType, biDef) =>
            {
                bool lockIcon = enableActionToggle.IsOn && selType == "builtin" && biDef != null;
                SetFolderIconLocked(lockIcon, biDef);
                UpdateFolderActionTitleLock(enableActionToggle.IsOn, selType, biDef);
            },
            initialWebhookOffUrl: existing?.WebhookOffUrl ?? "",
            initialWebhookOffMethod: existing?.WebhookOffMethod ?? "POST",
            initialWebhookOffHeaders: existing?.WebhookOffHeaders ?? "",
            initialWebhookOffBody: existing?.WebhookOffBody ?? "",
            initialWebhookStatusUrl: existing?.WebhookStatusUrl ?? "",
            initialWebhookStatusMethod: existing?.WebhookStatusMethod ?? "GET",
            initialWebhookStatusHeaders: existing?.WebhookStatusHeaders ?? "",
            initialWebhookStatusBody: existing?.WebhookStatusBody ?? "",
            initialWebhookPollIntervalSec: existing?.WebhookPollIntervalSec ?? 5,
            initialWebhookMatchType: existing?.WebhookMatchType ?? "contains",
            initialWebhookMatchValue: existing?.WebhookMatchValue ?? "");
        actionFields.Container.Children.Insert(0, actionTitleBox);
        actionFields.Container.Visibility = hasPrimaryAction ? Visibility.Visible : Visibility.Collapsed;

        var iconSection = BuildIconPickerSection(
            dlgNoticeBar,
            () => (selectedGlyph, selectedDarkPath, selectedLightPath),
            (g, dp, lp) => { selectedGlyph = g; selectedDarkPath = dp; selectedLightPath = lp; },
            ref folderRefreshIcon,
            () => enableActionToggle.IsOn
                ? ResolveRecommendedIconAsync(actionFields.GetActionType(), actionFields.GetTarget())
                : Task.FromResult(("\uE8B7", "", "")));
        folderIconSectionRef = iconSection;
        if (hasPrimaryAction && actionFields.GetActionType() == "builtin")
        {
            var initBi = FindBuiltinDef(actionFields.GetTarget());
            SetFolderIconLocked(true, initBi);
            UpdateFolderActionTitleLock(true, "builtin", initBi);
        }

        enableActionToggle.Toggled += (_, _) =>
        {
            actionFields.Container.Visibility = enableActionToggle.IsOn ? Visibility.Visible : Visibility.Collapsed;
            string curType = actionFields.GetActionType();
            var curBi = curType == "builtin" ? FindBuiltinDef(actionFields.GetTarget()) : null;
            bool lockIcon = enableActionToggle.IsOn && curType == "builtin";
            SetFolderIconLocked(lockIcon, lockIcon ? curBi : null);
            UpdateFolderActionTitleLock(enableActionToggle.IsOn, curType, curBi);
        };

        var panel = new StackPanel { Spacing = 12, MinWidth = 440, MaxWidth = 520, Padding = new Thickness(0, 0, 12, 0) };
        panel.Children.Add(dlgNoticeBar);
        panel.Children.Add(titleBox);
        panel.Children.Add(iconSection);
        panel.Children.Add(enableActionToggle);
        panel.Children.Add(actionFields.Container);

        double maxDialogH = Math.Max(320, (XamlRoot?.Size.Height ?? 680) - 40);
        double maxContentH = Math.Max(180, maxDialogH - 180);
        var dialog = new ContentDialog
        {
            Title = isEdit ? Loc.T("ca_dlg_folder_edit_title") : Loc.T("ca_dlg_folder_add_title"),
            Content = new ScrollViewer
            {
                Content = panel,
                MaxHeight = maxContentH,
                VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
                HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled
            },
            PrimaryButtonText = isEdit ? Loc.T("ca_dlg_save") : Loc.T("ca_dlg_add"),
            CloseButtonText = Loc.T("ca_dlg_cancel"),
            DefaultButton = ContentDialogButton.Primary,
            XamlRoot = XamlRoot
        };
        dialog.Resources["ContentDialogMaxWidth"] = 600.0;
        dialog.Resources["ContentDialogMaxHeight"] = maxDialogH;

        var result = await dialog.ShowAsync();
        if (result != ContentDialogResult.Primary) return;

        string finalTitle = string.IsNullOrWhiteSpace(titleBox.Text) ? Loc.T("ca_dlg_folder_name_def") : titleBox.Text.Trim();
        string finalFolderActType = "";
        string finalFolderActTitle = "";
        string finalTarget = "";
        string finalWhMethod = "POST";
        string finalWhHeaders = "";
        string finalWhBody = "";
        string finalWhOffUrl = "";
        string finalWhOffMethod = "POST";
        string finalWhOffHeaders = "";
        string finalWhOffBody = "";
        string finalWhStatusUrl = "";
        string finalWhStatusMethod = "GET";
        string finalWhStatusHeaders = "";
        string finalWhStatusBody = "";
        int finalWhPollSec = 5;
        string finalWhMatchType = "contains";
        string finalWhMatchVal = "";
        string finalMonitorSpeed = "medium";
        bool finalRunAsAdmin = false;
        bool finalClose = false;

        if (enableActionToggle.IsOn)
        {
            finalFolderActType = actionFields.GetActionType();
            finalTarget = actionFields.GetTarget();
            finalWhMethod = actionFields.GetWebhookMethod();
            finalWhHeaders = actionFields.GetWebhookHeaders();
            finalWhBody = actionFields.GetWebhookBody();
            finalWhOffUrl = actionFields.GetWebhookOffUrl();
            finalWhOffMethod = actionFields.GetWebhookOffMethod();
            finalWhOffHeaders = actionFields.GetWebhookOffHeaders();
            finalWhOffBody = actionFields.GetWebhookOffBody();
            finalWhStatusUrl = actionFields.GetWebhookStatusUrl();
            finalWhStatusMethod = actionFields.GetWebhookStatusMethod();
            finalWhStatusHeaders = actionFields.GetWebhookStatusHeaders();
            finalWhStatusBody = actionFields.GetWebhookStatusBody();
            finalWhPollSec = actionFields.GetWebhookPollIntervalSec();
            finalWhMatchType = actionFields.GetWebhookMatchType();
            finalWhMatchVal = actionFields.GetWebhookMatchValue();
            finalMonitorSpeed = actionFields.GetMonitorSpeed();
            finalRunAsAdmin = actionFields.GetRunAsAdmin();
            finalClose = actionFields.GetCloseBeforeExecute();

            if (finalFolderActType == "builtin")
            {
                var biDef = FindBuiltinDef(finalTarget);
                if (biDef != null && (biDef.IsStateful || biDef.IsMonitor || string.IsNullOrWhiteSpace(actionTitleBox.Text)))
                    finalFolderActTitle = Loc.T(biDef.LocKey);
                else
                    finalFolderActTitle = actionTitleBox.Text.Trim();
            }
            else
            {
                finalFolderActTitle = string.IsNullOrWhiteSpace(actionTitleBox.Text)
                    ? (!string.IsNullOrWhiteSpace(finalTarget) ? finalTarget : Loc.T("ca_dlg_custom_def"))
                    : actionTitleBox.Text.Trim();
            }
        }

        if (existing != null)
        {
            existing.Title = finalTitle;
            existing.Glyph = selectedGlyph;
            existing.IconDarkPath = selectedDarkPath;
            existing.IconLightPath = selectedLightPath;
            existing.FolderActionType = finalFolderActType;
            existing.FolderActionTitle = finalFolderActTitle;
            existing.Target = finalTarget;
            existing.WebhookMethod = finalWhMethod;
            existing.WebhookHeaders = finalWhHeaders;
            existing.WebhookBody = finalWhBody;
            existing.WebhookOffUrl = finalWhOffUrl;
            existing.WebhookOffMethod = finalWhOffMethod;
            existing.WebhookOffHeaders = finalWhOffHeaders;
            existing.WebhookOffBody = finalWhOffBody;
            existing.WebhookStatusUrl = finalWhStatusUrl;
            existing.WebhookStatusMethod = finalWhStatusMethod;
            existing.WebhookStatusHeaders = finalWhStatusHeaders;
            existing.WebhookStatusBody = finalWhStatusBody;
            existing.WebhookPollIntervalSec = finalWhPollSec;
            existing.WebhookMatchType = finalWhMatchType;
            existing.WebhookMatchValue = finalWhMatchVal;
            existing.MonitorSpeed = finalMonitorSpeed;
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
                ActionType = "folder",
                FolderActionType = finalFolderActType,
                FolderActionTitle = finalFolderActTitle,
                Target = finalTarget,
                WebhookMethod = finalWhMethod,
                WebhookHeaders = finalWhHeaders,
                WebhookBody = finalWhBody,
                WebhookOffUrl = finalWhOffUrl,
                WebhookOffMethod = finalWhOffMethod,
                WebhookOffHeaders = finalWhOffHeaders,
                WebhookOffBody = finalWhOffBody,
                WebhookStatusUrl = finalWhStatusUrl,
                WebhookStatusMethod = finalWhStatusMethod,
                WebhookStatusHeaders = finalWhStatusHeaders,
                WebhookStatusBody = finalWhStatusBody,
                WebhookPollIntervalSec = finalWhPollSec,
                WebhookMatchType = finalWhMatchType,
                WebhookMatchValue = finalWhMatchVal,
                MonitorSpeed = finalMonitorSpeed,
                Placement = "tile",
                FolderId = "",
                RunAsAdmin = finalRunAsAdmin,
                CloseBeforeExecute = finalClose,
                Enabled = true
            });
        }

        App.Config.Save();
        Populate();
    }

    private UIElement BuildIconPickerSection(
        InfoBar dlgNoticeBar,
        Func<(string glyph, string darkPath, string lightPath)> getter,
        Action<string, string, string> setter,
        ref Action? refreshPreviewOut,
        Func<Task<(string glyph, string darkPath, string lightPath)>>? recommendIconAsync = null)
    {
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
            var (g, dp, lp) = getter();
            previewBox.Child = IconService.CreateIconElement(g, dp, lp, ActualTheme, 18);
        }
        refreshPreviewOut = RefreshPreview;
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

        var init = getter();
        if (!IconService.HasCustomIcon(init.darkPath, init.lightPath))
        {
            int idx = -1;
            for (int i = 0; i < allGlyphs.Count; i++)
            {
                if (allGlyphs[i] == init.glyph) { idx = i; break; }
            }
            if (idx >= 0) glyphGrid.SelectedIndex = idx;
        }

        glyphGrid.ItemClick += (_, args) =>
        {
            if (args.ClickedItem is string g)
            {
                setter(g, "", "");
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
                setter(getter().glyph, imported.DarkPath, imported.LightPath);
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
        if (recommendIconAsync != null)
        {
            var recBtn = new Button
            {
                Content = Loc.T("ca_icon_recommended"),
                VerticalAlignment = VerticalAlignment.Center
            };
            recBtn.Click += async (_, _) =>
            {
                recBtn.IsEnabled = false;
                try
                {
                    var (g, dp, lp) = await recommendIconAsync();
                    setter(g, dp, lp);
                    RefreshPreview();
                }
                finally
                {
                    recBtn.IsEnabled = true;
                }
            };
            iconRow.Children.Add(recBtn);
        }
        iconSection.Children.Add(iconRow);
        return iconSection;
    }

    private async void AddAction_Click(object sender, RoutedEventArgs e)
    {
        await ShowActionEditorDialogAsync(null);
    }

    private async Task ShowActionEditorDialogAsync(CustomActionItem? existing)
    {
        bool isEdit = existing != null;
        string selectedGlyph = existing?.Glyph ?? "\uE735";
        string selectedDarkPath = existing?.IconDarkPath ?? "";
        string selectedLightPath = existing?.IconLightPath ?? "";

        var dlgNoticeBar = new InfoBar
        {
            IsOpen = false,
            Severity = InfoBarSeverity.Informational,
            IsClosable = true
        };

        bool updatingTitleAuto = false;
        string savedUserTitle = existing?.Title ?? "";

        var titleBox = new TextBox
        {
            Header = Loc.T("ca_dlg_name"),
            PlaceholderText = Loc.T("ca_dlg_name_ph"),
            Text = savedUserTitle
        };
        titleBox.TextChanged += (_, _) =>
        {
            if (!updatingTitleAuto && titleBox.IsEnabled) savedUserTitle = titleBox.Text;
        };

        var placementCombo = new ComboBox { Header = Loc.T("ca_dlg_place"), HorizontalAlignment = HorizontalAlignment.Stretch };
        placementCombo.Items.Add(Loc.T("ca_place_tile"));
        placementCombo.Items.Add(Loc.T("ca_place_footer"));
        placementCombo.SelectedIndex = existing?.Placement == "footer" && string.IsNullOrEmpty(existing?.FolderId) ? 1 : 0;

        Action? refreshIconPreview = null;
        UIElement? iconSectionRef = null;

        var actionFields = BuildActionEditorFields(
            initialActionType: existing?.ActionType ?? "exe",
            initialTarget: existing?.Target ?? "",
            initialWebhookMethod: existing?.WebhookMethod ?? "POST",
            initialWebhookHeaders: existing?.WebhookHeaders ?? "",
            initialWebhookBody: existing?.WebhookBody ?? "",
            initialMonitorSpeed: existing?.MonitorSpeed ?? "medium",
            initialRunAsAdmin: existing?.RunAsAdmin ?? false,
            initialCloseBeforeExecute: existing?.CloseBeforeExecute ?? true,
            onActionSelectionChanged: (selType, biDef) =>
            {
                bool lockTitle = selType == "builtin" && biDef != null && (biDef.IsStateful || biDef.IsMonitor);
                bool lockIcon = selType == "builtin" && biDef != null;

                updatingTitleAuto = true;
                if (lockTitle && biDef != null)
                {
                    titleBox.Text = Loc.T(biDef.LocKey);
                    titleBox.IsEnabled = false;
                }
                else
                {
                    if (!titleBox.IsEnabled) titleBox.Text = savedUserTitle;
                    titleBox.IsEnabled = true;
                }
                updatingTitleAuto = false;

                if (lockIcon && biDef != null)
                {
                    selectedGlyph = biDef.DefaultGlyph;
                    selectedDarkPath = "";
                    selectedLightPath = "";
                    refreshIconPreview?.Invoke();
                }
                if (iconSectionRef is Control ic) ic.IsEnabled = !lockIcon;
                else if (iconSectionRef is Panel ip)
                {
                    foreach (var child in ip.Children)
                    {
                        if (child is Panel row)
                        {
                            foreach (var rc in row.Children)
                                if (rc is Control c) c.IsEnabled = !lockIcon;
                        }
                    }
                }
            },
            initialWebhookOffUrl: existing?.WebhookOffUrl ?? "",
            initialWebhookOffMethod: existing?.WebhookOffMethod ?? "POST",
            initialWebhookOffHeaders: existing?.WebhookOffHeaders ?? "",
            initialWebhookOffBody: existing?.WebhookOffBody ?? "",
            initialWebhookStatusUrl: existing?.WebhookStatusUrl ?? "",
            initialWebhookStatusMethod: existing?.WebhookStatusMethod ?? "GET",
            initialWebhookStatusHeaders: existing?.WebhookStatusHeaders ?? "",
            initialWebhookStatusBody: existing?.WebhookStatusBody ?? "",
            initialWebhookPollIntervalSec: existing?.WebhookPollIntervalSec ?? 5,
            initialWebhookMatchType: existing?.WebhookMatchType ?? "contains",
            initialWebhookMatchValue: existing?.WebhookMatchValue ?? "");

        var iconSection = BuildIconPickerSection(
            dlgNoticeBar,
            () => (selectedGlyph, selectedDarkPath, selectedLightPath),
            (g, dp, lp) => { selectedGlyph = g; selectedDarkPath = dp; selectedLightPath = lp; },
            ref refreshIconPreview,
            () => ResolveRecommendedIconAsync(actionFields.GetActionType(), actionFields.GetTarget()));
        iconSectionRef = iconSection;

        if (actionFields.GetActionType() == "builtin" && iconSection is Panel initIp)
        {
            var initBi = FindBuiltinDef(actionFields.GetTarget());
            if (initBi != null)
            {
                selectedGlyph = initBi.DefaultGlyph;
                selectedDarkPath = "";
                selectedLightPath = "";
                refreshIconPreview?.Invoke();
            }
            foreach (var child in initIp.Children)
            {
                if (child is Panel row)
                {
                    foreach (var rc in row.Children)
                        if (rc is Control c) c.IsEnabled = false;
                }
            }
        }

        var folders = App.Config.Current.CustomActions
            .Where(a => string.Equals(a.ActionType, "folder", StringComparison.OrdinalIgnoreCase))
            .ToList();
        var folderCombo = new ComboBox
        {
            Header = Loc.T("ca_dlg_parent_folder"),
            HorizontalAlignment = HorizontalAlignment.Stretch
        };
        folderCombo.Items.Add(new ComboBoxItem { Content = Loc.T("ca_dlg_parent_none"), Tag = "" });
        int selFolderIdx = 0;
        for (int i = 0; i < folders.Count; i++)
        {
            folderCombo.Items.Add(new ComboBoxItem { Content = folders[i].Title, Tag = folders[i].Id });
            if (existing != null && string.Equals(existing.FolderId, folders[i].Id, StringComparison.OrdinalIgnoreCase))
            {
                selFolderIdx = i + 1;
            }
        }
        folderCombo.SelectedIndex = selFolderIdx;
        folderCombo.IsEnabled = placementCombo.SelectedIndex == 0;

        placementCombo.SelectionChanged += (_, _) =>
        {
            bool isFooterSel = placementCombo.SelectedIndex == 1;
            if (isFooterSel)
            {
                folderCombo.SelectedIndex = 0;
                folderCombo.IsEnabled = false;
            }
            else
            {
                folderCombo.IsEnabled = true;
            }
        };

        var panel = new StackPanel { Spacing = 12, MinWidth = 440, MaxWidth = 520, Padding = new Thickness(0, 0, 12, 0) };
        panel.Children.Add(dlgNoticeBar);
        panel.Children.Add(titleBox);
        panel.Children.Add(iconSection);
        panel.Children.Add(placementCombo);
        panel.Children.Add(actionFields.Container);
        panel.Children.Add(folderCombo);

        double maxDialogH = Math.Max(320, (XamlRoot?.Size.Height ?? 680) - 40);
        double maxContentH = Math.Max(180, maxDialogH - 180);
        var dialog = new ContentDialog
        {
            Title = isEdit ? Loc.T("ca_dlg_edit_title") : Loc.T("ca_dlg_title"),
            Content = new ScrollViewer
            {
                Content = panel,
                MaxHeight = maxContentH,
                VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
                HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled
            },
            PrimaryButtonText = isEdit ? Loc.T("ca_dlg_save") : Loc.T("ca_dlg_add"),
            CloseButtonText = Loc.T("ca_dlg_cancel"),
            DefaultButton = ContentDialogButton.Primary,
            XamlRoot = XamlRoot
        };
        dialog.Resources["ContentDialogMaxWidth"] = 600.0;
        dialog.Resources["ContentDialogMaxHeight"] = maxDialogH;

        var result = await dialog.ShowAsync();
        if (result != ContentDialogResult.Primary) return;

        string finalFolderId = (folderCombo.SelectedItem as ComboBoxItem)?.Tag as string ?? "";
        bool isFooter = string.IsNullOrEmpty(finalFolderId) && placementCombo.SelectedIndex == 1;
        bool willBeEnabled = existing?.Enabled ?? true;
        if (isFooter && willBeEnabled && CountEnabledFooterButtons(existing) >= MaxFooterButtons)
        {
            await ShowFooterLimitDialogAsync();
            return;
        }

        string actionType = actionFields.GetActionType();
        string finalTarget = actionFields.GetTarget();
        string finalTitle;
        if (actionType == "builtin")
        {
            var biDef = FindBuiltinDef(finalTarget);
            if (biDef != null && (biDef.IsStateful || biDef.IsMonitor || string.IsNullOrWhiteSpace(titleBox.Text)))
                finalTitle = Loc.T(biDef.LocKey);
            else
                finalTitle = titleBox.Text.Trim();
        }
        else
        {
            finalTitle = string.IsNullOrWhiteSpace(titleBox.Text)
                ? (!string.IsNullOrWhiteSpace(finalTarget) ? finalTarget : Loc.T("ca_dlg_custom_def"))
                : titleBox.Text.Trim();
        }
        string finalWhMethod = actionFields.GetWebhookMethod();
        string finalWhHeaders = actionFields.GetWebhookHeaders();
        string finalWhBody = actionFields.GetWebhookBody();
        string finalWhOffUrl = actionFields.GetWebhookOffUrl();
        string finalWhOffMethod = actionFields.GetWebhookOffMethod();
        string finalWhOffHeaders = actionFields.GetWebhookOffHeaders();
        string finalWhOffBody = actionFields.GetWebhookOffBody();
        string finalWhStatusUrl = actionFields.GetWebhookStatusUrl();
        string finalWhStatusMethod = actionFields.GetWebhookStatusMethod();
        string finalWhStatusHeaders = actionFields.GetWebhookStatusHeaders();
        string finalWhStatusBody = actionFields.GetWebhookStatusBody();
        int finalWhPollSec = actionFields.GetWebhookPollIntervalSec();
        string finalWhMatchType = actionFields.GetWebhookMatchType();
        string finalWhMatchVal = actionFields.GetWebhookMatchValue();
        string finalMonitorSpeed = actionFields.GetMonitorSpeed();
        string finalPlacement = isFooter ? "footer" : "tile";
        bool finalRunAsAdmin = actionFields.GetRunAsAdmin();
        bool finalClose = actionFields.GetCloseBeforeExecute();

        if (existing != null)
        {
            existing.Title = finalTitle;
            existing.Glyph = selectedGlyph;
            existing.IconDarkPath = selectedDarkPath;
            existing.IconLightPath = selectedLightPath;
            existing.ActionType = actionType;
            existing.Target = finalTarget;
            existing.WebhookMethod = finalWhMethod;
            existing.WebhookHeaders = finalWhHeaders;
            existing.WebhookBody = finalWhBody;
            existing.WebhookOffUrl = finalWhOffUrl;
            existing.WebhookOffMethod = finalWhOffMethod;
            existing.WebhookOffHeaders = finalWhOffHeaders;
            existing.WebhookOffBody = finalWhOffBody;
            existing.WebhookStatusUrl = finalWhStatusUrl;
            existing.WebhookStatusMethod = finalWhStatusMethod;
            existing.WebhookStatusHeaders = finalWhStatusHeaders;
            existing.WebhookStatusBody = finalWhStatusBody;
            existing.WebhookPollIntervalSec = finalWhPollSec;
            existing.WebhookMatchType = finalWhMatchType;
            existing.WebhookMatchValue = finalWhMatchVal;
            existing.MonitorSpeed = finalMonitorSpeed;
            existing.Placement = finalPlacement;
            existing.FolderId = finalFolderId;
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
                WebhookMethod = finalWhMethod,
                WebhookHeaders = finalWhHeaders,
                WebhookBody = finalWhBody,
                WebhookOffUrl = finalWhOffUrl,
                WebhookOffMethod = finalWhOffMethod,
                WebhookOffHeaders = finalWhOffHeaders,
                WebhookOffBody = finalWhOffBody,
                WebhookStatusUrl = finalWhStatusUrl,
                WebhookStatusMethod = finalWhStatusMethod,
                WebhookStatusHeaders = finalWhStatusHeaders,
                WebhookStatusBody = finalWhStatusBody,
                WebhookPollIntervalSec = finalWhPollSec,
                WebhookMatchType = finalWhMatchType,
                WebhookMatchValue = finalWhMatchVal,
                MonitorSpeed = finalMonitorSpeed,
                Placement = finalPlacement,
                FolderId = finalFolderId,
                RunAsAdmin = finalRunAsAdmin,
                CloseBeforeExecute = finalClose,
                Enabled = true
            });
        }

        App.Config.Save();
        Populate();
    }
}
