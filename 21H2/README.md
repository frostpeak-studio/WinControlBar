# WinControlBar · 21H2-23H2

<p align="center">
  <strong>Windows 11 21H2-23H2 (Build 22000-26099)</strong><br/>
  <a href="#english">English</a> · <a href="#简体中文">简体中文</a>
</p>

---

## English

**Supported versions: Windows 11 21H2-23H2 (Build 22000-26099).** If your Windows version is outside this range, do not install it.

### How It Works

WinControlBar consists of two parts: the WinUI 3 configuration and watchdog app (`WinControlBar.exe`) and a lightweight native COM TAP DLL (`WinControlBar.Hook.dll`).

1. **Runtime attachment via official XAML Diagnostics (`InitializeXamlDiagnosticsEx`)**
   - The main app locates the Quick Settings host process (`ShellExperienceHost.exe` on 21H2-23H2), calls Microsoft's public `InitializeXamlDiagnosticsEx` API to load `WinControlBar.Hook.dll`, and observes and modifies the live visual tree via `IObjectWithSite` + `IVisualTreeServiceCallback2`.
   - Doesn't modify system files, use inline hooks, or rely on third-party injection frameworks; turning off or detaching takeover restores the stock Quick Settings right away.
   - Maintains an in-process active epoch (`s_activeHookEpoch`) with idempotent visual-tree checks, ensuring only one hook instance runs inside a given `ShellExperienceHost.exe` process and preventing repeated attachments from stacking or nesting elements.

2. **Non-destructive `ItemsSource` filtering and unified mixed layout**
   - The system's `ControlCenter.dll` strictly assumes every item in `RootGridView.ItemsSource` is a native `ControlCenter.QuickActionViewModel`; inserting non-native objects directly triggers an access violation.
   - WinControlBar keeps the original `IObservableVector` and listens to its `VectorChanged` event (capturing dynamic hardware tiles such as color profile and rotation lock in real time), while binding a filtered and reordered collection containing **only genuine native ViewModels**.
   - Custom tiles are drawn on a separate synchronized `Canvas` layer and interleaved with native tiles using a unified slot sequence (`tileOrder`); native tiles shift cleanly out of the way via `TranslateTransform` (in-panel dragging is also disabled to avoid visual state conflicts).

3. **Stripping the inner `ScrollViewer` for smooth, natural scrolling**
   - Microsoft's stock `ControlCenter.dll` hardcodes 2-row (`192px`) paged snap-back on `RootGridView`'s internal `ScrollViewer`, which conflicts with the scroll position when using a custom row count.
   - WinControlBar strips `RootGridView`'s inner `ScrollViewer` with a minimal `<ItemsPresenter/>` template (fully restored on exit), then wraps both `RootGridView` and the custom tile layer in a single outer `ScrollViewer` (with snap points disabled) for compositor-synced scrolling with zero drift and no snap-back.

4. **Shell and layout fixes**
   - **Top-bar anti-jitter**: Subclasses `ControlCenterWindow` on `WM_WINDOWPOSCHANGING` and aligns it against `rcMonitor`, eliminating the downward jitter when opening Quick Settings alongside third-party top bars like MyDockFinder.
   - **Submenu header toggle alignment**: Removes the default `154px` `MinWidth` reservation inside the `ToggleSwitch` template at the top of `L2Frame`, fixing the toggle drifting away from the right edge on the first cold-start open of the WLAN / Bluetooth submenu.
   - **Automatic footer clearance**: Dynamically measures the width occupied by native left-side elements in `FooterGrid` (such as the laptop battery indicator) and shifts custom footer buttons automatically to the right of them.

5. **Brightness control and crash protection**
   - Clones the native volume slider's `Slider.Style` and pixel geometry inside `L1Grid` to insert a matching brightness slider above it, supporting on-demand switching between `DDC/CI` (Advanced / VCP `0x10`), driver `GammaRamp`, and a software dimming overlay.
   - Monitors `explorer.exe` in the background: if Explorer restarts twice in a row within 30 seconds while takeover is active, takeover turns off automatically and sends a system notification.

### Build Requirements

- Windows 11 SDK (`10.0.26100.0` or later) + MSVC Build Tools (`x64` / `ARM64` C++20 toolchain)
- .NET 10 SDK (`net10.0-windows10.0.22621.0`)
- Inno Setup 6 (optional, for building the installer)

```bat
build.bat x64
build.bat arm64
```

---

## 简体中文

**适用范围：Windows 11 21H2-23H2（Build 22000-26099）。** 如果你的系统版本不在这个范围内，请不要安装。

### 实现原理

WinControlBar 由两部分组成：WinUI 3 配置与守护主程序（`WinControlBar.exe`）以及轻量化原生 COM TAP 动态库（`WinControlBar.Hook.dll`）。

1. **基于官方 XAML Diagnostics 的运行时接入（`InitializeXamlDiagnosticsEx`）**
   - 主程序定位当前控制中心宿主进程（21H2-23H2 为 `ShellExperienceHost.exe`），调用微软公开的 `InitializeXamlDiagnosticsEx` 接口加载 `WinControlBar.Hook.dll`，以 `IObjectWithSite` + `IVisualTreeServiceCallback2` 的方式监听并操作实时视觉树。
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

### 编译环境

- Windows 11 SDK（`10.0.26100.0` 及以上）+ MSVC Build Tools（`x64` / `ARM64` C++20 工具链）
- .NET 10 SDK（`net10.0-windows10.0.22621.0`）
- Inno Setup 6（可选，用于制作安装包）

```bat
build.bat x64
build.bat arm64
```
