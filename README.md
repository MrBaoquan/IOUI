# IOUI

Plugins of IOToolkit

## 文档

- 通用设备接入约定: [IOUI通用设备接入约定.md](IOUI通用设备接入约定.md)
- MediaPipe 插件接入样例: [MediaPipe插件接入样例.md](MediaPipe插件接入样例.md)
- MediaPipe 最小 C++ 骨架: [MediaPipe插件最小C++骨架.md](MediaPipe插件最小C++骨架.md)
- NETIO Channel 对接指南: [Config/NETIO/NETIO_Channel对接指南.md](Config/NETIO/NETIO_Channel对接指南.md)
- MP-KML 科美伦平台接入说明: [MP-KML/docs/MP-KML-Protocol.md](MP-KML/docs/MP-KML-Protocol.md)

## 通用代码沉淀

- `vendor/includes/IOUIChannelHelper.hpp`: 通用 PluginChannel helper，提供保留 channel 常量、dispatcher 绑定、文本 payload 上行封装，以及 `_event` / `_rpc.res` 薄信封 helper。
- `IOUI/Source/Private/IOUI.cpp`: 空模板已默认带 `WritePluginChannel / SetPluginChannelDispatcher` 最小实现，可直接在此基础上继续扩展 `_event` 和 `_rpc.req/_rpc.res`。

# IOToolkit 插件开发

1.  克隆本项目到本地
2.  打开本项目，添加新建项目 NewIODev
3.  添加项目平台配置项, 选择Props文件夹下[配置项](https://github.com/MrBaoquan/IOUI/tree/master/Props "默认配置项")文件
4.  拷贝[IOUI](https://github.com/MrBaoquan/IOUI/tree/master/IOUI)下Source文件夹到 NewIODev 根目录下
5.  编写[IOUI.cpp](https://github.com/MrBaoquan/IOUI/blob/master/IOUI/Source/Private/IOUI.cpp)相应的函数实现
6.  编写[release.cmd](https://github.com/MrBaoquan/IOUI/blob/master/IOUI/Source/release.cmd) dos命令用于 将IOUI-[*].dll 复制到IOToolkit 目录下
7.  构建项目得到 IOUI-Win[36][24]-NewIODev.dll 文件，拷贝至IOToolkit插件位置即可
8.  使用
    `<Device Name="NewIODev" Type="External" DllName="NewIODev" Index="0"></Device>`
