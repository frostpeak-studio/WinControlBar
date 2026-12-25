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
