# Sound_Quilt

Stitch scattered phone recordings into one complete take — align, detect dropouts, patch from other takes 

把几份各有问题的现场录音，拼成一份尽可能完整、清楚的录音

## 项目结构说明

apps 主要负责核心的整合，包括了程序入口，负责接收参数和显示结果（这里还没有写Qt，最后包装的时候再写，反正只是个前端页面）

include 是给其他代码用的头文件，基本上就是告诉你有什么能调用的接口，要补充代码的结构就是include 里面放一个 hpp， 然后在 src 里面放一个 cpp 就行了

src 是核心逻辑的实现，主要的代码就在这里面

test 是验证代码的示例，不要随便上传示例到里面，这里不应该被公开
