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
   - `WinControlBar.exe` locates the active Quick Settings host process (`ShellHost.exe` on Windows 11 24H2+, with fallback to `ShellExperienceHost.exe`) and calls Microsoft's documented `InitializeXamlDiagnosticsEx` API to load `WinControlBar.Hook.dll` as an `IObjectWithSite` / `IVisualTreeServiceCallback2` TAP (Test Automation Provider).
   - No system files are patched, no API hooks or inline detours are installed, and no third-party injection framework is required. Disabling or detaching takeover restores the stock Control Center immediately.
   - An in-process epoch counter (`s_activeHookEpoch`) and DOM idempotency checks ensure only a single active hook instance operates on `ShellHost.exe`, preventing duplicate wrappers or orphaned UI nodes across re-attaches.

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


---

# WinControlBar

<p align="center">
  <strong>Native-grade Windows 11 Control Center (Quick Settings) customization engine</strong><br/>
  <a href="#english">English</a> · <a href="#简体中文">简体中文</a>
</p>

---

## English

**WinControlBar** is a native-style Quick Settings customization tool for **Windows 11**, available for **x64** and **ARM64**. It doesn't modify system files or build a fake Quick Settings panel. It attaches to the built-in one at runtime and keeps the native submenus and touch gestures intact.

### Choosing a Version

This repository has several folders named after Windows versions. Read them like this:

A folder's name is the first Windows version it supports, and it covers everything up to (but not including) the version named by the next folder. For example, the `21H2` folder starts at 21H2, and the next folder is `24H2`, so its range is 21H2-23H2, not including 24H2.

For example:

- [`21H2`](21H2): for Windows 11 21H2-23H2
- [`24H2`](24H2): for Windows 11 24H2-the next version

If you're looking at the latest folder, go by the actual compatibility range of the program. If your Windows version is outside the range, do not install it.

Every version ships separate x64 and ARM64 installers. If you're not sure which to pick, go with x64.

### Features

- Hide native tiles you don't need, set how many rows to show, and reorder by drag and drop
- Add custom buttons (screenshot, lock screen, any program or command) to the tile area or the footer
- Use the full set of system icons, or import your own image and get light and dark icons generated automatically
- Add a brightness slider for external monitors
- Detach takeover at any time and the stock Quick Settings comes right back
- English / Simplified Chinese UI, tray menu, silent startup at sign-in
- And more

### How It Works

See the README inside the folder for your Windows version.

---

## 简体中文

**WinControlBar** 是一款面向 **Windows 11**、支持 **x64** 与 **ARM64** 的原生风格控制中心（快速设置）自定义工具。它不修改系统文件、不重造假控制中心，而是在运行时接入系统自带的控制中心，保留原生的二级菜单与触控手势。

### 如何选择版本

仓库里有多个以 Windows 版本号命名的文件夹，请这样理解：

文件夹名是该版本开始兼容的系统版本，兼容范围到下一个文件夹的版本号为止（不含）。例如 `21H2` 文件夹从 21H2 开始兼容，下一个文件夹是 `24H2`，所以它的范围是 21H2-23H2，不含 24H2。

举例：

- [`21H2`](21H2)：适用于 Windows 11 21H2-23H2
- [`24H2`](24H2)：适用于 Windows 11 24H2-下一个版本

如果你查看的是最新的文件夹，则请以实际程序的兼容范围为准。如果你的系统版本不在对应范围内，请不要安装。

每个版本都提供 x64 和 ARM64 两种安装包，不确定的话选 x64 即可。

### 主要功能

- 隐藏不需要的原生卡片，自定义显示行数，拖拽排序
- 添加自定义按钮（截屏、锁屏、任意程序或命令），可放在卡片区或底部栏
- 使用系统全部图标，或导入自己的图片，自动生成深浅色图标
- 为外接显示器添加亮度条
- 随时一键退出接管，立刻还原原版控制中心
- 中英双语、托盘菜单、开机静默自启
- 以及更多

### 实现原理

请查看对应适用版本文件夹里的 README。

```bat
build.bat x64
build.bat arm64
```

