/** Copyright (c) 2018 Hefei And Technology Co.,Ltd
 *  Author: MrBaoquan
 *  CreateTime: 2018-5-16 10:44
 *  Email: mrma617@gmail.com
 */
#include <stdlib.h>
#include <vector>
#include <map>
#include <algorithm>
#include <string>
#include "IOUI.h"
#include "libusb.h"
#include "Paths.hpp"
#include "Debug.hpp"

#pragma comment(lib,"libusb-1.0.lib")

static libusb_context* usb_ctx = nullptr;
std::vector<libusb_device_handle*> udev_vec;
std::vector<bool> deviceOpend;
std::vector<std::string> deviceKeys;
static bool isCreateDevice = false;

DeviceInfo devInfo;
IOUI_API DeviceInfo* __stdcall Initialize()
{
	devInfo.InputCount = 16;
	devInfo.OutputCount = 16;
	devInfo.AxisCount = 0;
    return &devInfo;
}

static std::string TrimString(const std::string& InText)
{
	size_t _begin = InText.find_first_not_of(" \t\r\n");
	if (_begin == std::string::npos) return "";
	size_t _end = InText.find_last_not_of(" \t\r\n");
	return InText.substr(_begin, _end - _begin + 1);
}

static std::string ReadSerialNumber(libusb_device_handle* InHandle, const struct libusb_device_descriptor* InDesc)
{
	if (!InHandle || InDesc->iSerialNumber == 0) return "";
	unsigned char _buffer[256] = { 0 };
	int _ret = libusb_get_string_descriptor_ascii(InHandle, InDesc->iSerialNumber, _buffer, sizeof(_buffer) - 1);
	if (_ret <= 0)
	{
		Sleep(10);	/* 首次control传输可能超时，重读一次 */
		_ret = libusb_get_string_descriptor_ascii(InHandle, InDesc->iSerialNumber, _buffer, sizeof(_buffer) - 1);
	}
	if (_ret <= 0) return "";
	return TrimString((const char*)_buffer);
}

/** 物理端口路径（根hub到设备的端口链，如"1.2"），固件无序列号时的稳定标识 */
static std::string GetPortPath(libusb_device* InDev)
{
	uint8_t _path[8];
	int _count = libusb_get_port_numbers(InDev, _path, sizeof(_path));
	std::string _result;
	for (int _i = 0; _i < _count; _i++)
	{
		if (_i > 0) _result += '.';
		_result += std::to_string((int)_path[_i]);
	}
	return _result;
}

/** 兼容旧libusb0语义：返回传输字节数，失败返回负错误码 */
static int BulkTransfer(libusb_device_handle* InHandle, unsigned char InEndpoint, char* InData, int InLength, unsigned int InTimeout)
{
	int _transferred = 0;
	int _ret = libusb_bulk_transfer(InHandle, InEndpoint, (unsigned char*)InData, InLength, &_transferred, InTimeout);
	return _ret < 0 ? _ret : _transferred;
}

static const int kMaxDevices = 32;

static std::string ConfigFilePath()
{
	return DevelopHelper::Paths::Instance().GetConfigDir() + "USB840\\config.ini";
}

/** 读取 Config/USB840/config.ini 的 [devices] 段：index=序列号 */
static std::vector<std::string> LoadBoundSerials()
{
	std::vector<std::string> _bound;
	char _value[256] = { 0 };
	for (int _index = 0; _index < kMaxDevices; _index++)
	{
		GetPrivateProfileStringA("devices", std::to_string(_index).c_str(), "", _value, sizeof(_value), ConfigFilePath().c_str());
		std::string _serial = TrimString(_value);
		if (_serial.empty()) break;
		_bound.push_back(_serial);
	}
	return _bound;
}

/** 把绑定表写回 config.ini（目录/文件不存在时自动创建），返回是否成功 */
static bool SaveBoundSerials(const std::vector<std::string>& InBound)
{
	std::string _path = ConfigFilePath();
	for (size_t _pos = _path.find('\\'); _pos != std::string::npos; _pos = _path.find('\\', _pos + 1))
	{
		CreateDirectoryA(_path.substr(0, _pos).c_str(), NULL);
	}
	std::string _data;
	for (size_t _index = 0; _index < InBound.size(); _index++)
	{
		_data += std::to_string((int)_index);
		_data += '=';
		_data += InBound[_index];
		_data += '\0';
	}
	_data += '\0';
	BOOL _ok = WritePrivateProfileSectionA("devices", _data.c_str(), _path.c_str());
	DWORD _gle = 0;
	if (!_ok)
	{
		_gle = GetLastError();
		Sleep(50);	/* 可能被杀软/占用，重试一次 */
		_ok = WritePrivateProfileSectionA("devices", _data.c_str(), _path.c_str());
		if (!_ok) _gle = GetLastError();
	}
	char _log[600] = { 0 };
	snprintf(_log, sizeof(_log), "[USB840] save binding to '%s' ret=%d gle=%lu\n", _path.c_str(), (int)_ok, _gle);
	OutputDebugStringA(_log);
	printf("%s", _log);
	return _ok != FALSE;
}

struct UsbDeviceEntry
{
	libusb_device_handle* handle;
	std::string serial;
	std::string portPath;
	/* 绑定键：有序列号用序列号（换口不变），否则用物理端口路径（换口视为新设备） */
	std::string Key() const { return !serial.empty() ? serial : ("port:" + portPath); }
};

void CreateDevice()
{
	if (isCreateDevice) return;

	OutputDebugStringA("[USB840] CreateDevice build 2026-08-19 libusb1-port-binding\n");
	printf("[USB840] CreateDevice build 2026-08-19 libusb1-port-binding\n");

	if (!usb_ctx)
	{
		if (libusb_init(&usb_ctx) != LIBUSB_SUCCESS)
		{
			usb_ctx = nullptr;
			OutputDebugStringA("[USB840] libusb_init FAILED\n");
			printf("[USB840] libusb_init FAILED\n");
			return;
		}
	}

	/* 枚举顺序由系统决定（开机时序/集线器端口/重插），多设备时index会互换，
	   必须以序列号/物理端口路径为稳定标识重排index */
	libusb_device** _list = nullptr;
	ssize_t _count = libusb_get_device_list(usb_ctx, &_list);
	if (_count < 0 || !_list)
	{
		OutputDebugStringA("[USB840] libusb_get_device_list FAILED\n");
		printf("[USB840] libusb_get_device_list FAILED\n");
		return;
	}

	std::vector<UsbDeviceEntry> _entries;
	int _matched = 0;
	for (int _i = 0; _list[_i] != nullptr; _i++)
	{
		libusb_device* _dev = _list[_i];
		struct libusb_device_descriptor _desc;
		if (libusb_get_device_descriptor(_dev, &_desc) != 0) continue;
		if (_desc.idVendor != 0x0471 || _desc.idProduct != 0x2378) continue;

		_matched++;
		UsbDeviceEntry _entry;
		_entry.portPath = GetPortPath(_dev);
		if (libusb_open(_dev, &_entry.handle) == 0)
		{
			_entry.serial = ReadSerialNumber(_entry.handle, &_desc);
		}
		else
		{
			_entry.handle = nullptr;
		}
		char _log[512] = { 0 };
		snprintf(_log, sizeof(_log), "[USB840] device bus=%d addr=%d port=%s open=%s serial='%s'\n",
			libusb_get_bus_number(_dev), libusb_get_device_address(_dev), _entry.portPath.c_str(),
			_entry.handle ? "ok" : "FAIL", _entry.serial.c_str());
		OutputDebugStringA(_log);
		printf("%s", _log);
		_entries.push_back(_entry);
	}
	libusb_free_device_list(_list, 1);
	{
		char _log[256] = { 0 };
		snprintf(_log, sizeof(_log), "[USB840] enumerated %d device(s)\n", _matched);
		OutputDebugStringA(_log);
		printf("%s", _log);
	}

	/* 绑定键互不重复才可稳定排序，否则退化为枚举序（与旧行为一致） */
	bool _keyUsable = !_entries.empty();
	const char* _unusableReason = "no device enumerated";
	for (size_t _index = 0; _index < _entries.size() && _keyUsable; _index++)
	{
		const std::string& _key = _entries[_index].Key();
		if (_key.empty() || _key == "port:")
		{
			_keyUsable = false;
			_unusableReason = _entries[_index].handle
				? "device has no serial number and no port path"
				: "usb open failed";
			break;
		}
		for (size_t _other = _index + 1; _other < _entries.size(); _other++)
		{
			if (_entries[_other].Key() == _key)
			{
				_keyUsable = false;
				_unusableReason = "duplicate device keys (same serial or same port)";
				break;
			}
		}
	}
	if (!_keyUsable)
	{
		char _log[512] = { 0 };
		snprintf(_log, sizeof(_log), "[USB840] device binding DISABLED: %s, index follows enumeration order\n", _unusableReason);
		OutputDebugStringA(_log);
		printf("%s", _log);
	}

	if (_keyUsable)
	{
		/* 首次运行按当时枚举序自动写入 config.ini；此后按文件记录绑定 index，
		   重启/重插/换USB口均不变（序列号键），新设备自动追加，缺席设备绑定槽位保留 */
		std::vector<std::string> _bound = LoadBoundSerials();
		{
			char _log[600] = { 0 };
			snprintf(_log, sizeof(_log), "[USB840] loaded %d bound key(s) from '%s'\n", (int)_bound.size(), ConfigFilePath().c_str());
			OutputDebugStringA(_log);
			printf("%s", _log);
		}
		if (!_bound.empty())
		{
			auto _rank = [&_bound](const std::string& InKey) -> int
			{
				for (size_t _i = 0; _i < _bound.size(); _i++)
				{
					if (_bound[_i] == InKey) return (int)_i;
				}
				return (int)_bound.size();
			};
			std::stable_sort(_entries.begin(), _entries.end(), [&_rank](const UsbDeviceEntry& a, const UsbDeviceEntry& b)
			{
				int _rankA = _rank(a.Key());
				int _rankB = _rank(b.Key());
				if (_rankA != _rankB) return _rankA < _rankB;
				return a.Key() < b.Key();
			});
		}

		std::vector<std::string> _newBound = _bound;
		for (const UsbDeviceEntry& _entry : _entries)
		{
			const std::string _key = _entry.Key();
			if (std::find(_newBound.begin(), _newBound.end(), _key) == _newBound.end())
				_newBound.push_back(_key);
		}
		if (_newBound != _bound)
		{
			SaveBoundSerials(_newBound);
		}
	}

	udev_vec.clear();
	deviceOpend.clear();
	deviceKeys.clear();
	for (UsbDeviceEntry& _entry : _entries)
	{
		udev_vec.push_back(_entry.handle);
		deviceOpend.push_back(false);
		deviceKeys.push_back(_entry.Key());
		char _log[512] = { 0 };
		snprintf(_log, sizeof(_log), "[USB840] index=%d key=%s%s\n", (int)(udev_vec.size() - 1), _entry.Key().c_str(),
			_keyUsable ? "" : " (binding unavailable, index follows enumeration order)");
		OutputDebugStringA(_log);
		printf("%s", _log);
	}

	if (udev_vec.size() == 0)
		isCreateDevice = false;
	else
		isCreateDevice = true;

}

IOUI_API int __stdcall OpenDevice(uint8 deviceIndex)
{
	std::string _path = DevelopHelper::Paths::Instance().GetModuleDir() + "Core\\libusb-1.0.dll";
	auto _module = LoadLibraryA(_path.data());
	int _err = GetLastError();

	EnableConsoleDebug();
	CreateDevice();
	
	if (udev_vec.size() == 0 || deviceIndex >= udev_vec.size())
    {
        return 0;
    }

	if (deviceOpend[deviceIndex]) return 1;


    if (udev_vec[deviceIndex] != NULL)
    {
        libusb_set_configuration(udev_vec[deviceIndex], 1);
        libusb_claim_interface(udev_vec[deviceIndex], 0);
		deviceOpend[deviceIndex] = true;
		if (deviceIndex < deviceKeys.size())
		{
			printf("[USB840] OpenDevice index=%d key=%s\n", deviceIndex, deviceKeys[deviceIndex].c_str());
		}
        return 1;
    }
    return 0;
}

IOUI_API int __stdcall CloseDevice(uint8 deviceIndex)
{
	if (!deviceOpend.size() || deviceIndex >= deviceOpend.size()) return 0;
	if(!deviceOpend[deviceIndex]) return 0;
	DisableConsoleDebug();
	char write_buff_out[4];

	write_buff_out[0] = 0x10;
    write_buff_out[1] = 0x4;
	
	write_buff_out[2] = 1;
	write_buff_out[3] = 0x00;
	int ret1 = BulkTransfer(udev_vec[deviceIndex], 1, write_buff_out, 4, 500);
	if (ret1 < 0) return 0;
	Sleep(10);

	write_buff_out[2] = 2;
	write_buff_out[3] = 0x00;
	int ret2 = BulkTransfer(udev_vec[deviceIndex], 1, write_buff_out, 4, 500);
	if (ret2 < 0) return 0;
	Sleep(10);

	libusb_release_interface(udev_vec[deviceIndex], 0);
	libusb_close(udev_vec[deviceIndex]);
	deviceOpend[deviceIndex] = false;

    return 1;
}

IOUI_API int __stdcall SetDeviceDO(uint8 deviceIndex, short* InDOStatus)
{
	if (!InDOStatus) return 0;
	if (deviceIndex >= deviceOpend.size()) return 0;
	if(!deviceOpend[deviceIndex]) return 0;
  	char write_buff_out[4];
	write_buff_out[0] = 0x10;
    write_buff_out[1] = 0x4;


	unsigned char do0 = 0x00;
	for (int i = 0; i < 8; i++)
	{
		short _bitVal = InDOStatus[i];
		if (_bitVal > 0){
			do0 |= (1 << i);
		}
	}
	write_buff_out[2] = 1;
	write_buff_out[3] = do0;
	int ret1 = BulkTransfer(udev_vec[deviceIndex], 1, write_buff_out, 4, 500);
	if (ret1 < 0) {
		// USB写入失败
		return 0;
	}
	Sleep(10);

	unsigned char do1 = 0x00;
	for(int i=8; i<16; i++){
		short _bitVal = InDOStatus[i];
		if(_bitVal>0){
			do1 |= (1 << (i-8));
		}
	}
	write_buff_out[2] = 2;
	write_buff_out[3] = do1;
	int ret2 = BulkTransfer(udev_vec[deviceIndex], 1, write_buff_out, 4, 500);
	if (ret2 < 0) {
		// USB写入失败
		return 0;
	}
	Sleep(10);

    return 1;
}

IOUI_API int __stdcall GetDeviceDO(uint8 deviceIndex, short* OutDOStatus)
{
    return 0;
}

IOUI_API int __stdcall GetDeviceDI(uint8 deviceIndex, BYTE* OutDIStatus)
{
	if (!OutDIStatus) return 0;
	if (deviceIndex >= deviceOpend.size()) return 0;
	if(!deviceOpend[deviceIndex]) return 0;

	char write_buff_in[2];
	char read_buff[4];

	write_buff_in[0] = 0x2;
	write_buff_in[1] = 0x2;

	// USB写入命令
	int ret_write = BulkTransfer(udev_vec[deviceIndex], 1, write_buff_in, 2, 500);
	if (ret_write < 0) {
		// USB写入失败
		return 0;
	}
	Sleep(10);
	
	// USB读取数据
	int ret_read = BulkTransfer(udev_vec[deviceIndex], 0x81, read_buff, 4, 500);
	if (ret_read < 0) {
		// USB读取失败
		return 0;
	}
	Sleep(10);

	unsigned char din0 = unsigned char(read_buff[2]);
	unsigned char din1 = unsigned char(read_buff[3]);
	unsigned short data = 0;

	data |= din1 & 0x00ff;
	data = data << 8;
	data |= din0 & 0x00ff;

	for (int i = 0; i < 16; i++)
	{
		OutDIStatus[i] = (data >> i) & 1;
	}
	ClearConsole();
	PrintDIData(OutDIStatus, 16);
	return 1;
}

IOUI_API int __stdcall GetDeviceAD(uint8 deviceIndex, short* OutADStatus)
{
    return 0;
}

IOUI_API int __stdcall RefreshStreamingData(uint8 deviceIndex, BYTE* Data, unsigned int Size) {
	return 0;
}
