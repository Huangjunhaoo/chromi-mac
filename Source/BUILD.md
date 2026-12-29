# Chromi 1.7.2 构建说明

本包仅更新 AU。独立版保留 1.7.1（构建 506）。AU 1.7.2 修复宿主重置后第一条 MIDI CC 可能丢失的问题，保留原有音频算法、AU 标识和预设格式。

适用于搭载 Apple 芯片的 Mac，最低系统版本为 macOS 13。安装支持 C++20 的 Xcode 命令行工具后，可离线构建。以下命令都从本文件所在的 `Source` 目录执行。

## 构建独立版和 AU

```zsh
zsh App/Standalone/build.sh
zsh AU/build.sh
```

独立版生成在 `App/Standalone/Chromi.app`，AU 生成在 `AU/Chromi.component`。两个脚本均使用本机临时签名。脚本只构建，遇到同名目标会停止，不会自动安装或改动预设。

重新构建时，可指定尚未使用的绝对路径。

```zsh
zsh App/Standalone/build.sh "$PWD/Chromi-new.app"
zsh AU/build.sh "$PWD/Chromi-new.component"
```

## 目录结构

- `App/Standalone/` 包含独立版入口、面板、设备管理、图标和音频处理代码。`App/AU/` 包含独立版读写全局预设所需的三个头文件。
- `AU/` 和顶层的 `Standalone/` 保留了 AU 原有的目录结构。AU 依赖顶层的 `Standalone/` 内的处理代码和界面定义。
- 两套构建使用各自的 `rack.hpp` 和 `Face.inc`。请保留它们的相对位置。两端运行时共用当前用户的 `~/Library/Application Support/Chicken Chukka/Chromi/Programs.ccbk`。

## 可选验证

使用默认输出位置构建后，可以执行以下命令核对签名，再运行独立版的离线面板测试和 AU 的宿主及全局预设测试。

```zsh
codesign --verify --deep --strict App/Standalone/Chromi.app
codesign --verify --deep --strict AU/Chromi.component
panel_dir="$(mktemp -d)"
App/Standalone/Chromi.app/Contents/MacOS/Chromi --panel-test "$panel_dir"
zsh AU/tests/run_host.sh "$PWD/AU/Chromi.component"
zsh AU/tests/run_global.sh "$PWD/AU/Chromi.component"
```

独立版面板测试将截图写入 `$panel_dir`，无需启动声卡监听。AU 的两个测试脚本均使用临时用户目录。

## 第三方代码

AU 使用随源码提供的 AudioUnitSDK。许可和修改记录见 [LICENSE.txt](AU/vendor/AudioUnitSDK/LICENSE.txt) 与 [JUCE CHANGES.txt](AU/vendor/AudioUnitSDK/JUCE%20CHANGES.txt)。
