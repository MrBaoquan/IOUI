/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
*  Author: MrBaoquan
*  CreateTime: 2018-506 10:44
*  Email: mrma617@gmail.com
*/

#pragma once

#include <stdint.h>  // 添加此行，定义 int32_t 等标准整数类型

#ifdef IOUI_EXPORTS
#define IOUI_API __declspec(dllexport)
#else
#define IOUI_API __declspec(dllimport)
#endif

typedef unsigned __int8 uint8;
typedef unsigned   char BYTE;

struct IOUI_API DeviceInfo
{
    /** 输入通道数量 */
    BYTE InputCount = 16;
    /** 输出通道数量 */
    BYTE OutputCount = 16;
    /** 模拟量通道数量 */
    BYTE AxisCount = 16;
};

extern "C"
{
    IOUI_API DeviceInfo* __stdcall Initialize();

    /**
    * 打开 External 设备
    * @param deviceIndex : 设备索引
    * @return 成功返回1 否则返回 0
    */
    IOUI_API int __stdcall OpenDevice(uint8 deviceIndex);

    /**
    * 关闭 External 设备
    * @param deviceIndex : 设备索引
    * @return 成功返回1 否则返回 0
    */
    IOUI_API int __stdcall CloseDevice(uint8 deviceIndex);

    /**
    * 设置 External 设备输出状态
    * @param deviceIndex : 设备索引
    * @param InDOStatus : 输入开关量状态 BYTE[32]
    * @return 成功返回1 否则返回 0
    */
    IOUI_API int __stdcall SetDeviceDO(uint8 deviceIndex, short*  InDOStatus);

    /**
    * 获取 External 设备输出状态
    * @param deviceIndex : 设备索引
    * @param InDOStatus : 输出开关量状态 BYTE[32]
    * @return 成功返回1 否则返回 0
    */
    IOUI_API int __stdcall GetDeviceDO(uint8 deviceIndex, short* OutDOStatus);

    /**
    * 获取 External 设备输入状态
    * @param deviceIndex : 设备索引
    * @param InDOStatus : 输入开关量状态 BYTE[32]
    * @return 成功返回1 否则返回 0
    */
    IOUI_API int __stdcall GetDeviceDI(uint8 deviceIndex, BYTE* OutDIStatus);

    /**
    * 获取 External 设备模拟量输入状态
    * @param deviceIndex : 设备索引
    * @param OutADStatus : 输出模拟量状态 int32_t[255] 支持更大范围的数据
    * @return 成功返回1 否则返回 0
    */
    IOUI_API int __stdcall GetDeviceAD(uint8 deviceIndex, short* OutADStatus);
    // 新版
    IOUI_API int __stdcall GetDeviceAD_INT(uint8 deviceIndex, int32_t* OutADStatus);

    /**
    * 刷新 External 设备数据流
    * @param deviceIndex : 设备索引
    * @param Data:  传输的流数据
    * @param Size: 流数据大小
    * @return 成功返回>0 否则返回 <=0
    */
    IOUI_API int __stdcall RefreshStreamingData(uint8 deviceIndex, BYTE* Data, unsigned int Size);

    /**
    * 通用插件通道 - 宿主→插件 下行写入
    * @param deviceIndex : 设备索引
    * @param channelName : 通道名称 (插件自定义, 如 "netio.event.out", "netio.ws.out")
    * @param data : 字节缓冲区
    * @param size : 字节数
    * @return 成功返回 1 失败返回 0
    */
    IOUI_API int __stdcall WritePluginChannel(uint8 deviceIndex, const char* channelName, const BYTE* data, unsigned int size);

    /**
    * 通用插件通道派发器回调签名
    * 插件收到上行数据时调用此函数通知宿主
    */
    typedef void(__stdcall *PluginChannelDispatcher)(uint8 deviceIndex, const char* channelName, const BYTE* data, unsigned int size, void* userData);

    /**
    * 注册通用插件通道的上行派发器
    * @param deviceIndex : 设备索引
    * @param dispatcher : 宿主提供的派发回调函数指针 (签名: PluginChannelDispatcher)
    * @param userData : 宿主保留值, 将原样传回 dispatcher
    * @return 成功返回 1 失败返回 0
    */
    IOUI_API int __stdcall SetPluginChannelDispatcher(uint8 deviceIndex, void* dispatcher, void* userData);

};