# 使用 IOStudio 测试 IOUI 插件指南

版本: v1.0.0 | 日期: 2026-06-03

## 全链路概览

```
IOUI 插件源码 (C++ DLL)
  → MSBuild 编译 → IOUI-Win64-{DllName}.dll
  → 部署到 IODevice/Binaries/Win64/Debug/ExternalLibraries/
  → IODevice.xml 注册设备 (Type="External" DllName="xxx")
  → IOStudio 启动 → IODevice 加载插件 → 每帧轮询 DI/AD/DO
```

## 1. 编译插件

从 IOUI 解决方案编译指定插件：

```powershell
& "C:\Program Files\Microsoft Visual Studio\2022\Professional\MSBuild\Current\Bin\MSBuild.exe" `
  "o:\DevModules\IODevice\IOUI\IOUI.sln" `
  /t:{项目名} `
  /p:Configuration=Debug /p:Platform=x64 /m /v:minimal
```

编译产出：
- DLL: `IOUI/Binaries/Win64/Debug/IOUI-Win64-{DllName}.dll`
- Config: `IOUI/Binaries/Win64/Debug/ExternalLibraries/Config/{PluginName}/` (若 post-build 脚本自动复制)

## 2. 部署到 IOStudio

需要复制三样东西：

### 2.1 插件 DLL

```powershell
Copy-Item `
  "IOUI/Binaries/Win64/Debug/IOUI-Win64-{DllName}.dll" `
  "IODevice/Binaries/Win64/Debug/ExternalLibraries/" `
  -Force
```

### 2.2 插件配置 (若有)

```powershell
Copy-Item `
  "IOUI/Config/{PluginName}" `
  "IODevice/Binaries/Win64/Debug/ExternalLibraries/Config/{PluginName}" `
  -Recurse -Force
```

### 2.3 IODevice.xml

编辑 `IODevice/Config/IODevice.xml`，添加设备节点：

```xml
<Device Name="YDL-0" Type="External" DllName="MP-YDL" Index="0">
  <OAction Name="Water" Label="喷水"><Key Name="OAxis_16"/></OAction>
  <OAction Name="Wind" Label="风扇"><Key Name="OAxis_18"/></OAction>
</Device>
```

然后复制到 IOStudio 的 Config 目录：

```powershell
Copy-Item `
  "IODevice/Config/IODevice.xml" `
  "IODevice/Binaries/Win64/Debug/Config/IODevice.xml" `
  -Force
```

## 3. IODevice.xml 详解

### 3.1 Device 节点属性

| 属性 | 说明 |
|---|---|
| `Name` | 设备唯一名称，IOStudio 中显示 |
| `Type` | `Standard`(键盘) / `Joystick`(手柄) / `External`(外部插件) |
| `DllName` | 外部插件名，对应 `IOUI-Win64-{DllName}.dll` |
| `Index` | 设备实例索引，传给插件的 `deviceIndex` 参数 |

### 3.2 Key 命名规则

| 场景 | 格式 | 示例 |
|---|---|---|
| 输入按键 (DI) | `Button_xx` | `Button_00` → DI[0] |
| 输入轴 (AD) | `Axis_xx` | `Axis_00` → AD[0] |
| 输出动作 (DO) | `OAxis_xx` | `OAxis_16` → DO[16] |

### 3.3 OAction 绑定

```xml
<OAction Name="语义名" Label="显示名">
  <Key Name="OAxis_xx" Scale="1.0" InvertEvent="False" />
</OAction>
```

- `Name`: 业务语义名，脚本中使用 `SetDO('Platform-0', 'Water', 1)`
- `Label`: IOStudio UI 中的显示名称
- `Key Name`: 绑定的 DO 通道 (OAxis_xx)
- `Scale`: 输出值缩放系数
- `InvertEvent`: 反转输出 (0↔非0)

### 3.4 Action 输入绑定

```xml
<Action Name="StartGame" Label="开始游戏">
  <Key Name="Button_00" />
  <Key Name="S" />          <!-- 也支持键盘键名 -->
</Action>
```

## 4. 插件接口契约

IOStudio 通过 IODevice 的 ExternalIO 加载插件 DLL，每帧调用以下函数：

```
LoadLibraryA("IOUI-Win64-{DllName}.dll")
  → Initialize()           返回 DeviceInfo* (InputCount/OutputCount/AxisCount)
  → OpenDevice(deviceIndex) 打开设备，返回 1 成功

每帧循环:
  → GetDeviceDI(idx, BYTE*)  读取数字输入 (按钮/开关)
  → GetDeviceAD(idx, short*) 读取模拟输入 (轴/传感器)
  → SetDeviceDO(idx, short*) 设置数字输出 (控制命令)
  → RefreshStreamingData(idx, BYTE*, uint)  数据流 (不用返回 0)

PluginChannel (可选):
  → WritePluginChannel(idx, name, data, size)  宿主→插件
  → SetPluginChannelDispatcher(idx, callback)  插件→宿主事件回调
```

### 4.1 Module.def 导出清单

```
Initialize = _Initialize@0
OpenDevice = _OpenDevice@4
CloseDevice = _CloseDevice@4
SetDeviceDO = _SetDeviceDO@8
GetDeviceDO = _GetDeviceDO@8
GetDeviceDI = _GetDeviceDI@8
GetDeviceAD = _GetDeviceAD@8
RefreshStreamingData = _RefreshStreamingData@12
WritePluginChannel = _WritePluginChannel@20
SetPluginChannelDispatcher = _SetPluginChannelDispatcher@12
```

**注意**: `RefreshStreamingData` 是 ABI 必需函数，即使插件不使用也必须导出并返回 0。

## 5. 目录结构

```
IODevice/Binaries/Win64/Debug/
├── IOStudio.exe
├── Config/
│   └── IODevice.xml              ← 设备注册表 (需手动复制)
├── ExternalLibraries/
│   ├── Core/                     ← DLL 搜索路径 (AddDllDirectory)
│   ├── IOUI-Win64-MP-YDL.dll    ← 插件 DLL
│   ├── IOUI-Win64-Simulator.dll
│   └── Config/
│       └── MP-YDL/
│           └── config.xml        ← 插件私有配置
└── Logs/
    └── IODevice.log              ← 运行日志
```

## 6. 启动与验证

### 6.1 启动 IOStudio

```powershell
Start-Process `
  "IODevice/Binaries/Win64/Debug/IOStudio.exe" `
  -WorkingDirectory "IODevice/Binaries/Win64/Debug"
```

### 6.2 检查日志

```powershell
Get-Content "IODevice/Binaries/Win64/Debug/Logs/IODevice.log" -Tail 20
```

成功标志：
```
Create External IO <MP-YDL> succeed. index is:0
Create device <YDL-0> succeed.
```

失败排查：
- `DLL not found`: 检查 ExternalLibraries 目录下 DLL 文件名
- `Initialize failed`: 检查 Initialize 函数导出是否正确
- `OpenDevice failed`: 检查插件 OpenDevice 返回值

### 6.3 IOStudio 中操作

1. IOStudio 左侧设备列表应显示 `YDL-0`
2. 点击 OAction 按钮（如"喷水"）→ IODevice 调用 `SetDeviceDO(deviceIndex, DO[16]=1)`
3. 插件收到 DO 值变化 → 发送 UDP 指令到游戏端
4. 插件收到游戏端响应 → 通过 `_event` 通道推送到 IOStudio

## 7. 完整一键部署脚本

```powershell
# 参数: {项目名} {DllName} {PluginConfigDir}
$project = "MP-YDL"
$dllName = "MP-YDL"
$configDir = "MP-YDL"
$ioStudioRoot = "o:\DevModules\IODevice\IODevice\Binaries\Win64\Debug"
$ioUIRoot = "o:\DevModules\IODevice\IOUI\Binaries\Win64\Debug"

# 编译
& "C:\Program Files\Microsoft Visual Studio\2022\Professional\MSBuild\Current\Bin\MSBuild.exe" `
  "o:\DevModules\IODevice\IOUI\IOUI.sln" /t:$project /p:Configuration=Debug /p:Platform=x64 /m /v:minimal

# 部署 DLL
Copy-Item "$ioUIRoot\IOUI-Win64-$dllName.dll" "$ioStudioRoot\ExternalLibraries\" -Force

# 部署 Config
Copy-Item "$ioUIRoot\ExternalLibraries\Config\$configDir" "$ioStudioRoot\ExternalLibraries\Config\$configDir" -Recurse -Force

# 部署 IODevice.xml
Copy-Item "o:\DevModules\IODevice\IODevice\Config\IODevice.xml" "$ioStudioRoot\Config\IODevice.xml" -Force

# 重启 IOStudio
Get-Process "IOStudio" -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 1
Start-Process "$ioStudioRoot\IOStudio.exe" -WorkingDirectory $ioStudioRoot
```

## 8. 常见问题

| 问题 | 原因 | 解决 |
|---|---|---|
| IOStudio 不显示设备 | IODevice.xml 未部署或 DllName 不匹配 | 检查 Config/IODevice.xml |
| DLL 加载失败 | DLL 未复制到 ExternalLibraries | 检查 DLL 文件名和路径 |
| 链接错误 LNK2019 | Module.def 缺少导出函数 | 确保所有必需函数都导出 |
| 每帧崩溃 | RefreshStreamingData 未导出 | 在 Module.def 中添加并返回 0 |
| config.xml 找不到 | Paths 解析的 Config 目录不存在 | 检查 ExternalLibraries/Config/ 下的目录结构 |
| boost/asio 编译失败 | 缺少 boost 头文件 | 设置 VCPKG_ROOT 或 BOOST_ROOT 环境变量 |
