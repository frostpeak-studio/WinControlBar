# WinControlBar

独立的 Windows 11 控制中心（快速设置）自定义工具：**WinUI 3 设置面板 + 官方 XAML Diagnostics TAP 引擎**，不依赖 Windhawk，不破坏原生 Wi-Fi/蓝牙二级菜单与触控手势，开箱即用。

## 主要功能

- **主页拖拽排序**：在 WinUI 3 主页实时预览网格中直接拖拽原生卡片与自定义按钮混排，实时同步到 `Win+A` 控制中心（已禁用控制中心内拖拽，杜绝冲突与闪退）。
- **无损隐藏与 1–5 行限制**：按 `AutomationId` 过滤 `ItemsSource`，自动收拢空洞、可选隐藏分页器、限制一屏显示 1–5 行。
- **自定义快捷按钮**：支持卡片区与底部栏（底部栏最多 3 个），支持内置动作（截屏、锁屏、熄屏、任务管理器等）、URI、程序或命令行，并支持 **「收起控制中心后再执行」**。
- **手动亮度条控制方式**：`关闭` / `DDC/CI 高级` / `DDC/CI VCP 0x10` / `驱动 Gamma` / `软件半透明遮罩`，附只读支持检测。
- **顶栏防抖**：兼容 MyDockFinder 等占用顶部 `WorkArea` 的工具，保持控制中心稳定无抖动。
- **像素级原生视觉**：自定义卡片匹配 Win11 暗色卡片填充色与纵向渐变描边。

## 多架构编译与独立打包（x64 / ARM64）

- **x64**：
  ```bat
  build.bat x64
  ISCC.exe installer\WinControlBar-x64.iss
  ```
  产物：`publish\WinControlBar-Setup-1.0.0-x64.exe`

- **ARM64**（需在管理员终端安装 VS Build Tools ARM64 组件 `Microsoft.VisualStudio.Component.VC.Tools.ARM64`）：
  ```bat
  build.bat arm64
  ISCC.exe installer\WinControlBar-arm64.iss
  ```
  产物：`publish\WinControlBar-Setup-1.0.0-arm64.exe`
