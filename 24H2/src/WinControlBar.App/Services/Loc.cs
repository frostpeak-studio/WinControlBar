using System.Globalization;
using WinControlBar.App.Models;

namespace WinControlBar.App.Services;

public static class Loc
{
    public const string EnUs = "en-US";
    public const string EsEs = "es-ES";
    public const string DeDe = "de-DE";
    public const string FrFr = "fr-FR";
    public const string RuRu = "ru-RU";
    public const string ZhCn = "zh-CN";
    public const string ZhTw = "zh-TW";
    public const string JaJp = "ja-JP";
    public const string KoKr = "ko-KR";

    private const string EditionRange = "24H2-26H2";
    private const string ShellProcName = "ShellHost";
    private const string EditionVer = UpdateService.CurrentVersion;

    private static string _lang = DetectDefaultLanguage();
    public static string CurrentLanguage => _lang;
    public static bool IsZh => string.Equals(_lang, ZhCn, StringComparison.OrdinalIgnoreCase);

    public static event Action? LanguageChanged;

    public static string DetectDefaultLanguage()
    {
        var name = CultureInfo.CurrentUICulture.Name;
        if (name.StartsWith("zh-TW", StringComparison.OrdinalIgnoreCase) ||
            name.StartsWith("zh-HK", StringComparison.OrdinalIgnoreCase) ||
            name.StartsWith("zh-MO", StringComparison.OrdinalIgnoreCase) ||
            name.StartsWith("zh-Hant", StringComparison.OrdinalIgnoreCase))
            return ZhTw;
        if (name.StartsWith("zh", StringComparison.OrdinalIgnoreCase)) return ZhCn;
        if (name.StartsWith("es", StringComparison.OrdinalIgnoreCase)) return EsEs;
        if (name.StartsWith("de", StringComparison.OrdinalIgnoreCase)) return DeDe;
        if (name.StartsWith("fr", StringComparison.OrdinalIgnoreCase)) return FrFr;
        if (name.StartsWith("ru", StringComparison.OrdinalIgnoreCase)) return RuRu;
        if (name.StartsWith("ja", StringComparison.OrdinalIgnoreCase)) return JaJp;
        if (name.StartsWith("ko", StringComparison.OrdinalIgnoreCase)) return KoKr;
        return EnUs;
    }

    private static string? NormalizeLang(string? lang)
    {
        if (string.IsNullOrWhiteSpace(lang)) return null;
        if (string.Equals(lang, EnUs, StringComparison.OrdinalIgnoreCase)) return EnUs;
        if (string.Equals(lang, EsEs, StringComparison.OrdinalIgnoreCase)) return EsEs;
        if (string.Equals(lang, DeDe, StringComparison.OrdinalIgnoreCase)) return DeDe;
        if (string.Equals(lang, FrFr, StringComparison.OrdinalIgnoreCase)) return FrFr;
        if (string.Equals(lang, RuRu, StringComparison.OrdinalIgnoreCase)) return RuRu;
        if (string.Equals(lang, ZhCn, StringComparison.OrdinalIgnoreCase)) return ZhCn;
        if (string.Equals(lang, ZhTw, StringComparison.OrdinalIgnoreCase)) return ZhTw;
        if (string.Equals(lang, JaJp, StringComparison.OrdinalIgnoreCase)) return JaJp;
        if (string.Equals(lang, KoKr, StringComparison.OrdinalIgnoreCase)) return KoKr;
        return null;
    }

    public static void SetLanguage(string? lang, bool raiseEvent = true)
    {
        string normalized = NormalizeLang(lang) ?? DetectDefaultLanguage();
        if (_lang == normalized && raiseEvent) return;
        _lang = normalized;
        if (raiseEvent) LanguageChanged?.Invoke();
    }

    public static string T(string key)
    {
        if (string.Equals(_lang, ZhCn, StringComparison.OrdinalIgnoreCase)) return GetZh(key);
        if (string.Equals(_lang, EnUs, StringComparison.OrdinalIgnoreCase)) return GetEn(key);
        return LocExtra.Lookup(_lang, key, EditionRange, ShellProcName, EditionVer) ?? GetEn(key);
    }

    private static string GetZh(string k) => k switch
    {

        "title_badge" => "适用于24H2-26H2",
        "nav_overview" => "总览与预览",
        "nav_tiles" => "系统卡片",
        "nav_actions" => "自定义按钮",
        "nav_settings" => "设置",
        "tray_tip" => "WinControlBar — Windows 控制中心自定义",
        "tray_settings" => "设置",
        "tray_reset" => "重置状态",
        "tray_stop_exit" => "停止并退出",

        "crash_title" => "WinControlBar 安全保护已触发",
        "crash_body" => "检测到资源管理器在 30 秒内连续重启 2 次，已自动关闭控制中心接管以确保系统稳定。",

        "status_waiting" => "等待连接控制中心进程...",
        "status_missing_dll" => "未找到底层引擎：{0}",
        "status_no_target" => "未检测到 ShellHost，请按 Win+A 打开一次控制中心",
        "status_connected" => "已连接 {0} (PID {1})",
        "status_failed" => "连接 {0} 失败 (HR=0x{1:X8})",
        "status_restarting" => "目标进程已重启，正在重新连接...",
        "status_resetting" => "正在重置接管...",
        "status_detached" => "已退出接管（已恢复原生控制中心）",
        "status_exception" => "连接异常: {0}",

        "ov_title" => "控制中心接管",
        "ov_desc" => "不破坏原生控制中心逻辑与触控手势，自由隐藏冗余卡片、紧凑消除空洞，并往控制中心添加截屏等自定义快捷动作。",
        "ov_enable_title" => "启用 WinControlBar 接管",
        "ov_enable_desc" => "关闭后将立刻无痕还原为原装 Windows 11 控制中心",
        "ov_compat_title" => "兼容性警告",
        "ov_compat_out_of_range" => "你的Windows版本不在兼容范围内（24H2-26H2），因此接管可能不会有任何作用，甚至可能会导致进程崩溃，请重新选择适用版本并安装。",
        "ov_engine_title" => "底层注入引擎状态",
        "ov_open_cc" => "打开控制中心",
        "ov_reset_hook" => "重置接管",
        "ov_detach_hook" => "退出接管",
        "ov_preview_title" => "实时布局与拖拽排序",
        "ov_preview_desc" => "使用接管后不支持在快速设置中拖动图标，但你可以在此处进行设置。",
        "ov_preview_legend" => "高亮卡片为系统自带图标，点击文件夹可进入二级页面拖拽排序。",
        "ov_folder_empty" => "此文件夹内暂无已启用的按钮",

        "upd_title" => "检查更新",
        "upd_check_btn" => "检查更新",
        "upd_checking_btn" => "检查中...",
        "upd_download_btn" => "下载安装包",
        "upd_release_btn" => "查看发布页",
        "upd_idle_fmt" => "当前版本 {0}",
        "upd_idle_checked_fmt" => "当前版本 {0} · 上次检查：{1}",
        "upd_checking" => "正在检查更新...",
        "upd_uptodate_fmt" => "已是最新版本（{0}）",
        "upd_available_fmt" => "发现新版本 {0}（分支 {1}）",
        "upd_cross_fmt" => "检测到适用于当前系统的版本：{0}（{1}）",
        "upd_cross_no_ver_fmt" => "检测到适用于当前系统的版本：{0}",
        "upd_unsupported_os" => "兼容表中暂未收录当前 Windows 版本，请前往 Releases 页面查看",
        "upd_error_fmt" => "无法检查更新（{0}）",
        "upd_notify_title" => "WinControlBar 发现新版本",
        "upd_notify_body" => "检测到新版本 {0}，打开主界面即可直接下载安装包。",
        "upd_notify_cross_title" => "WinControlBar 检测到适配版本",
        "upd_notify_cross_body" => "当前系统版本已变更，检测到适配版本 {0}，打开主界面即可直接下载。",

        "tl_title" => "系统卡片与亮度控制",
        "tl_desc" => "此处管理每张系统卡片的显示/隐藏与亮度模式；调整卡片顺序请直接回到「总览与预览」主页拖动。",
        "tl_max_rows_title" => "最多显示行数",
        "tl_max_rows_desc" => "限制一屏最多显示 1–5 行，超出时支持自然平滑滚动，不足时自动收拢",
        "tl_row_fmt" => "{0} 行",
        "tl_bright_title" => "亮度条控制方式",
        "tl_bright_desc" => "系统自带亮度条仅支持笔记本内屏 WMI，可按显示器情况自由指定：",
        "tl_hide_disabled_bright_title" => "自动隐藏不可用的原生亮度条",
        "tl_hide_disabled_bright_desc" => "在多显示器下，可能会有显示了亮度条但无法操作的“狗皮膏药”，你可以在此处移除它。",
        "tl_b_off" => "关闭",
        "tl_b_ddc_hl" => "DDC/CI 高级",
        "tl_b_ddc_vcp" => "DDC/CI VCP 0x10",
        "tl_b_gamma" => "驱动 Gamma",
        "tl_b_overlay" => "软件半透明遮罩",
        "tl_probe" => "检测支持",
        "tl_probe_fmt" => "当前显示器检测结果：\n• DDC/CI 高级接口：{0}\n• DDC/CI VCP 0x10：{1}\n• 驱动 Gamma 曲线：{2}\n• 软件半透明遮罩：{3}",
        "tl_supported" => "支持 ✅",
        "tl_unsupported" => "不支持 ❌",
        "tl_gamma_ok" => "可读取 ✅",
        "tl_gamma_no" => "不支持 ❌（远程/虚拟屏常见）",
        "tl_overlay_ok" => "可用 ✅（仅压暗画面）",
        "tl_list_title" => "原生卡片显示开关",
        "tl_rescan" => "重新读取",
        "tl_discovered_desc" => "从当前系统控制中心自动发现",

        "ca_title" => "自定义按钮",
        "ca_desc" => "添加或管理截屏、锁屏、熄屏、任意程序快捷入口；调整顺序请回到「总览与预览」主页拖动。",
        "ca_add" => "添加按钮",
        "ca_add_folder" => "添加文件夹",
        "ca_folder_sub_fmt" => "文件夹 · {0} 个子按钮",
        "ca_folder_empty_hint" => "暂无归属此文件夹的按钮，可在按钮编辑中指定「归属文件夹」",
        "ca_dlg_folder_add_title" => "添加文件夹",
        "ca_dlg_folder_edit_title" => "编辑文件夹",
        "ca_dlg_folder_name" => "文件夹名称",
        "ca_dlg_folder_name_ph" => "例如：常用工具、电源管理",
        "ca_dlg_folder_name_def" => "新建文件夹",
        "ca_dlg_folder_enable_act" => "启用功能",
        "ca_dlg_folder_enable_act_desc" => "开启后左侧直接运行动作，右侧箭头展开文件夹",
        "ca_dlg_folder_act_name" => "功能名称",
        "ca_dlg_parent_folder" => "归属文件夹",
        "ca_dlg_parent_none" => "无",
        "ca_del_folder_title" => "删除文件夹",
        "ca_del_folder_body_fmt" => "文件夹「{0}」中包含 {1} 个子按钮，请选择删除方式：",
        "ca_del_folder_empty_body_fmt" => "确定要删除空文件夹「{0}」吗？",
        "ca_del_folder_with_children" => "删除所属按钮",
        "ca_del_folder_ungroup" => "解散文件夹",
        "ca_place_tile" => "卡片区",
        "ca_place_footer" => "底部栏",
        "ca_run_as_admin" => "以管理员身份运行",
        "ca_close_first" => "收起控制中心后再执行",
        "ca_edit" => "编辑",
        "ca_delete" => "删除",
        "ca_limit_title" => "底部栏已满",
        "ca_limit_body" => "底部栏最多只能同时启用 3 个自定义按钮，以免挤出右侧原生设置图标。\n请先关闭或移出其中一个底部栏按钮。",
        "ca_ok" => "知道了",
        "ca_dlg_title" => "添加自定义控制中心按钮",
        "ca_dlg_edit_title" => "编辑自定义控制中心按钮",
        "ca_dlg_name" => "按钮名称",
        "ca_dlg_name_ph" => "例如：截屏 / 计算器 / 睡眠",
        "ca_dlg_name_def" => "计算器",
        "ca_dlg_icon" => "图标",
        "ca_icon_pick" => "选择图标",
        "ca_icon_recommended" => "使用推荐图标",
        "ca_icon_custom" => "自定义图标...",
        "ca_icon_cropped_title" => "已自动裁切为正方形",
        "ca_icon_cropped_msg" => "所选图片非正方形，已自动居中裁切为正方形，并生成适配深浅色的黑白图标资源。",
        "ca_icon_err_title" => "无法读取所选图片",
        "ca_dlg_place" => "显示位置",
        "ca_dlg_type" => "动作类型",
        "ca_dlg_type_exe" => "程序或文件",
        "ca_dlg_type_uri" => "系统协议 URI",
        "ca_dlg_type_builtin" => "内置动作",
        "ca_dlg_type_cmd" => "命令行",
        "ca_dlg_type_hotkey" => "快捷键",
        "ca_dlg_type_webhook" => "Webhook",
        "ca_dlg_hotkey_record" => "录入快捷键",
        "ca_dlg_hotkey_empty" => "未设置",
        "ca_dlg_hotkey_press" => "请按下快捷键...",
        "ca_dlg_hotkey_hint" => "连续按两次 Esc 清空输入（最多 4 个按键）",
        "ca_dlg_hotkey_clear" => "清空",
        "ca_dlg_hotkey_close" => "关闭",
        "ca_dlg_browse" => "浏览...",
        "ca_dlg_target" => "目标参数",
        "ca_dlg_target_ph" => "calc.exe / ms-screenclip: / lock",
        "ca_dlg_target_exe_ph" => "例如：calc.exe 或程序完整路径",
        "ca_dlg_target_cmd_ph" => "例如：shutdown /s /t 0 或 curl ...",
        "ca_dlg_target_uri_ph" => "例如：ms-settings:display 或 https://...",
        "ca_dlg_webhook_method" => "请求方式",
        "ca_dlg_webhook_url" => "Webhook URL",
        "ca_dlg_webhook_url_ph" => "https://example.com/api/webhook",
        "ca_dlg_webhook_headers" => "请求头（可选，每行一项 Key: Value）",
        "ca_dlg_webhook_headers_ph" => "Authorization: Bearer your_token",
        "ca_dlg_webhook_body" => "请求体（可选，JSON 或文本）",
        "ca_dlg_webhook_body_ph" => "{\"action\": \"toggle\"}",
        "ca_dlg_wh_on_section" => "配置开启动作",
        "ca_dlg_wh_off_section" => "配置关闭动作（选填）",
        "ca_dlg_wh_off_hint" => "当配置了关闭动作后，此按钮将变为开关，且不受收起控制中心后再执行控制。",
        "ca_dlg_wh_status_section" => "配置开关检查（选填）",
        "ca_dlg_wh_status_url" => "状态检查 URL（留空则仅本地切换状态）",
        "ca_dlg_wh_status_url_ph" => "https://example.com/api/status",
        "ca_dlg_wh_poll" => "轮询频率（仅控制中心打开时轮询）",
        "ca_wh_poll_open" => "仅打开时检查",
        "ca_wh_poll_2s" => "每 2 秒",
        "ca_wh_poll_5s" => "每 5 秒",
        "ca_wh_poll_10s" => "每 10 秒",
        "ca_wh_poll_30s" => "每 30 秒",
        "ca_dlg_wh_match_type" => "IF 匹配规则（满足即视为开启）",
        "ca_wh_match_contains" => "响应包含文本 (contains)",
        "ca_wh_match_equals" => "响应完全等于 (equals)",
        "ca_wh_match_not_contains" => "响应不包含文本 (not contains)",
        "ca_wh_match_json" => "JSON 字段等于 (key=value)",
        "ca_wh_match_status" => "HTTP 状态码等于 (status code)",
        "ca_dlg_wh_match_val" => "匹配值",
        "ca_dlg_wh_match_val_ph" => "例如 on、state=true 或 200",
        "ca_wh_toggle_badge" => "开关",
        "ca_dlg_builtin_select" => "内置动作",
        "ca_dlg_monitor_speed" => "更新速度",
        "ca_speed_slow" => "慢",
        "ca_speed_medium" => "中",
        "ca_speed_fast" => "快",
        "ca_bi_screenshot" => "截图",
        "ca_bi_screen_record" => "屏幕录制",
        "ca_bi_lock" => "锁定屏幕",
        "ca_bi_screenoff" => "关闭显示器",
        "ca_bi_taskmgr" => "任务管理器",
        "ca_bi_settings_display" => "显示设置",
        "ca_bi_settings_sound" => "声音设置",
        "ca_bi_keep_awake" => "保持亮屏",
        "ca_bi_mute_mic" => "麦克风控制",
        "ca_bi_system_proxy" => "系统代理",
        "ca_bi_monitor_cpu" => "CPU 占用",
        "ca_bi_monitor_gpu" => "GPU 占用",
        "ca_bi_monitor_ram" => "RAM 占用",
        "ca_bi_sleep" => "睡眠",
        "ca_bi_hibernate" => "休眠",
        "ca_bi_restart_explorer" => "重启资源管理器",
        "ca_bi_empty_recycle_bin" => "清空回收站",
        "ca_bi_clipboard_history" => "剪贴板历史 (Win+V)",
        "ca_dlg_custom_def" => "自定义",
        "def_snip_full" => "全屏截图",
        "def_snip_rect" => "矩形截图",
        "def_snip_win" => "窗口截图",
        "def_snip_free" => "自由截图",
        "def_calc" => "计算器",
        "def_screenoff" => "息屏",
        "ca_dlg_add" => "添加",
        "ca_dlg_save" => "保存",
        "ca_dlg_cancel" => "取消",
        "ca_icon_0" => "截屏 / 相机",
        "ca_icon_1" => "锁屏",
        "ca_icon_2" => "显示器 / 熄屏",
        "ca_icon_3" => "任务管理器 / 诊断",
        "ca_icon_4" => "剪贴板",
        "ca_icon_5" => "终端 / 命令",
        "ca_icon_6" => "设置",
        "ca_icon_7" => "音频",
        "ca_icon_8" => "电源",
        "ca_icon_9" => "应用 / 启动",
        "ca_icon_10" => "计算器",
        "ca_icon_11" => "记事本",
        "ca_icon_12" => "星标",

        "st_title" => "应用设置",
        "st_lang_label" => "语言/Language",
        "st_lang_desc" => "选择界面显示语言，切换后立即生效",
        "st_autostart_title" => "开机静默自启动",
        "st_autostart_desc" => "登录 Windows 时自动在系统托盘启动并守护控制中心接管",
        "st_tray_title" => "退出后继续运行",
        "st_tray_desc" => "关闭窗口后保持后台守护运行，当 ShellHost 重启时自动恢复接管",
        "st_show_tray_title" => "显示托盘图标",
        "st_show_tray_desc" => "在任务栏通知区域显示 WinControlBar 图标与快捷菜单",
        "st_remember_pos_title" => "保留位置",
        "st_remember_pos_desc" => "开启后保留上次滚动位置；关闭时每次收起控制中心自动回到顶部",
        "st_data_title" => "数据与维护",
        "st_data_dir_fmt" => "配置与日志目录：{0}",
        "st_open_dir" => "打开配置与日志目录",
        "st_reset_cfg" => "重置为默认配置",
        "st_exit" => "退出程序",
        "st_about_title" => "关于 WinControlBar",
        "st_about_ver" => $"版本 {EditionVer} · 适用于 Windows 11 {EditionRange}",
        "st_license_sub" => "GNU 通用公共许可证第 3 版",
        "st_license_body" => "本软件为自由软件，您可以在自由软件基金会发布的 GNU 通用公共许可证第 3 版（GPL-3.0）或任何更高版本的条款下重新分发和/或修改它。",
        "st_copyright_title" => "版权",

        _ => k
    };

    private static string GetEn(string k) => k switch
    {

        "title_badge" => "For 24H2-26H2",
        "nav_overview" => "Overview",
        "nav_tiles" => "System Tiles",
        "nav_actions" => "Custom Buttons",
        "nav_settings" => "Settings",
        "tray_tip" => "WinControlBar — Windows Control Center Customizer",
        "tray_settings" => "Settings",
        "tray_reset" => "Reset Status",
        "tray_stop_exit" => "Stop & Exit",

        "crash_title" => "WinControlBar Safety Protection",
        "crash_body" => "File Explorer restarted twice within 30 seconds. Control Center takeover has been automatically disabled to keep Windows stable.",

        "status_waiting" => "Waiting for Control Center process...",
        "status_missing_dll" => "Hook engine not found: {0}",
        "status_no_target" => "ShellHost not running. Press Win+A once to launch it.",
        "status_connected" => "Connected to {0} (PID {1})",
        "status_failed" => "Failed to attach to {0} (HR=0x{1:X8})",
        "status_restarting" => "Target process restarted, reconnecting...",
        "status_resetting" => "Resetting takeover...",
        "status_detached" => "Takeover detached (native Control Center restored)",
        "status_exception" => "Connection error: {0}",

        "ov_title" => "Control Center Takeover",
        "ov_desc" => "Keep native Control Center logic and touch gestures intact while hiding unused tiles, compacting layout, and adding quick actions like Screenshot.",
        "ov_enable_title" => "Enable WinControlBar Takeover",
        "ov_enable_desc" => "Turning this off immediately restores the stock Windows 11 Control Center",
        "ov_compat_title" => "Compatibility Warning",
        "ov_compat_out_of_range" => "Your Windows version is outside the compatible range (24H2–26H2). Takeover may have no effect or could even cause process crashes. Please download and install the matching edition.",
        "ov_engine_title" => "Engine Status",
        "ov_open_cc" => "Open Control Center",
        "ov_reset_hook" => "Reset Takeover",
        "ov_detach_hook" => "Detach Takeover",
        "ov_preview_title" => "Live Layout & Reorder",
        "ov_preview_desc" => "Drag-to-reorder is disabled in Quick Settings while active, but you can reorder here.",
        "ov_preview_legend" => "Highlighted tiles are built-in system tiles. Click a folder to open its subpage and reorder.",
        "ov_folder_empty" => "No enabled buttons in this folder",

        "upd_title" => "Check for Updates",
        "upd_check_btn" => "Check Now",
        "upd_checking_btn" => "Checking...",
        "upd_download_btn" => "Download Installer",
        "upd_release_btn" => "Release Page",
        "upd_idle_fmt" => "Current version {0}",
        "upd_idle_checked_fmt" => "Current version {0} · Last checked: {1}",
        "upd_checking" => "Checking for updates...",
        "upd_uptodate_fmt" => "Up to date ({0})",
        "upd_available_fmt" => "New version available: {0} ({1})",
        "upd_cross_fmt" => "Matching edition for your Windows: {0} ({1})",
        "upd_cross_no_ver_fmt" => "Matching edition for your Windows: {0}",
        "upd_unsupported_os" => "Your Windows build is not listed in the compatibility table yet. Check the Releases page.",
        "upd_error_fmt" => "Unable to check for updates ({0})",
        "upd_notify_title" => "WinControlBar Update Available",
        "upd_notify_body" => "Version {0} is available. Open WinControlBar to download the installer.",
        "upd_notify_cross_title" => "WinControlBar Matching Edition Found",
        "upd_notify_cross_body" => "A matching edition ({0}) for your current Windows version is available. Open WinControlBar to download.",

        "tl_title" => "System Tiles & Brightness",
        "tl_desc" => "Show or hide native tiles and choose a brightness backend. Drag tiles on the Overview page to reorder.",
        "tl_max_rows_title" => "Max Visible Rows",
        "tl_max_rows_desc" => "Limit visible rows per screen to 1–5. Scrolls smoothly when overflowing and shrinks when fewer tiles exist.",
        "tl_row_fmt" => "{0} row(s)",
        "tl_bright_title" => "Brightness Backend",
        "tl_bright_desc" => "Windows only shows brightness for internal WMI panels. Choose a backend for your display:",
        "tl_hide_disabled_bright_title" => "Auto-hide disabled native brightness sliders",
        "tl_hide_disabled_bright_desc" => "On multi-monitor setups, Windows may show grayed-out brightness sliders that cannot be adjusted. Toggle this on to hide them.",
        "tl_b_off" => "Off",
        "tl_b_ddc_hl" => "DDC/CI High-Level",
        "tl_b_ddc_vcp" => "DDC/CI VCP 0x10",
        "tl_b_gamma" => "Driver Gamma",
        "tl_b_overlay" => "Software Dim Overlay",
        "tl_probe" => "Check Support",
        "tl_probe_fmt" => "Display capability check:\n• DDC/CI High-Level: {0}\n• DDC/CI VCP 0x10: {1}\n• Driver Gamma Ramp: {2}\n• Software Dim Overlay: {3}",
        "tl_supported" => "Supported ✅",
        "tl_unsupported" => "Not supported ❌",
        "tl_gamma_ok" => "Readable ✅",
        "tl_gamma_no" => "Not supported ❌ (common on remote/virtual displays)",
        "tl_overlay_ok" => "Available ✅ (software dim only)",
        "tl_list_title" => "Native Tile Visibility",
        "tl_rescan" => "Rescan",
        "tl_discovered_desc" => "Discovered from current Control Center",

        "ca_title" => "Custom Buttons",
        "ca_desc" => "Add or manage quick buttons such as Screenshot, Lock, Screen Off, or any app. Reorder them on the Overview page.",
        "ca_add" => "Add Button",
        "ca_add_folder" => "Add Folder",
        "ca_folder_sub_fmt" => "Folder · {0} item(s)",
        "ca_folder_empty_hint" => "No buttons in this folder yet. Assign a folder when editing a button.",
        "ca_dlg_folder_add_title" => "Add Folder",
        "ca_dlg_folder_edit_title" => "Edit Folder",
        "ca_dlg_folder_name" => "Folder Name",
        "ca_dlg_folder_name_ph" => "e.g. Tools, Power",
        "ca_dlg_folder_name_def" => "New Folder",
        "ca_dlg_folder_enable_act" => "Enable Action",
        "ca_dlg_folder_enable_act_desc" => "When enabled, left side runs the action and right chevron opens the folder",
        "ca_dlg_folder_act_name" => "Action Name",
        "ca_dlg_parent_folder" => "Folder",
        "ca_dlg_parent_none" => "None",
        "ca_del_folder_title" => "Delete Folder",
        "ca_del_folder_body_fmt" => "Folder \"{0}\" contains {1} button(s). How would you like to proceed?",
        "ca_del_folder_empty_body_fmt" => "Delete empty folder \"{0}\"?",
        "ca_del_folder_with_children" => "Delete with Buttons",
        "ca_del_folder_ungroup" => "Ungroup Folder",
        "ca_place_tile" => "Tile Grid",
        "ca_place_footer" => "Footer",
        "ca_run_as_admin" => "Run as administrator",
        "ca_close_first" => "Close Control Center before executing",
        "ca_edit" => "Edit",
        "ca_delete" => "Delete",
        "ca_limit_title" => "Footer Full",
        "ca_limit_body" => "At most 3 custom buttons can be enabled in the footer to avoid pushing out the native Settings icon.\nDisable or move one first.",
        "ca_ok" => "OK",
        "ca_dlg_title" => "Add Custom Button",
        "ca_dlg_edit_title" => "Edit Custom Button",
        "ca_dlg_name" => "Title",
        "ca_dlg_name_ph" => "e.g. Screenshot / Calculator / Sleep",
        "ca_dlg_name_def" => "Calculator",
        "ca_dlg_icon" => "Icon",
        "ca_icon_pick" => "Choose Icon",
        "ca_icon_recommended" => "Use Recommended",
        "ca_icon_custom" => "Custom Icon...",
        "ca_icon_cropped_title" => "Auto-cropped to square",
        "ca_icon_cropped_msg" => "The selected image was not square. It has been center-cropped and converted to dark/light monochrome icons.",
        "ca_icon_err_title" => "Unable to load image",
        "ca_dlg_place" => "Placement",
        "ca_dlg_type" => "Action Type",
        "ca_dlg_type_exe" => "Program or File",
        "ca_dlg_type_uri" => "Protocol URI",
        "ca_dlg_type_builtin" => "Built-in Action",
        "ca_dlg_type_cmd" => "Command Line",
        "ca_dlg_type_hotkey" => "Shortcut",
        "ca_dlg_type_webhook" => "Webhook",
        "ca_dlg_hotkey_record" => "Record Shortcut",
        "ca_dlg_hotkey_empty" => "Not set",
        "ca_dlg_hotkey_press" => "Press shortcut keys...",
        "ca_dlg_hotkey_hint" => "Press Esc twice to clear (up to 4 keys)",
        "ca_dlg_hotkey_clear" => "Clear",
        "ca_dlg_hotkey_close" => "Close",
        "ca_dlg_browse" => "Browse...",
        "ca_dlg_target" => "Target",
        "ca_dlg_target_ph" => "calc.exe / ms-screenclip: / lock",
        "ca_dlg_target_exe_ph" => "e.g. calc.exe or full file path",
        "ca_dlg_target_cmd_ph" => "e.g. shutdown /s /t 0 or curl ...",
        "ca_dlg_target_uri_ph" => "e.g. ms-settings:display or https://...",
        "ca_dlg_webhook_method" => "HTTP Method",
        "ca_dlg_webhook_url" => "Webhook URL",
        "ca_dlg_webhook_url_ph" => "https://example.com/api/webhook",
        "ca_dlg_webhook_headers" => "Headers (optional, one Key: Value per line)",
        "ca_dlg_webhook_headers_ph" => "Authorization: Bearer your_token",
        "ca_dlg_webhook_body" => "Body (optional, JSON or text)",
        "ca_dlg_webhook_body_ph" => "{\"action\": \"toggle\"}",
        "ca_dlg_wh_on_section" => "Turn ON Action",
        "ca_dlg_wh_off_section" => "Turn OFF Action (Optional)",
        "ca_dlg_wh_off_hint" => "Once a turn-off action is configured, this button becomes a switch and is no longer affected by 'Close Quick Settings first'.",
        "ca_dlg_wh_status_section" => "Switch Status Check (Optional)",
        "ca_dlg_wh_status_url" => "Status URL (leave blank to track state locally)",
        "ca_dlg_wh_status_url_ph" => "https://example.com/api/status",
        "ca_dlg_wh_poll" => "Poll interval (active only while Quick Settings is open)",
        "ca_wh_poll_open" => "Check on open only",
        "ca_wh_poll_2s" => "Every 2s",
        "ca_wh_poll_5s" => "Every 5s",
        "ca_wh_poll_10s" => "Every 10s",
        "ca_wh_poll_30s" => "Every 30s",
        "ca_dlg_wh_match_type" => "IF Match Rule (switch is ON when matched)",
        "ca_wh_match_contains" => "Response contains",
        "ca_wh_match_equals" => "Response equals",
        "ca_wh_match_not_contains" => "Response does not contain",
        "ca_wh_match_json" => "JSON field equals (key=value)",
        "ca_wh_match_status" => "HTTP status code equals",
        "ca_dlg_wh_match_val" => "Match value",
        "ca_dlg_wh_match_val_ph" => "e.g. on, state=true, or 200",
        "ca_wh_toggle_badge" => "Switch",
        "ca_dlg_builtin_select" => "Built-in Action",
        "ca_dlg_monitor_speed" => "Refresh Speed",
        "ca_speed_slow" => "Slow",
        "ca_speed_medium" => "Medium",
        "ca_speed_fast" => "Fast",
        "ca_bi_screenshot" => "Screenshot",
        "ca_bi_screen_record" => "Screen Recording",
        "ca_bi_lock" => "Lock Screen",
        "ca_bi_screenoff" => "Turn Off Display",
        "ca_bi_taskmgr" => "Task Manager",
        "ca_bi_settings_display" => "Display Settings",
        "ca_bi_settings_sound" => "Sound Settings",
        "ca_bi_keep_awake" => "Keep Awake",
        "ca_bi_mute_mic" => "Microphone Control",
        "ca_bi_system_proxy" => "System Proxy",
        "ca_bi_monitor_cpu" => "CPU Usage",
        "ca_bi_monitor_gpu" => "GPU Usage",
        "ca_bi_monitor_ram" => "RAM Usage",
        "ca_bi_sleep" => "Sleep",
        "ca_bi_hibernate" => "Hibernate",
        "ca_bi_restart_explorer" => "Restart Explorer",
        "ca_bi_empty_recycle_bin" => "Empty Recycle Bin",
        "ca_bi_clipboard_history" => "Clipboard History (Win+V)",
        "ca_dlg_custom_def" => "Custom",
        "def_snip_full" => "Fullscreen Snip",
        "def_snip_rect" => "Rectangle Snip",
        "def_snip_win" => "Window Snip",
        "def_snip_free" => "Freeform Snip",
        "def_calc" => "Calculator",
        "def_screenoff" => "Screen Off",
        "ca_dlg_add" => "Add",
        "ca_dlg_save" => "Save",
        "ca_dlg_cancel" => "Cancel",
        "ca_icon_0" => "Screenshot / Camera",
        "ca_icon_1" => "Lock Screen",
        "ca_icon_2" => "Display / Screen Off",
        "ca_icon_3" => "Task Manager / Diagnostics",
        "ca_icon_4" => "Clipboard",
        "ca_icon_5" => "Terminal / Command",
        "ca_icon_6" => "Settings",
        "ca_icon_7" => "Audio",
        "ca_icon_8" => "Power",
        "ca_icon_9" => "App / Launch",
        "ca_icon_10" => "Calculator",
        "ca_icon_11" => "Notepad",
        "ca_icon_12" => "Star",

        "st_title" => "Settings",
        "st_lang_label" => "Language",
        "st_lang_desc" => "Choose interface display language (applies immediately)",
        "st_autostart_title" => "Start silently at sign-in",
        "st_autostart_desc" => "Launch WinControlBar in the system tray after Windows sign-in",
        "st_tray_title" => "Keep running in background",
        "st_tray_desc" => "Keep watching ShellHost in the background after closing the window",
        "st_show_tray_title" => "Show tray icon",
        "st_show_tray_desc" => "Display the WinControlBar icon and menu in the system tray",
        "st_remember_pos_title" => "Remember Scroll Position",
        "st_remember_pos_desc" => "Keep the last scroll position when reopened; resets to top on close when turned off",
        "st_data_title" => "Data & Maintenance",
        "st_data_dir_fmt" => "Config & log folder: {0}",
        "st_open_dir" => "Open Config Folder",
        "st_reset_cfg" => "Reset Defaults",
        "st_exit" => "Exit",
        "st_about_title" => "About WinControlBar",
        "st_about_ver" => $"Version {EditionVer} · For Windows 11 {EditionRange}",
        "st_license_sub" => "GNU General Public License v3.0",
        "st_license_body" => "This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version.",
        "st_copyright_title" => "Copyright",

        _ => k
    };

    public static string ResolveActionDisplayTitle(CustomActionItem act)
    {
        if (string.Equals(act.ActionType, "builtin", StringComparison.OrdinalIgnoreCase))
        {
            string? key = act.Target.ToLowerInvariant() switch
            {
                "mute_mic" => "ca_bi_mute_mic",
                "keep_awake" => "ca_bi_keep_awake",
                "system_proxy" => "ca_bi_system_proxy",
                "monitor_cpu" => "ca_bi_monitor_cpu",
                "monitor_gpu" => "ca_bi_monitor_gpu",
                "monitor_ram" => "ca_bi_monitor_ram",
                _ => null
            };
            if (key != null) return T(key);
        }
        return act.Title;
    }

    public static string TileTitle(string id, string fallback)
    {
        if (IsZh) return fallback;
        if (!string.Equals(_lang, EnUs, StringComparison.OrdinalIgnoreCase))
        {
            var extra = LocExtra.TileTitle(_lang, id);
            if (extra != null) return extra;
        }
        return id switch
        {
            "Microsoft.QuickAction.WiFi" => "Wi-Fi",
            "Microsoft.QuickAction.Bluetooth" => "Bluetooth",
            "Microsoft.QuickAction.AirplaneMode" => "Airplane mode",
            "Microsoft.QuickAction.MobileHotspot" => "Mobile hotspot",
            "Microsoft.QuickAction.PowerBattery" => "Battery saver / Power",
            "Microsoft.QuickAction.BlueLightReduction" => "Night light",
            "Microsoft.QuickAction.Accessibility" => "Accessibility",
            "Microsoft.QuickAction.LiveCaptions" => "Live captions",
            "Microsoft.QuickAction.ProjectL2" => "Project",
            "Microsoft.QuickAction.Cast" => "Cast",
            "Microsoft.QuickAction.NearShare" => "Nearby sharing",
            "Microsoft.QuickAction.RotationLock" => "Rotation lock",
            "Microsoft.QuickAction.Vpn" => "VPN",
            _ => fallback
        };
    }

    public static string TileDesc(string id, string fallback)
    {
        if (IsZh) return fallback;
        if (!string.Equals(_lang, EnUs, StringComparison.OrdinalIgnoreCase))
        {
            var extra = LocExtra.TileDesc(_lang, id);
            if (extra != null) return extra;
        }
        return id switch
        {
            "Microsoft.QuickAction.WiFi" => "Wireless network connections",
            "Microsoft.QuickAction.Bluetooth" => "Bluetooth toggle and device list",
            "Microsoft.QuickAction.AirplaneMode" => "Master wireless toggle (rarely used on desktops)",
            "Microsoft.QuickAction.MobileHotspot" => "Share current internet connection",
            "Microsoft.QuickAction.PowerBattery" => "Power and battery modes",
            "Microsoft.QuickAction.BlueLightReduction" => "Eye-comfort color temperature",
            "Microsoft.QuickAction.Accessibility" => "Magnifier, Narrator and accessibility options",
            "Microsoft.QuickAction.LiveCaptions" => "Real-time captions for system audio",
            "Microsoft.QuickAction.ProjectL2" => "Duplicate or extend displays",
            "Microsoft.QuickAction.Cast" => "Wirelessly cast to external displays",
            "Microsoft.QuickAction.NearShare" => "Share files over local network",
            "Microsoft.QuickAction.RotationLock" => "Lock screen orientation on tablets/2-in-1s",
            "Microsoft.QuickAction.Vpn" => "Quick access to system VPN",
            _ => fallback
        };
    }
}
