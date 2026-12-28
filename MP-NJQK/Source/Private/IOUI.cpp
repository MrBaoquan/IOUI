/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2018-5-16 10:44
 *  Email: mrma617@gmail.com
 */
#pragma once
#include <array>
#include <cstring>
#include <stdlib.h>
#include "IOUI.h"
#include "ChairDevManager.h"
#include "Paths.hpp"

namespace dh = DevelopHelper;

namespace
{
	// motion-channel-v1 公共通道语义。厂商二进制协议只支持 pitch/roll/速度，
	// 其余标准通道保持原义并安全忽略，不能挪作他用。
	constexpr int kDoSpeedLevel = 8;
	constexpr int kDoReset = 9;
	constexpr int kDoCount = 32;

	bool g_resetHeld = false;
	std::array<short, kDoCount> g_doMirror{};
	std::array<float, kDoCount> g_doMirrorF{};

	short ProjectToShort(float value)
	{
		if (!(value == value))
		{
			return 0;
		}
		const float rounded = value < 0.0f ? value - 0.5f : value + 0.5f;
		if (rounded >= 32767.0f)
		{
			return 32767;
		}
		if (rounded <= -32768.0f)
		{
			return -32768;
		}
		return static_cast<short>(rounded);
	}

	void UpdateDoMirror(const float *values)
	{
		for (int index = 0; index < kDoCount; ++index)
		{
			g_doMirrorF[index] = values[index];
			g_doMirror[index] = ProjectToShort(values[index]);
		}
	}

	int ApplyDeviceDO(const float *InDOStatus)
	{
		if (!InDOStatus)
		{
			return 0;
		}

		UpdateDoMirror(InDOStatus);
		ChairDevManager &manager = ChairDevManager::Instance();

		// DO[8]: speed_level。0 保留配置文件中的默认速度，避免旧调用方
		// 尚未填充公共控制块时把平台速度意外降为 0。
		if (InDOStatus[kDoSpeedLevel] > 0.0f)
		{
			manager.Speed(InDOStatus[kDoSpeedLevel]);
		}

		// DO[1]/DO[3]: pitch/roll。该厂商协议没有 yaw、x/y/z/angle，
		// 对应标准通道 DO[2] 与 DO[4..7] 安全忽略。
		manager.Pitch(InDOStatus[1]);
		manager.Roll(InDOStatus[3]);

		// DO[9]: reset，按保持态处理，避免每帧重复下发复位命令。
		if (InDOStatus[kDoReset] != 0.0f)
		{
			if (!g_resetHeld)
			{
				g_resetHeld = true;
				return manager.Reset() > 0 ? 1 : 0;
			}
			return 1;
		}
		g_resetHeld = false;

		// DO[10]/DO[11] 在厂商协议中没有独立的急停/使能命令，当前安全忽略。
		return manager.DoAction() > 0 ? 1 : 0;
	}
}

DeviceInfo devInfo;
IOUI_API DeviceInfo *IOUI_CALL Initialize()
{
	devInfo.InputCount = 32;
	devInfo.OutputCount = 32;
	devInfo.AxisCount = 0;
	return &devInfo;
}

IOUI_API int IOUI_CALL SetPluginRuntimeRoot(const char *runtimeRoot)
{
	if (!runtimeRoot || runtimeRoot[0] == '\0')
		return 0;
	dh::Paths::Instance().SetRuntimeRoot(runtimeRoot);
	return 1;
}

IOUI_API int IOUI_CALL OpenDevice(uint8 deviceIndex)
{
	g_resetHeld = false;
	g_doMirror.fill(0);
	g_doMirrorF.fill(0.0f);
	int _retCode = ChairDevManager::Instance().InitDevice();
	if (_retCode)
	{
		ChairDevManager::Instance().Reset();
	}
	return _retCode;
}

IOUI_API int IOUI_CALL CloseDevice(uint8 deviceIndex)
{
	g_resetHeld = false;
	ChairDevManager::Instance().Reset();
	ChairDevManager::Instance().Exit();
	g_doMirror.fill(0);
	g_doMirrorF.fill(0.0f);
	return 1;
}

IOUI_API int IOUI_CALL SetDeviceDO(uint8 deviceIndex, short *InDOStatus)
{
	if (!InDOStatus)
	{
		return 0;
	}

	std::array<float, kDoCount> values{};
	for (int index = 0; index < kDoCount; ++index)
	{
		values[index] = static_cast<float>(InDOStatus[index]);
	}
	return ApplyDeviceDO(values.data());
}

IOUI_API int IOUI_CALL SetDeviceDOF(uint8 deviceIndex, float *InDOStatus)
{
	return ApplyDeviceDO(InDOStatus);
}

IOUI_API int IOUI_CALL GetDeviceDO(uint8 deviceIndex, short *OutDOStatus)
{
	if (!OutDOStatus)
	{
		return 0;
	}
	std::memcpy(OutDOStatus, g_doMirror.data(), sizeof(short) * kDoCount);
	return 1;
}

IOUI_API int IOUI_CALL GetDeviceDOF(uint8 deviceIndex, float *OutDOStatus)
{
	if (!OutDOStatus)
	{
		return 0;
	}
	std::memcpy(OutDOStatus, g_doMirrorF.data(), sizeof(float) * kDoCount);
	return 1;
}

IOUI_API int IOUI_CALL GetDeviceDI(uint8 deviceIndex, BYTE *OutDIStatus)
{
	return 0;
}

IOUI_API int IOUI_CALL GetDeviceAD(uint8 deviceIndex, short *OutADStatus)
{
	return 0;
}

IOUI_API int IOUI_CALL RefreshStreamingData(uint8 deviceIndex, BYTE *Data, unsigned int Size)
{
	return 0;
}
