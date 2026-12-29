# Chromi · Standalone 1.7.1 + AU 1.7.2

本包仅更新 AU。独立版保留 1.7.1（构建 506）。AU 1.7.2 修复宿主重置后第一条 MIDI CC 可能丢失的问题，保留原有音频算法、AU 标识和预设格式。

Chicken Chukka 出品的 Mac 多效果器。可以直接接声卡演奏，也可以在 Ableton Live 等宿主中使用 AU。四个效果模块可拖动换序，两个版本共用 PC 0–127 全局预设。

**[下载 Mac 完整分享包](https://github.com/Huangjunhaoo/chromi-mac/releases/download/v1.7.2/Chromi-1.7.2-Mac.zip)** · [SHA-256 校验文件](https://github.com/Huangjunhaoo/chromi-mac/releases/download/v1.7.2/Chromi-1.7.2-Mac.sha256) · [发布说明](https://github.com/Huangjunhaoo/chromi-mac/releases/tag/v1.7.2) · [源码构建](Source/BUILD.md)

适用于 Apple 芯片 Mac，系统要求 macOS 13 或更高版本。分享包包含独立版、AU、中文安装说明、安装器和源码。

## 安装

1. 退出 Chromi 和音频宿主，完整解压 `Chromi-1.7.2-Mac.zip`。
2. 双击 `Install.command` 安装两者。安装器会先校验文件，备份需要替换的旧版，跳过已安装且校验一致的版本。已安装相同构建的独立版会自动跳过。
3. 从当前用户的「应用程序」打开 Chromi。使用 AU 时重新打开宿主，必要时重新扫描插件，在 Chicken Chukka 下找到 Chromi。

如只安装其中一个，可在访达按 ⇧⌘G，前往对应目录并复制文件。手动替换前请备份原版。

| 文件 | 当前用户安装目录 |
| --- | --- |
| `Chromi.app` | `~/Applications/` |
| `Chromi.component` | `~/Library/Audio/Plug-Ins/Components/` |

本版使用本地签名，未经 Apple 公证。若 macOS 阻止运行，请先确认下载来源，并对照发布页核验压缩包的 SHA-256。

## 独立版

![Chromi 独立版](Standalone.png)

选择同时支持输入和立体声输出的声卡，再选输入、输出通道。吉他单路输入选 Mono。先调低监听音量，确认声卡的直通监听已关闭，再点「开始监听」并允许麦克风访问。Esc 停止监听。使用 MIDI 时，在开始监听前打开 MIDI 菜单，启用 Chromi 接收端并选择通道。

## Audio Unit

![Chromi AU](Chromi.png)

在 Live 中，将 MIDI 轨的 MIDI To 指向插有 Chromi 的音轨，再选择 Chromi 实例。MIDI CH 选全部或与发送通道一致。若片段的 Program 从 1 开始，Program 1 对应 PC 0，Program 128 对应 PC 127。也可用宿主的 MIDI Map 控制旋钮。SYNC 亮起时跟随宿主速度。

## 共用全局预设

点「保存…」选择「保存当前」或「另存为…」。点预设名可载入或改名。选空位只指定保存位置，当前音色保持不变。

同一台 Mac 上，同一用户的独立版和所有 AU 工程共用一份预设库。例如在独立版把音色存到 PC 11，等列表更新后，就能在 AU 里发 PC 11 调出。另一端保存或改名时，正在演奏的音色保持原样，再次调用才会加载更新。

首次保存后，换电脑时请单独备份并复制 `~/Library/Application Support/Chicken Chukka/Chromi/Programs.ccbk`。全局库不会随 Live 工程一起传输。独立版会尝试将旧库中尚未占用的编号导入全局库，原文件会保留。旧 AU 工程中的音色可通过「保存当前」加入全局库。同号时优先调用全局音色，要保留旧工程音色，可先从「旧工程音色」中载入，再另存到空位。

## 备份与卸载

需要替换的旧版备份位于 `~/Library/Application Support/Chicken Chukka/Plugin Backups/`。恢复时先退出应用和宿主，将备份中的文件移除末尾的 `.backup` 后放回对应安装目录。卸载时只移走需要卸载的应用或插件，保留预设库。
