/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2018-5-16 10:44
 *  Email: mrma617@gmail.com
 */
#pragma once
#include <stdlib.h>
#include "IOUI.h"
#include "ChairDevManager.h"
#include "Paths.hpp"

namespace dh = DevelopHelper;

DeviceInfo devInfo;
IOUI_API DeviceInfo* IOUI_CALL Initialize()
{
	devInfo.InputCount = 32;
	devInfo.OutputCount = 32;
	devInfo.AxisCount = 0;
    return &devInfo;
}

IOUI_API int IOUI_CALL SetPluginRuntimeRoot(const char* runtimeRoot)
{
	if (!runtimeRoot || runtimeRoot[0] == '\0') return 0;
	dh::Paths::Instance().SetRuntimeRoot(runtimeRoot);
	return 1;
}

IOUI_API int IOUI_CALL OpenDevice(uint8 deviceIndex)
{
	int _retCode = ChairDevManager::Instance().InitDevice((int)deviceIndex);
	ChairDevManager::Instance().Reset();
	return _retCode;
}

IOUI_API int IOUI_CALL CloseDevice(uint8 deviceIndex)
{
	ChairDevManager::Instance().Reset();
	ChairDevManager::Instance().Exit();
    return 1;
}

IOUI_API int IOUI_CALL SetDeviceDO(uint8 deviceIndex, short* InDOStatus)
{
	static short defaultTime = -1;
	if (InDOStatus[0] != 0) {
		ChairDevManager::Instance().Speed(InDOStatus[0]);
	}
	
	ChairDevManager::Instance().Pitch(InDOStatus[1]);
	ChairDevManager::Instance().Yaw(InDOStatus[2]);
	ChairDevManager::Instance().Roll(InDOStatus[3]);

	ChairDevManager::Instance().X(InDOStatus[4]);
	ChairDevManager::Instance().Y(InDOStatus[5]);
	ChairDevManager::Instance().Z(InDOStatus[6]);

	ChairDevManager::Instance().Angle(InDOStatus[6]);

	ChairDevManager::Instance().DoAction();
    return 1;
}

IOUI_API int IOUI_CALL GetDeviceDO(uint8 deviceIndex, short* OutDOStatus)
{
    return 0;
}

IOUI_API int IOUI_CALL GetDeviceDI(uint8 deviceIndex, BYTE* OutDIStatus)
{
    return 0;
}

IOUI_API int IOUI_CALL GetDeviceAD(uint8 deviceIndex, short* OutADStatus)
{
    return 0;
}

IOUI_API int IOUI_CALL RefreshStreamingData(uint8 deviceIndex, BYTE* Data, unsigned int Size) {
	return 0;
}
