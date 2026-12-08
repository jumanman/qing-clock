# 轻-Clock（qing-clock）

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Windows%2010%2B-blue.svg)](#环境要求)
[![Language](https://img.shields.io/badge/Language-C%2B%2B17-blue.svg)](#构建)

一个用 C++ 编写的 Windows 桌面悬浮窗时钟，在桌面最上层显示当前时间，**精确到毫秒**。

单文件实现，不依赖任何第三方库，仅使用系统自带的 Win32 API 与 GDI+。

![效果示意](docs/screenshot.png)

## 功能

- **毫秒级时间显示**：格式为 `时:分:秒.毫秒`，默认约 100 帧/秒刷新，毫秒为真实精度而非系统时钟节拍取整；可关闭毫秒只显示到秒
- **无边框半透明窗口**：圆角背景，GDI+ 抗锯齿文字，桌面内容可透出，边缘无黑边
- **托盘图标**：常驻系统托盘，悬停显示当前时间，左键切换悬浮窗显示，右键打开完整的设置菜单
- **位置记忆**：左键拖动移动，退出后位置自动保存
- **设置菜单**：日期、星期、毫秒、12/24 小时制、字号、背景透明度、总在最前、开机自启
- **锁定模式**：鼠标穿透到下层窗口，配合全局热键 `Ctrl+Alt+T` 随时切换
- **多显示器适配**：per-monitor v2 DPI 感知，高缩放比例下文字依然清晰，可拖到任意显示器

## 环境要求

| 项目 | 要求 |
| --- | --- |
| 操作系统 | Windows 10 及以上 |
| 编译器 | Visual Studio 2022（含「使用 C++ 的桌面开发」工作负载） |
| C++ 标准 | C++17 |
| 第三方依赖 | 无 |

开发验证环境：MSVC 14.44.35207、Windows SDK 10.0.26100.0、Windows 内部版本 10.0.26200。

程序使用了 `GetSystemTimePreciseAsFileTime` 与 per-monitor v2 DPI 感知接口，
这两者在 Windows 10 之前的系统上不可用，因此不支持 Windows 7/8。

## 下载

前往 [Releases](../../releases) 下载预编译版本，无需自行构建：

| 文件 | 适用系统 |
| --- | --- |
| `LightClock-*-win-x64.zip` | 64 位 Windows（绝大多数情况选这个） |
| `LightClock-*-win-x86.zip` | 32 位 Windows |

解压后双击 `LightClock.exe` 即可运行。压缩包内只包含可执行文件与 LICENSE。

## 构建

在仓库根目录执行：

```bat
build.bat
```

产物输出到：

```
build\LightClock.exe
```

## 打包发布

如需自行生成多架构发布包：

```bat
package.bat
```

输出到：

```
dist\LightClock-1.0.0-win-x64.zip
dist\LightClock-1.0.0-win-x86.zip
```

## 使用

双击 `build\LightClock.exe` 运行。

| 操作 | 效果 |
| --- | --- |
| 左键拖动悬浮窗 | 移动位置 |
| 右键单击悬浮窗 | 打开设置菜单 |
| 左键单击托盘图标 | 显示/隐藏悬浮窗 |
| 右键单击托盘图标 | 打开设置菜单 |
| `Ctrl+Alt+T` | 切换锁定（鼠标穿透） |

托盘图标是程序的常驻入口。悬浮窗隐藏后，仍可通过托盘图标找回。
鼠标悬停在托盘图标上会显示当前时间与日期。

右键悬浮窗或托盘图标都会打开同一份设置菜单，托盘入口在锁定状态下同样可用，
无需先解锁。

设置菜单各项：

- **显示日期 / 显示星期 / 显示毫秒 / 24 小时制**：切换显示内容与时间格式。
  关闭毫秒后只显示到秒，窗口会相应变窄
- **字号**：18 / 22 / 26 / 32 / 40 / 52 六档
- **背景透明度**：不透明 / 90% / 75% / 60% / 45% / 25% 六档
- **总在最前**：是否保持在其他窗口之上
- **锁定（鼠标穿透）**：锁定后鼠标事件穿透到下层窗口，需用热键或托盘菜单解锁。
  若热键被其他程序占用，程序会拒绝进入锁定状态并给出提示，避免窗口被锁死后无法操作
- **开机自动启动**：写入当前用户的启动项
- **恢复默认位置**：把窗口移回光标所在显示器的右上角
- **退出**：关闭程序

## 配置

所有设置保存在 **exe 同目录下的 `settings.ini`**，纯文本，可直接查看和编辑：

```ini
[Settings]
hasPos=1
posX=1603
posY=48
showDate=1
showWeek=1
showMs=1
hour24=1
fontPx=26
bgAlpha=180
topmost=1
locked=0
```

| 键 | 含义 |
| --- | --- |
| `hasPos` | 是否已记录窗口位置 |
| `posX` / `posY` | 窗口左上角坐标 |
| `showDate` / `showWeek` | 是否显示日期 / 星期 |
| `showMs` | 是否显示毫秒 |
| `hour24` | 是否 24 小时制 |
| `fontPx` | 时间字号（逻辑像素） |
| `bgAlpha` | 背景不透明度，0-255 |
| `topmost` | 是否总在最前 |
| `locked` | 是否处于锁定（鼠标穿透）状态 |

该文件只在首次改动设置时生成，删除它即可恢复全部默认值。

> **注意**：配置文件以 ANSI 编码写入。手工编辑时请勿另存为 UTF-8，
> 否则 `GetPrivateProfileStringW` 在中文路径下可能读取失败。

程序不使用注册表保存配置。唯一例外是「开机自动启动」，
因为 Windows 启动项只能通过注册表 Run 键实现，开启时写入、关闭时自动删除。
自启项的值名归入本项目自己的层级 `JMM\LightClock`：

```
HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run
    JMM\LightClock = "<程序完整路径>"
```

## 实现要点

- **真实毫秒精度**：用 `GetSystemTimePreciseAsFileTime` 取时间，再经 `FileTimeToSystemTime`
  与 `SystemTimeToTzSpecificLocalTime` 转成本地时间。这样得到的 `wMilliseconds` 是真实毫秒，
  而非 `GetLocalTime` 那种受 15.6ms 系统时钟节拍取整的值。
- **无黑边透明窗口**：使用 `WS_EX_LAYERED` 分层窗口配合 `UpdateLayeredWindow`，
  离屏画布为预乘 alpha 的 32 位 DIB，因此圆角与半透明边缘不会出现黑边或锯齿。
- **文字不抖动**：时间使用等宽字体 Consolas，并按固定模板串测量窗口宽度，
  毫秒数字跳动时整体宽度保持不变，避免文字左右晃动。
- **布局缓存**：只在影响尺寸的配置变化时重新测量，绘制阶段不做重复的文本测量。
- **脏检查与自适应刷新**：记录上一帧实际绘制的内容与位置，无变化时跳过整帧绘制。
  刷新频率随「显示毫秒」联动——显示毫秒时高频刷新保持平滑，关闭后降到低频，
  同时不再提高系统定时器精度，闲置时几乎不占 CPU。
- **按需定时器精度**：只在显示毫秒时调用 `timeBeginPeriod`，关闭后立即恢复，
  避免长期拉高整机定时器频率。
- **位置约束**：拖动和绘制前都会把窗口位置夹回可见工作区，避免窗口被拖到屏幕外后无法找回。

## 项目结构

```
qing-clock/
├── main.cpp                  程序全部源码（单文件）
├── version.rc                图标与版本资源定义
├── build.bat                 构建脚本（自动定位 MSVC）
├── package.bat               打包脚本（生成 x64 / x86 发布包）
├── release.bat               发布脚本（推送标签触发 CI 出包）
├── README.md                 项目说明
├── LICENSE                   MIT 许可证
├── CONTRIBUTING.md           贡献指南
├── .gitignore                Git 忽略规则
├── .gitattributes            行尾与编码规范
├── .github/
│   ├── workflows/
│   │   ├── build.yml         提交时编译验证
│   │   └── release.yml       打标签时自动发布
│   ├── ISSUE_TEMPLATE/       Issue 模板
│   └── PULL_REQUEST_TEMPLATE.md
├── assets/
│   ├── icon.svg              图标矢量设计源文件
│   └── icon.ico              应用图标（9 种尺寸，嵌入 exe）
├── docs/
│   └── screenshot.png        效果截图
└── tools/
    ├── capture_window.cpp    辅助工具：截取悬浮窗生成效果图
    └── make_icon.py          辅助工具：由 icon.svg 渲染生成 icon.ico
```

## 贡献

欢迎提交 Issue 和 Pull Request，请先阅读 [CONTRIBUTING.md](CONTRIBUTING.md)。

## 许可证

本项目采用 [MIT 许可证](LICENSE)。
