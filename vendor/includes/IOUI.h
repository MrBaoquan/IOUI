/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2018-506 10:44
 *  Email: mrma617@gmail.com
 */

#pragma once

#include <stdint.h>
#include "IOUIPlatform.h"

typedef uint8_t uint8;
typedef uint8_t BYTE;

static constexpr uint32_t IOUI_ABI_VERSION = 2;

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
    /** Required: process-wide plugin capability initialization. */
    IOUI_API DeviceInfo *IOUI_CALL Initialize();

    /** Optional: set host runtime root before Initialize/OpenDevice.
     * Runtime root contains Config/, Logs/, and ExternalLibraries/.
     */
    IOUI_API int IOUI_CALL SetPluginRuntimeRoot(const char *runtimeRoot);

    /** Required: open one configured device instance.
     * 打开 External 设备
     * @param deviceIndex : 设备索引
     * @return 成功返回1 否则返回 0
     */
    IOUI_API int IOUI_CALL OpenDevice(uint8 deviceIndex);

    /** Required: close and release one configured device instance.
     * 关闭 External 设备
     * @param deviceIndex : 设备索引
     * @return 成功返回1 否则返回 0
     */
    IOUI_API int IOUI_CALL CloseDevice(uint8 deviceIndex);

    /** Required: apply External device output state.
     * 设置 External 设备输出状态
     * @param deviceIndex : 设备索引
     * @param InDOStatus : 输入开关量状态 BYTE[32]
     * @return 成功返回1 否则返回 0
     */
    IOUI_API int IOUI_CALL SetDeviceDO(uint8 deviceIndex, short *InDOStatus);

    /** Optional (V2): apply output state as float, in engineering units (deg / mm / %).
     *  高精度 DO 写入: 值是工程量本身, 不再经 short 量化 (v1 为 1 单位量化)。
     *  宿主用 PDLLGetSymbol("SetDeviceDOF") 探测; 未导出的插件自动回落到 SetDeviceDO。
     * @param InDOStatus : float[kDoCount]
     * @return 成功返回1 否则返回 0
     */
    IOUI_API int IOUI_CALL SetDeviceDOF(uint8 deviceIndex, float *InDOStatus);

    /** Required: read External device output state.
     * 获取 External 设备输出状态
     * @param deviceIndex : 设备索引
     * @param InDOStatus : 输出开关量状态 BYTE[32]
     * @return 成功返回1 否则返回 0
     */
    IOUI_API int IOUI_CALL GetDeviceDO(uint8 deviceIndex, short *OutDOStatus);

    /** Optional (V2): read output state as float, in engineering units.
     *  与 SetDeviceDOF 配对, 让宿主读回路径也无精度损失。
     * @return 成功返回1 否则返回 0
     */
    IOUI_API int IOUI_CALL GetDeviceDOF(uint8 deviceIndex, float *OutDOStatus);

    /** Required: read External device digital input state.
     * 获取 External 设备输入状态
     * @param deviceIndex : 设备索引
     * @param InDOStatus : 输入开关量状态 BYTE[32]
     * @return 成功返回1 否则返回 0
     */
    IOUI_API int IOUI_CALL GetDeviceDI(uint8 deviceIndex, BYTE *OutDIStatus);

    /** Required: read legacy 16-bit analog input state.
     * 获取 External 设备模拟量输入状态
     * @param deviceIndex : 设备索引
     * @param OutADStatus : 输出模拟量状态 int32_t[255] 支持更大范围的数据
     * @return 成功返回1 否则返回 0
     */
    IOUI_API int IOUI_CALL GetDeviceAD(uint8 deviceIndex, short *OutADStatus);
    /** Optional: read 32-bit analog input state when exported by the plugin. */
    IOUI_API int IOUI_CALL GetDeviceAD_INT(uint8 deviceIndex, int32_t *OutADStatus);

    /** Required: host frame/stream input entry. Plugins that do not consume streaming data should return 0.
     * 刷新 External 设备数据流
     * @param deviceIndex : 设备索引
     * @param Data:  传输的流数据
     * @param Size: 流数据大小
     * @return 成功返回>0 否则返回 <=0
     */
    IOUI_API int IOUI_CALL RefreshStreamingData(uint8 deviceIndex, BYTE *Data, unsigned int Size);

    /** Optional: host-to-plugin channel write entry. Plugins without channel support should omit or return 0.
     * 通用插件通道 - 宿主→插件 下行写入
     * @param deviceIndex : 设备索引
     * @param channelName : 通道名称 (插件自定义, 如 "netio.event.out", "netio.ws.out")
     * @param data : 字节缓冲区
     * @param size : 字节数
     * @return 成功返回 1 失败返回 0
     */
    IOUI_API int IOUI_CALL WritePluginChannel(uint8 deviceIndex, const char *channelName, const BYTE *data, unsigned int size);

    /** Optional: plugin-to-host channel dispatcher callback signature.
     * 通用插件通道派发器回调签名
     * 插件收到上行数据时调用此函数通知宿主
     */
    typedef void(IOUI_CALL *PluginChannelDispatcher)(uint8 deviceIndex, const char *channelName, const BYTE *data, unsigned int size, void *userData);

    /** Optional: register plugin-to-host channel dispatcher.
     * 注册通用插件通道的上行派发器
     * @param deviceIndex : 设备索引
     * @param dispatcher : 宿主提供的派发回调函数指针 (签名: PluginChannelDispatcher)
     * @param userData : 宿主保留值, 将原样传回 dispatcher
     * @return 成功返回 1 失败返回 0
     */
    IOUI_API int IOUI_CALL SetPluginChannelDispatcher(uint8 deviceIndex, PluginChannelDispatcher dispatcher, void *userData);
};