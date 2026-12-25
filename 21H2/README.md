# WinControlBar

<p align="center">
  <strong>Native-grade Windows 11 Control Center (Quick Settings) customization engine</strong><br/>
  <a href="#english">English</a> · <a href="#简体中文">简体中文</a>
</p>

---

## English

**WinControlBar** is a standalone WinUI 3 + C++/WinRT utility targeting **Windows 11** on **x64** and **ARM64**. Rather than replacing the system Control Center with a third-party clone or modifying system binaries, it attaches to the live Quick Settings visual tree at runtime and reshapes its presentation non-destructively.

### How It Works

WinControlBar is split into two components: a WinUI 3 configurator/watchdog (`WinControlBar.exe`) and a lightweight native COM TAP DLL (`WinControlBar.Hook.dll`).

1. **Sanctioned XAML Diagnostics Injection (`InitializeXamlDiagnosticsEx`)**
   - `WinControlBar.exe` locates the active Quick Settings host process (`ShellExperienceHost.exe` on Windows 11 21H2–23H2) and calls Microsoft's documented `InitializeXamlDiagnosticsEx` API to load `WinControlBar.Hook.dll` as an `IObjectWithSite` / `IVisualTreeServiceCallback2` TAP (Test Automation Provider).
   - No system files are patched, no API hooks or inline detours are installed, and no third-party injection framework is required. Disabling or detaching takeover restores the stock Control Center immediately.
   - An in-process epoch counter (`s_activeHookEpoch`) and DOM idempotency checks ensure only a single active hook instance operates on `ShellExperienceHost.exe`, preventing duplicate wrappers or orphaned UI nodes across re-attaches.

2. **Non-Destructive `ItemsSource` Filtering & Unified Interleaved Layout**
   - `ControlCenter.dll` assumes every item inside `RootGridView.ItemsSource` is a genuine `ControlCenter.QuickActionViewModel`. Inserting foreign objects directly into `ItemsSource` causes access violations inside `ControlCenter.dll`.
   - WinControlBar snapshots the original `IObservableVector`, subscribes to its `VectorChanged` events (to pick up dynamically added hardware tiles such as Color Profile or Rotation Lock), and binds a filtered/reordered observable vector containing **only real native ViewModels**.
   - Custom quick-action tiles are rendered on a synchronized `Canvas` layer interleaved via a unified slot index (`tileOrder`), while native tiles are shifted cleanly using `TranslateTransform` (with native Quick Settings drag-to-reorder disabled to avoid visual-state fights).

3. **Decoupled Outer `ScrollViewer` (Natural Scrolling)**
   - Windows 11's `ControlCenter.dll` hardcodes a 2-row (`192px`) page stride on `RootGridView`'s internal `ScrollViewer`, snapping scroll offsets back to page boundaries whenever row count is customized.
   - WinControlBar strips `RootGridView`'s internal `ScrollViewer` via a minimal `<ItemsPresenter/>` `ControlTemplate` (saved and restored on detach) and wraps both `RootGridView` and the custom-tile `Canvas` inside a clean outer `ScrollViewer` with `SnapPointsType::None`. Both layers scroll together on the composition thread with zero drift and no snap-back.

4. **Shell & Layout Fixes**
   - **Top-bar jitter suppression**: Subclasses `ControlCenterWindow` (`WM_WINDOWPOSCHANGING`) against `rcMonitor` to eliminate vertical jump/jitter when third-party top bars (such as MyDockFinder) reserve top work-area height.
   - **L2 header alignment**: Clears the default `154px` template `MinWidth` on `L2Frame` `ToggleSwitch` headers (Wi-Fi / Bluetooth submenus) so the switch aligns flush to the right edge on cold start.
   - **Footer coexistence**: Measures left-side native elements in `FooterGrid` (e.g., laptop battery indicator) and offsets custom footer buttons past them.

5. **Brightness Backends & Crash Protection**
   - Injects a native-styled `Slider` row above `SlidersGroup` inside `L1Grid` (cloned from the live Volume slider's `Style` and measured geometry), backed by user-selectable `DDC/CI` (High-Level / VCP `0x10`), GDI `GammaRamp`, or a click-through software dim overlay.
   - Monitors `explorer.exe` PIDs in the background; if Explorer restarts twice within 30 seconds while takeover is active, takeover is automatically disabled and a localized notification is raised.

### Key Capabilities

- Hide/show native Quick Settings tiles, set visible rows (1–5), and reorder native + custom tiles via drag-and-drop preview.
- Add, edit, and place custom buttons (tile grid or footer, max 3 footer buttons) with system Fluent icons or auto-cropped monochrome dark/light custom PNG icons.
- Optional brightness slider for external/desktop monitors, bilingual UI (English / Simplified Chinese), WinUI 3 tray menu, and one-click Reset / Detach takeover.

### Build Requirements

- Windows 11 SDK (`10.0.26100.0` or newer) + MSVC Build Tools (`x64` and/or `ARM64` C++20 toolset)
- .NET 10 SDK (`net10.0-windows10.0.22621.0`)
- Inno Setup 6 (optional, for packaging installers)

```bat
build.bat x64
build.bat arm64
```

### Copyright

© [FrostPeak Studio](https://frostpeak.studio)

---

## 简体中文

**WinControlBar** 是一款面向 **Windows 11**、支持 **x64** 与 **ARM64** 的原生风格控制中心自定义工具。它不修改系统文件、不重造假控制中心，而是在运行时无痕接入系统控制中心的 XAML 视觉树，在不破坏原生二级菜单与触控逻辑的前提下重塑界面。

### 实现原理

WinControlBar 由两部分组成：WinUI 3 配置与守护主程序（`WinControlBar.exe`）以及轻量化原生 COM TAP 动态库（`WinControlBar.Hook.dll`）。

1. **基于官方 XAML Diagnostics 的运行时接入（`InitializeXamlDiagnosticsEx`）**
   - 主程序定位当前控制中心宿主进程（Windows 11 21H2–23H2 为 `ShellExperienceHost.exe`），调用微软公开的 `InitializeXamlDiagnosticsEx` 接口加载 `WinControlBar.Hook.dll`，以 `IObjectWithSite` + `IVisualTreeServiceCallback2` 的方式监听并操作实时视觉树。
   - 不篡改系统文件、不做 Inline Hook、不依赖第三方注入框架；关闭或退出接管即可立刻还原为原装控制中心。
   - 进程内维护活跃代号（`s_activeHookEpoch`）与视觉树幂等校验，确保同一 `ShellExperienceHost.exe` 内始终只有一个 Hook 实例接管，避免重复附加导致节点叠加或套娃。

2. **非破坏性 `ItemsSource` 过滤与统一混排布局**
   - 系统 `ControlCenter.dll` 强假设 `RootGridView.ItemsSource` 内的每一项都是原生 `ControlCenter.QuickActionViewModel`，直接塞入非原生对象会触发访问冲突。
   - WinControlBar 保存原始 `IObservableVector` 并监听其 `VectorChanged` 事件（实时捕获颜色配置文件、旋转锁定等动态硬件卡片），对外绑定一份**仅包含真实原生 ViewModel** 的过滤/重排集合。
   - 自定义卡片绘制在独立的同步 `Canvas` 层上，通过统一槽位序列（`tileOrder`）与原生卡片混排；原生卡片通过 `TranslateTransform` 精准让位（同时禁用控制中心内拖拽，避免视觉状态冲突）。

3. **剥离内层 `ScrollViewer` 实现自然平滑滚动**
   - 微软原生 `ControlCenter.dll` 在 `RootGridView` 内部 `ScrollViewer` 上硬编码了每页 2 行（`192px`）的分页回弹逻辑，自定义行数时会与滚动位置冲突。
   - WinControlBar 通过极简 `<ItemsPresenter/>` 模板（退出时完整还原原模板）剥离 `RootGridView` 内层 `ScrollViewer`，并将 `RootGridView` 与自定义卡片层一同包裹进外层独立 `ScrollViewer`（关闭强制吸附），实现合成线程同步滚动，零漂移、不回弹。

4. **外壳与布局修正**
   - **顶栏防抖**：对 `ControlCenterWindow` 进行 `WM_WINDOWPOSCHANGING` 子类化并基于 `rcMonitor` 对齐，消除 MyDockFinder 等第三方顶栏导致的展开下移抽搐。
   - **二级页面标题开关对齐**：清除 `L2Frame` 顶部 `ToggleSwitch` 模板内默认的 `154px` `MinWidth` 占位，修复冷启动首次进入 WLAN / 蓝牙二级页时开关偏离右边缘的问题。
   - **底部栏自动避让**：动态测量 `FooterGrid` 左侧原生元素（如笔记本电池电量图标）的占用宽度，将自定义底部按钮自动顺延排列在其右侧。

5. **亮度控制与崩溃自保护**
   - 在 `L1Grid` 中克隆原生音量条 `Slider.Style` 与像素几何尺寸，在音量条上方插入统一风格的亮度条，支持按需切换 `DDC/CI`（高级 / VCP `0x10`）、驱动 `GammaRamp` 与软件半透明遮罩。
   - 后台监控 `explorer.exe` 进程状态：若接管开启期间资源管理器在 30 秒内连续重启 2 次，自动关闭接管并发送系统通知。

### 主要功能

- 自由显示/隐藏原生卡片、自定义显示行数（1–5 行），在主界面预览区拖拽完成原生与自定义卡片的统一排序。
- 添加/编辑自定义按钮（卡片区或底部栏），支持调用全部系统 `Segoe Fluent Icons` 图标，或导入本地图片自动居中裁切为正方形并生成适配深浅色的黑白单色图标。
- 外接显示器亮度条、中英双语实时切换、原生 WinUI 3 托盘右键菜单与一键重置/退出接管。

### 编译环境

- Windows 11 SDK（`10.0.26100.0` 及以上）+ MSVC Build Tools（`x64` / `ARM64` C++20 工具链）
- .NET 10 SDK（`net10.0-windows10.0.22621.0`）
- Inno Setup 6（可选，用于制作安装包）

```bat
build.bat x64
build.bat arm64
```

### 版权

© [FrostPeak Studio](https://frostpeak.studio)
