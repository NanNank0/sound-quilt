# SoundQuilt

Stitch scattered phone recordings into one complete take.

把几份现场录音对齐，分段挑选更清楚的录音，拼成一份 WAV。遇到没有录音覆盖的区间，成品会留出相应长度的静音。Qt 桌面版和命令行版共用一套 C++ 音频处理代码

## 决赛版

同录多轨在最高输入采样率下统一评分和渲染。时间表按输出帧换算为秒。选轨同分时比较极弱音总时长和轨道内容。过载评估检查满幅、连续平顶和高幅度处的样本聚集。

## 快速上手

### 桌面版

在 [GitHub Releases](https://github.com/NanNank0/sound-quilt/releases) 打开所需版本，在 **Assets** 里下载 Windows x64 的 `SoundQuilt-<版本>-win64.zip`。解压整个 ZIP 后运行 `bin/soundquilt_desktop.exe`

1. 导入 WAV、MP3 或 M4A 录音
2. 多台设备同时录到一段话时用「自动对齐」，也可以手动填写起点。想按列表顺序接续时选「按顺序接续」，能匹配的首尾重复只保留一份
3. 所有轨道定位后，点「生成拼接」，试听后导出 WAV 成品或 TSV 时间表

从源码构建 Qt 版、打包或处理启动问题，可以看[桌面版详细指南](docs/desktop.md)

### 命令行

命令行版支持查看 WAV 信息、对齐两份录音（`align`）、分析分段质量（`analyze`）、多轨拼接（`stitch`）和按顺序接续（`join`）。输入为 16 位 PCM WAV。用 Visual Studio 2022 开发者终端在仓库根目录运行下面这组命令，就能构建并试读仓库自带的测试音频。

```powershell
cmake -S . -B out/cli -G "Visual Studio 17 2022" -A x64
cmake --build out/cli --config Release
.\out\cli\apps\cli\Release\soundquilt.exe .\tests\fixtures\pcm16.wav
ctest --test-dir out/cli -C Release --output-on-failure
```

从命令提示符运行下列命令。输出 WAV 和 TSV 请选择未使用的路径，输入编号从 1 开始。

```bat
soundquilt.exe join --timeline-full joined.wav first.wav second.wav > joined.tsv
soundquilt.exe stitch --timeline-full mixed.wav near.wav far.wav > mixed.tsv
```

多台设备录到同一段话时用 `stitch`。只有已知文件起点一致时，才可用 `--max-offset 0` 固定搜索范围。按录音顺序拼成一句话时用 `join`，文件按命令行参数的先后排列。两种命令都可加 `--timeline-full` 查看主来源、原文件位置、增益和接缝过渡信息。省略该参数时只输出成品起止秒数及主来源序号。

## 项目结构

| 路径 | 放什么 |
| --- | --- |
| `apps/cli/` | 命令行入口，读取参数、调用核心功能并打印结果 |
| `apps/desktop/` | Qt 桌面入口、主窗口、录音导入和波形预览 |
| `include/soundquilt/` | 项目的公共头文件，定义其他代码可以调用的函数和数据结构 |
| `src/` | 核心实现，`src/audio/` 里是 WAV 读写、对齐、质量分析和拼接 |
| `tests/` | 自动化测试和测试用小样本，个人录音放本地 `tests/true_test/` |
| `docs/` | 详细文档，目前是桌面版的使用、构建和打包指南 |
| `packaging/licenses/` | 随安装包分发的 Qt 和 FFmpeg 许可文件 |
| `.github/workflows/` | GitHub Actions 构建、测试和打包流程 |
| `CMakeLists.txt` | 从仓库根目录构建时的入口 |

例如，想看拼接功能接收什么参数、返回什么结果，就看 `include/soundquilt/audio/audio_stitch.hpp`。想看具体怎么挑选片段和做交叉淡化，就看 `src/audio/audio_stitch.cpp`

## 如果觉得不赖的话，给本项目点个 ⭐ 叭 =￣ω￣=

## 许可证

SoundQuilt 使用 [MIT 许可证](LICENSE)。随桌面版分发的第三方库许可见[桌面版详细指南](docs/desktop.md#第三方库)
