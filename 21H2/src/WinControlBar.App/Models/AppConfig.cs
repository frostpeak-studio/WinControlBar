using System.Text.Json.Serialization;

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
            Title = "截屏",
            Glyph = "\uE722",
            ActionType = "builtin",
            Target = "screenshot",
            Placement = "tile",
            CloseBeforeExecute = true,
            Enabled = true
        },
        new CustomActionItem
        {
            Id = "lock",
            Title = "锁屏",
            Glyph = "\uE72E",
            ActionType = "builtin",
            Target = "lock",
            Placement = "tile",
            CloseBeforeExecute = false,
            Enabled = true
        },
        new CustomActionItem
        {
            Id = "screenoff",
            Title = "熄屏",
            Glyph = "\uE7F4",
            ActionType = "builtin",
            Target = "screenoff",
            Placement = "tile",
            CloseBeforeExecute = true,
            Enabled = false
        },
        new CustomActionItem
        {
            Id = "taskmgr",
            Title = "任务管理器",
            Glyph = "\uE9D9",
            ActionType = "builtin",
            Target = "taskmgr",
            Placement = "footer",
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
