# Chromi AU

Chicken Chukka 出品的 Mac 多效果器。用四个可换序的效果模块塑造音色，再用 MIDI Program Change 在不同工程里调用。

[下载 1.7.1 Mac 分享包](https://github.com/Huangjunhaoo/chromi-mac/releases/download/v1.7.1/Chromi-AU-1.7.1-Mac.zip) · [发布说明与校验值](https://github.com/Huangjunhaoo/chromi-mac/releases/tag/v1.7.1) · [源码构建](Source/BUILD.md)

![Chromi 1.7.1 插件面板](Chromi.png)

## 安装

适用于 Apple 芯片 Mac，macOS 13 或更高版本。需要支持 Audio Units 的宿主。

1. 退出音频宿主，完整解压 Mac 分享包。
2. 双击 `Install.command`。安装器会校验组件、备份同名旧版并装到当前用户目录。也可以先备份原版，再手动将 `Chromi.component` 放入 `~/Library/Audio/Plug-Ins/Components/`。
3. 重新打开宿主，按需重新扫描 Audio Units。在 Chicken Chukka 下选择 Chromi。

本版本使用本地签名，未经 Apple 公证。下载后请先对照发布页的 SHA-256 校验值。若 macOS 阻止打开，请核实来源后按系统提示操作。

## 演奏与预设

拖动彩色标题栏可调整四个模块的顺序。上下拖动旋钮，按住 Shift 微调，双击复位。SYNC 亮起时跟随宿主速度，TRAILS 亮起时保留旁路尾音。点击左上角 Chromi 可查看帮助。

点「保存…」→「另存为…」，选择 PC 0–127 和名称。点预设名可载入或改名。选空位只指定保存位置，当前音色不变。「保存当前」会更新该编号，其他工程下次调用时使用新音色。正在演奏的音色不会随之改变。

在 Ableton Live 中，把 MIDI 轨的 MIDI To 指向插有 Chromi 的音轨，再选择对应插件实例。MIDI CH 选全部或匹配发送通道。若片段的 Program 从 1 开始，Program 1 对应 PC 0，Program 128 对应 PC 127。也可自动化 Program (PC) 参数，或使用宿主 MIDI Map 控制旋钮。

## 升级与备份

同一台 Mac 上同一用户的 AU 工程共享预设。首次保存时创建 `~/Library/Application Support/Chicken Chukka/Chromi/Programs.ccbk`。换电脑时请单独备份、复制这个文件。全局库不会随 Live 工程一起传输。

旧工程原有音色仍保留。标有「工程」的音色可用「保存当前」加入全局库。同一编号冲突时，PC 优先调用全局版本。要保留旧音色，可从「旧工程音色」载入，再另存到空位。

## 1.7.1

- 移除底部说明栏，默认面板为 1040 × 624 点。
- 修复宿主切换 Program 后关联参数刷新遗漏，改进重置时的 PC 处理。
- 修复宿主同步与 MIDI 时钟冲突，以及录制手势时切换采样率失败的问题。

本次仅发布 AU。分享包内含构建源码与依赖许可。AudioUnitSDK 的许可和修改记录见 [LICENSE.txt](Source/AU/vendor/AudioUnitSDK/LICENSE.txt) 及 [JUCE CHANGES.txt](Source/AU/vendor/AudioUnitSDK/JUCE%20CHANGES.txt)。
