# localization/ — 简体中文汉化词表

本目录是 v3.1.0 下游汉化所用的译文词表与生成脚本，供复核与后续维护。

| 文件 | 内容 |
|---|---|
| `zh_html.py` | 启动器 `data/launcher/main.html` 可见文本 / `title` / `placeholder` / `aria-label` 的中文映射 |
| `zh_js.py` | 启动器 `main.js` 界面文案字面量的中文映射（含富文本片段替换） |
| `build_zh_cpp.py` → `zh_cpp.json` | 主程序 C++ 源码中界面文案（状态提示、诊断、更新器、弹窗、错误帮助、工坊等）的中文映射：`by_index` 为整段字面量，`by_value` 为短片段 |

应用方式（开发者在本地完成，未随仓库附带脚本）：

1. 启动器：按 `zh_html.py` / `zh_js.py` 的键（解码后的原文）精确替换 `data/launcher/main.html` 的文本节点与属性、`main.js` 中的字符串字面量。
   - `zh_js` 中需要把状态判定关键字同步改成中文（`Done→完成`、`Error→错误`、`Canceled/取消`、`Already installed→已安装`、`Error:→错误：` 等），与汉化后的 C++ 状态消息配套。
2. 主程序：以 `zh_cpp.json` 的 `by_index` / `by_value` 替换 `src/client/**` 对应文件里的相邻字面量（UTF-8 字节写成八进制转义，避免源码字符集差异）。
3. 中文显示适配（已在源码中）：
   - `imgui_overlay.cpp`：首次初始化时用 `AddFontFromFileTTF` 加载系统中文字体（`msyh.ttc` → `simhei.ttf` → `simsun.ttc`，`GetGlyphRangesChineseFull`）。
   - `progress_ui`：文本经 `to_acp()` 转成系统 ANSI 代码页渲染，字体改为 `Microsoft YaHei UI`。
   - `MessageBoxA` 统一改为 `MessageBoxW`（`utils::string::utf8_to_wide` 或宽字面量）。

> 汉化范围仅界面文案与字体渲染，不改任何游戏功能逻辑。协议：GPL-3.0（同上游）。

## installer/ — 一键安装脚本（随 Release 压缩包分发）

| 文件 | 内容 |
|---|---|
| `一键安装.cmd` | 双击入口（纯 ASCII）：调用系统 PowerShell 执行同目录 `install.ps1` |
| `install.ps1` | UTF-8 BOM 脚本：自动定位游戏目录 → 复制 `boiii.exe` 与 `launcher/main.html`、`main.js` → 原版备份为 `*.en.bak` → 合并写入 `boiii_players\properties.json` 关闭 `autoUpdate` → 自检 |

使用前提：解压后应与 `boiii.exe`、`launcher\` 位于同一目录（即 Release 压缩包的结构）。
脚本可重复运行；若对方机器尚未下载过启动器数据，会提示先启动一次 `boiii.exe` 再运行。
