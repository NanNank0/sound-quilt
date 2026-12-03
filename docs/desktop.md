# SoundQuilt 桌面版

## 下载和启动

1. 打开 [GitHub Releases](https://github.com/NanNank0/sound-quilt/releases)，进入要下载的版本并展开 **Assets**
2. 下载名为 `SoundQuilt-<版本>-win64.zip` 的 Windows x64 程序包
3. 解压整个 ZIP，运行 `bin/soundquilt_desktop.exe`，保留 `bin` 和同级的 `plugins` 目录

如果系统提示缺少 MSVC 运行库，安装 [Microsoft Visual C++ Redistributable x64](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist)，再启动应用

## 使用桌面版

1. 导入 WAV、MP3 或 M4A。轨道表显示长度、质量均分和异常段数
2. 重叠录音可用「自动对齐」。也可双击轨道起点填写相对秒数，负数表示早于零点
3. 已知录音先后顺序时，可用 ↑ 和 ↓ 调整列表顺序，再使用「按顺序接续」。识别到上一轨末尾和下一轨开头重复时只保留一份，匹配不足时直接接续。将鼠标停在录音名上可查看成品保留的范围
4. 所有轨道都定位后，生成拼接、试听，再导出 WAV 或 TSV 时间表。时间表从成品起点计时，缺失区间对应静音
5. 导出的 WAV 使用 16 位 PCM。输出文件名需要是新名字

## 从源码构建和打包

在 Windows 的 Visual Studio 开发者终端构建并打包。Qt 需要 Widgets、Concurrent、Multimedia 和 Test，示例路径可改为你的 MSVC Qt 安装位置。

```powershell
cmake -S . -B out/desktop -G "Visual Studio 17 2022" -A x64 -DSOUNDQUILT_BUILD_GUI=ON -DCMAKE_PREFIX_PATH=C:/Qt/6.11.1/msvc2022_64
cmake --build out/desktop --config Release
ctest --test-dir out/desktop -C Release --output-on-failure
cpack --config out/desktop/CPackConfig.cmake -C Release -B out/packages
```

默认构建 CLI。桌面版的 MP3 和 M4A 支持来自 Qt Multimedia 的 FFmpeg 后端。Windows 打包使用 Qt 部署脚本收集共享库和插件。

## 第三方库

桌面程序动态链接 Qt。Qt 和随 Multimedia 部署的 FFmpeg 库各自适用其许可，SoundQuilt 自身使用 MIT 许可。参见 [Qt 许可](https://doc.qt.io/qt-6/licensing.html)、[Qt 6.11.1 源码](https://download.qt.io/official_releases/qt/6.11/6.11.1/submodules/)和 [Qt Multimedia 的 FFmpeg 构建说明](https://doc.qt.io/qt-6.11/qtmultimedia-building-ffmpeg.html)。

安装包的文档目录含第三方许可文本和归属信息。Qt 6.11.1 的发行版配套 [FFmpeg 7.1.3 源码](https://github.com/FFmpeg/FFmpeg/tree/n7.1.3)。
