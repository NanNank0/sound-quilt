# Sound_Quilt

Stitch scattered phone recordings into one complete take — align, detect dropouts, patch from other takes 

把几份各有问题的现场录音，拼成一份尽可能完整、清楚的录音

[桌面版使用和打包指南](docs/desktop.md)

## 项目结构说明

`apps` 放程序入口，包括处理参数和显示结果的命令行版，以及提供波形预览和导出的 Qt 桌面版

include 是给其他代码用的头文件，基本上就是告诉你有什么能调用的接口，要补充代码的结构就是include 里面放一个 hpp， 然后在 src 里面放一个 cpp 就行了

src 是核心逻辑的实现，主要的代码就在这里面

`tests` 放验证代码的自动化测试，真实录音放在本地的 `tests/true_test`，不要提交到 GitHub
