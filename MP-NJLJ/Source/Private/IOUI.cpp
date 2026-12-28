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
	// motion-channel-v1 核心姿态块与公共控制块。南京灵境文本协议可直接承载
	// DO[0..7]，复位由插件翻译为回中位命令。
	constexpr int kDoDurationMs = 0;
	constexpr int kDoAngle = 7;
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

		// DO[0]: duration_ms。0 保留配置文件中的默认时间；A*T 命令使用该值。
		if (InDOStatus[kDoDurationMs] != 0.0f)
		{
			manager.Speed(InDOStatus[kDoDurationMs]);
		}

		// DO[1..3]: pitch/yaw/roll。
		manager.Pitch(InDOStatus[1]);
		manager.Yaw(InDOStatus[2]);
		manager.Roll(InDOStatus[3]);

		// DO[4..6]: x/y/z（mm）。
		manager.X(InDOStatus[4]);
		manager.Y(InDOStatus[5]);
		manager.Z(InDOStatus[6]);

		// DO[7]: angle（deg）。历史实现误读 DO[6]，这里按统一协议修正。
		manager.Angle(InDOStatus[kDoAngle]);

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

		// DO[8] speed_level 与 DO[10]/DO[11] 急停/使能在厂商文本协议中
		// 没有独立命令，当前安全忽略。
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
	int _retCode = ChairDevManager::Instance().InitDevice((int)deviceIndex);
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
