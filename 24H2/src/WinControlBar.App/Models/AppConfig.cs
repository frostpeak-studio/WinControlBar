using System.Text.Json.Serialization;
using WinControlBar.App.Services;

namespace WinControlBar.App.Models;

public sealed class CustomActionItem
{
    [JsonPropertyName("id")]
    public string Id { get; set; } = Guid.NewGuid().ToString("N")[..8];

    [JsonPropertyName("title")]
    public string Title { get; set; } = "自定义按钮";

    [JsonPropertyName("glyph")]
    public string Glyph { get; set; } = "\uE722";

    [JsonPropertyName("iconDarkPath")]
    public string IconDarkPath { get; set; } = "";

    [JsonPropertyName("iconLightPath")]
    public string IconLightPath { get; set; } = "";

    [JsonPropertyName("actionType")]
    public string ActionType { get; set; } = "builtin";

    [JsonPropertyName("target")]
    public string Target { get; set; } = "screenshot";

    [JsonPropertyName("placement")]
    public string Placement { get; set; } = "tile";

    [JsonPropertyName("folderId")]
    public string FolderId { get; set; } = "";

    [JsonPropertyName("folderActionType")]
    public string FolderActionType { get; set; } = "";

    [JsonPropertyName("folderActionTitle")]
    public string FolderActionTitle { get; set; } = "";

    [JsonPropertyName("webhookMethod")]
    public string WebhookMethod { get; set; } = "POST";

    [JsonPropertyName("webhookHeaders")]
    public string WebhookHeaders { get; set; } = "";

    [JsonPropertyName("webhookBody")]
    public string WebhookBody { get; set; } = "";

    [JsonPropertyName("webhookOffUrl")]
    public string WebhookOffUrl { get; set; } = "";

    [JsonPropertyName("webhookOffMethod")]
    public string WebhookOffMethod { get; set; } = "POST";

    [JsonPropertyName("webhookOffHeaders")]
    public string WebhookOffHeaders { get; set; } = "";

    [JsonPropertyName("webhookOffBody")]
    public string WebhookOffBody { get; set; } = "";

    [JsonPropertyName("webhookStatusUrl")]
    public string WebhookStatusUrl { get; set; } = "";

    [JsonPropertyName("webhookStatusMethod")]
    public string WebhookStatusMethod { get; set; } = "GET";

    [JsonPropertyName("webhookStatusHeaders")]
    public string WebhookStatusHeaders { get; set; } = "";

    [JsonPropertyName("webhookStatusBody")]
    public string WebhookStatusBody { get; set; } = "";

    [JsonPropertyName("webhookPollIntervalSec")]
    public int WebhookPollIntervalSec { get; set; } = 5;

    [JsonPropertyName("webhookMatchType")]
    public string WebhookMatchType { get; set; } = "contains";

    [JsonPropertyName("webhookMatchValue")]
    public string WebhookMatchValue { get; set; } = "";

    [JsonPropertyName("monitorSpeed")]
    public string MonitorSpeed { get; set; } = "medium";

    [JsonPropertyName("closeBeforeExecute")]
    public bool CloseBeforeExecute { get; set; } = false;

    [JsonPropertyName("runAsAdmin")]
    public bool RunAsAdmin { get; set; } = false;

    [JsonPropertyName("enabled")]
    public bool Enabled { get; set; } = true;
}

public sealed class AppConfig
{
    [JsonPropertyName("enabled")]
    public bool Enabled { get; set; } = true;

    [JsonPropertyName("language")]
    public string Language { get; set; } = "";

    [JsonPropertyName("hidePager")]
    public bool HidePager { get; set; } = false;

    [JsonPropertyName("maxVisibleRows")]
    public int MaxVisibleRows { get; set; } = 3;

    [JsonPropertyName("brightnessMode")]
    public string BrightnessMode { get; set; } = "off";

    [JsonPropertyName("hideDisabledBrightnessSliders")]
    public bool HideDisabledBrightnessSliders { get; set; } = false;

    [JsonPropertyName("tileOrder")]
    public List<string> TileOrder { get; set; } = new();

    [JsonPropertyName("minimizeToTray")]
    public bool MinimizeToTray { get; set; } = true;

    [JsonPropertyName("showTrayIcon")]
    public bool ShowTrayIcon { get; set; } = true;

    [JsonPropertyName("rememberScrollPosition")]
    public bool RememberScrollPosition { get; set; } = false;

    [JsonPropertyName("lastUpdateCheckUtc")]
    public string LastUpdateCheckUtc { get; set; } = "";

    [JsonPropertyName("hiddenTileIds")]
    public List<string> HiddenTileIds { get; set; } = new()
    {
        "Microsoft.QuickAction.AirplaneMode",
        "Microsoft.QuickAction.MobileHotspot",
        "Microsoft.QuickAction.LiveCaptions"
    };

    [JsonPropertyName("customActions")]
    public List<CustomActionItem> CustomActions { get; set; } = CreateDefaultCustomActions();

    public static List<CustomActionItem> CreateDefaultCustomActions() => new()
    {
        new CustomActionItem
        {
            Id = "screenshot",
            Title = Loc.T("ca_bi_screenshot"),
            Glyph = "\uE350",
            ActionType = "folder",
            FolderActionType = "builtin",
            FolderActionTitle = Loc.T("def_snip_rect"),
            Target = "screenshot",
            Placement = "tile",
            CloseBeforeExecute = true,
            Enabled = true
        },
        new CustomActionItem
        {
            Id = "snip_full",
            Title = Loc.T("def_snip_full"),
            Glyph = "\uE9A6",
            ActionType = "hotkey",
            Target = "Win+PrtSc",
            Placement = "tile",
            FolderId = "screenshot",
            CloseBeforeExecute = true,
            Enabled = true
        },
        new CustomActionItem
        {
            Id = "snip_win",
            Title = Loc.T("def_snip_win"),
            Glyph = "\uF7ED",
            ActionType = "uri",
            Target = "ms-screenclip:?clippingMode=Window",
            Placement = "tile",
            FolderId = "screenshot",
            CloseBeforeExecute = true,
            Enabled = true
        },
        new CustomActionItem
        {
            Id = "snip_free",
            Title = Loc.T("def_snip_free"),
            Glyph = "\uE70F",
            ActionType = "uri",
            Target = "ms-screenclip:?clippingMode=Freeform",
            Placement = "tile",
            FolderId = "screenshot",
            CloseBeforeExecute = true,
            Enabled = true
        },
        new CustomActionItem
        {
            Id = "snip_rec",
            Title = Loc.T("ca_bi_screen_record"),
            Glyph = "\uEE51",
            ActionType = "builtin",
            Target = "screen_record",
            Placement = "tile",
            FolderId = "screenshot",
            CloseBeforeExecute = true,
            Enabled = true
        },
        new CustomActionItem
        {
            Id = "calc",
            Title = Loc.T("def_calc"),
            Glyph = "\uE8EF",
            ActionType = "exe",
            Target = "calc.exe",
            Placement = "tile",
            CloseBeforeExecute = true,
            Enabled = true
        },
        new CustomActionItem
        {
            Id = "screenoff",
            Title = Loc.T("def_screenoff"),
            Glyph = "\uE7F4",
            ActionType = "builtin",
            Target = "screenoff",
            Placement = "tile",
            CloseBeforeExecute = true,
            Enabled = false
        },
        new CustomActionItem
        {
            Id = "cpu_mon",
            Title = Loc.T("ca_bi_monitor_cpu"),
            Glyph = "\uE950",
            ActionType = "builtin",
            Target = "monitor_cpu",
            Placement = "footer",
            CloseBeforeExecute = true,
            Enabled = true
        }
    };
}

public sealed class DiscoveredTile
{
    [JsonPropertyName("id")]
    public string Id { get; set; } = "";

    [JsonPropertyName("title")]
    public string Title { get; set; } = "";

    [JsonPropertyName("index")]
    public int Index { get; set; }
}

public sealed class KnownTileInfo
{
    public string Id { get; init; } = "";
    public string Title { get; init; } = "";
    public string Glyph { get; init; } = "\uE713";
    public string Description { get; init; } = "";
}
