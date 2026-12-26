using System.Runtime.InteropServices;
using System.Text.Encodings.Web;
using System.Text.Json;
using WinControlBar.App.Models;

namespace WinControlBar.App.Services;

public sealed class ConfigService
{
    public static readonly string DataDir = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "WinControlBar");

    public static readonly string ConfigPath = Path.Combine(DataDir, "config.json");
    public static readonly string DiscoveredPath = Path.Combine(DataDir, "discovered_tiles.json");
    public static readonly string HookLogPath = Path.Combine(DataDir, "hook.log");

    private static readonly JsonSerializerOptions JsonOpts = new()
    {
        WriteIndented = true,
        Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping
    };

    public AppConfig Current { get; private set; } = new();
    public event Action? ConfigChanged;

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr OpenEventW(uint dwDesiredAccess, bool bInheritHandle, string lpName);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool SetEvent(IntPtr hEvent);

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool CloseHandle(IntPtr hObject);

    private const uint EVENT_MODIFY_STATE = 0x0002;

    public static readonly List<KnownTileInfo> BuiltInCatalog = new()
    {
        new() { Id = "Microsoft.QuickAction.WiFi", Title = "WLAN", Glyph = "\uE701", Description = "无线网络连接与切换" },
        new() { Id = "Microsoft.QuickAction.Bluetooth", Title = "蓝牙", Glyph = "\uE702", Description = "蓝牙开关与设备列表" },
        new() { Id = "Microsoft.QuickAction.AirplaneMode", Title = "飞行模式", Glyph = "\uE709", Description = "台式机通常用不到的无线总开关" },
        new() { Id = "Microsoft.QuickAction.MobileHotspot", Title = "移动热点", Glyph = "\uE704", Description = "共享当前网络连接" },
        new() { Id = "Microsoft.QuickAction.PowerBattery", Title = "节电模式 / 电源", Glyph = "\uE83F", Description = "电源与电池模式" },
        new() { Id = "Microsoft.QuickAction.BlueLightReduction", Title = "夜间模式", Glyph = "\uE708", Description = "护眼色温调节" },
        new() { Id = "Microsoft.QuickAction.Accessibility", Title = "辅助功能", Glyph = "\uE776", Description = "放大镜、讲述人等辅助选项" },
        new() { Id = "Microsoft.QuickAction.LiveCaptions", Title = "实时字幕", Glyph = "\uE7F0", Description = "系统音频实时字幕" },
        new() { Id = "Microsoft.QuickAction.ProjectL2", Title = "投影", Glyph = "\uE7F4", Description = "多屏扩展与复制模式" },
        new() { Id = "Microsoft.QuickAction.Cast", Title = "投放", Glyph = "\uEC15", Description = "无线投屏到外部显示器" },
        new() { Id = "Microsoft.QuickAction.NearShare", Title = "就近共享", Glyph = "\uE72D", Description = "局域网快速传文件" },
        new() { Id = "Microsoft.QuickAction.RotationLock", Title = "旋转锁定", Glyph = "\uE755", Description = "二合一/平板屏幕方向锁定" },
        new() { Id = "Microsoft.QuickAction.Vpn", Title = "VPN", Glyph = "\uE705", Description = "系统 VPN 快捷入口" }
    };

    public ConfigService()
    {
        Directory.CreateDirectory(DataDir);
        Load();
    }

    public void Load()
    {
        try
        {
            if (File.Exists(ConfigPath))
            {
                var json = File.ReadAllText(ConfigPath);
                var parsed = JsonSerializer.Deserialize<AppConfig>(json);
                if (parsed != null)
                {
                    Current = parsed;
                    return;
                }
            }
        }
        catch { }

        Current = new AppConfig();
        Save(notifyHook: false);
    }

    private readonly object _saveLock = new();

    public void Save(bool notifyHook = true)
    {
        lock (_saveLock)
        {
            Directory.CreateDirectory(DataDir);
            var json = JsonSerializer.Serialize(Current, JsonOpts);
            string tmpPath = ConfigPath + ".tmp";
            File.WriteAllText(tmpPath, json);
            File.Move(tmpPath, ConfigPath, overwrite: true);
        }
        if (notifyHook)
        {
            SignalHookReload();
        }
        ConfigChanged?.Invoke();
    }

    public void ResetDefaults()
    {
        Current = new AppConfig();
        Save(notifyHook: true);
    }

    public void SignalHookReload()
    {
        IntPtr h = OpenEventW(EVENT_MODIFY_STATE, false, "Local\\WinControlBar_ReloadEvent");
        if (h != IntPtr.Zero)
        {
            SetEvent(h);
            CloseHandle(h);
        }
    }

    public List<KnownTileInfo> GetMergedTiles()
    {
        var map = BuiltInCatalog.ToDictionary(t => t.Id, t => t, StringComparer.OrdinalIgnoreCase);
        var result = new List<KnownTileInfo>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        try
        {
            if (File.Exists(DiscoveredPath))
            {
                var json = File.ReadAllText(DiscoveredPath);
                var discovered = JsonSerializer.Deserialize<List<DiscoveredTile>>(json);
                if (discovered != null && discovered.Count > 0)
                {
                    foreach (var d in discovered.OrderBy(x => x.Index))
                    {
                        if (string.IsNullOrWhiteSpace(d.Id) || !seen.Add(d.Id)) continue;
                        if (map.TryGetValue(d.Id, out var known))
                        {
                            result.Add(new KnownTileInfo
                            {
                                Id = d.Id,
                                Title = !string.IsNullOrWhiteSpace(d.Title)
                                    ? d.Title
                                    : Loc.TileTitle(d.Id, known.Title),
                                Glyph = known.Glyph,
                                Description = Loc.TileDesc(d.Id, known.Description)
                            });
                        }
                        else
                        {
                            result.Add(new KnownTileInfo
                            {
                                Id = d.Id,
                                Title = string.IsNullOrWhiteSpace(d.Title) ? d.Id : d.Title,
                                Glyph = "\uE713",
                                Description = Loc.T("tl_discovered_desc")
                            });
                        }
                    }
                    return ApplySavedOrder(result);
                }
            }
        }
        catch { }

        return ApplySavedOrder(BuiltInCatalog.Select(t => new KnownTileInfo
        {
            Id = t.Id,
            Title = Loc.IsZh ? t.Title : Loc.TileTitle(t.Id, t.Title),
            Glyph = t.Glyph,
            Description = Loc.TileDesc(t.Id, t.Description)
        }).ToList());
    }

    private List<KnownTileInfo> ApplySavedOrder(List<KnownTileInfo> list)
    {
        if (Current.TileOrder == null || Current.TileOrder.Count == 0) return list;
        var orderMap = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        for (int i = 0; i < Current.TileOrder.Count; i++)
        {
            if (!orderMap.ContainsKey(Current.TileOrder[i])) orderMap[Current.TileOrder[i]] = i;
        }
        return list
            .Select((item, idx) => (item, idx))
            .OrderBy(x => orderMap.TryGetValue(x.item.Id, out int rank) ? rank : 10000 + x.idx)
            .Select(x => x.item)
            .ToList();
    }
}
