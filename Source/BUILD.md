# Chromi AU 1.7.1 构建说明

适用于 Apple 芯片 Mac、macOS 13 或更高版本。请先安装支持 C++20 的 Xcode 命令行工具。源码已包含所需的 AudioUnitSDK 和共享处理代码。

## 构建

解压后在终端进入本文件所在的 `Source` 目录。直接用 zsh 运行脚本，解压后即使没有执行权限也能构建。

```zsh
zsh AU/build.sh
```

生成的 `AU/Chromi.component` 已在本机签名，脚本不会自动安装插件或覆盖已有文件。再次构建时可指定新的绝对路径。

```zsh
zsh AU/build.sh "$PWD/Chromi-new.component"
```

## 可选验证

首次构建后，可用以下命令分别检查 AU 和跨工程全局预设。脚本使用临时用户目录。

```zsh
zsh AU/tests/run_host.sh "$PWD/AU/Chromi.component"
zsh AU/tests/run_global.sh "$PWD/AU/Chromi.component"
```

`Standalone` 目录只含 AU 依赖的共享源码。第三方许可和修改记录见 `AU/vendor/AudioUnitSDK/LICENSE.txt` 与 `JUCE CHANGES.txt`。
