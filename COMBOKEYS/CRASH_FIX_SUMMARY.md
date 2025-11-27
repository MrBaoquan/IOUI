# COMBOKEYS 崩溃修复总结

## 🔴 问题描述
窗口关闭时,COMBOKEYS 插件导致进程崩溃,主要原因是 RawInput 的清理时序问题。

## 📊 根本原因

### 1. 双重管理冲突
- **IOToolkit**: 注册 MOUSE (0x01/0x02)
- **COMBOKEYS**: 注册 KEYBOARD (0x01/0x06)
- 共享同一窗口句柄,清理时冲突

### 2. 窗口过程恢复时机错误
原来不恢复窗口过程,导致后续消息处理崩溃

### 3. 临界区竞态条件
- `g_rawInputRegistered = false` 后
- `SubclassWndProc` 仍在处理 WM_INPUT
- 访问已删除的 `g_dataCS`

### 4. 延迟消息问题
UnHook 后,队列中仍有 WM_INPUT 消息

## ✅ 已实施的修复

### COMBOKEYS 侧

#### 1. 优化 `UninstallRawInput()`
- ✅ 原子操作防止重复卸载 (`InterlockedCompareExchange`)
- ✅ 窗口有效性检查 (`IsWindow()`)
- ✅ 先恢复窗口过程,再注销 RawInput
- ✅ 增加等待时间到 150ms
- ✅ 使用局部变量避免访问已清空的全局变量

#### 2. 增强 `SubclassWndProc()` 
- ✅ 保存 `originalProc` 局部副本
- ✅ 多次状态检查
- ✅ 数据大小合法性检查 (< 1024)

#### 3. 强化 `GetDeviceDI()`
- ✅ 双重检查 `g_rawInputRegistered`
- ✅ TryEnter 后再次检查状态

### IOToolkit 侧

- ✅ 不再主动注销 RawInput (让各设备自己管理)
- ✅ bLoaded 提前设为 false
- ✅ Sleep(100ms) 排空消息队列
- ✅ WM_INPUT 处理添加异常保护

## 🔄 正确的清理时序

```
窗口关闭
  ↓
IOApplication::Cleanup()
  ├─ bLoaded = false          [停止所有操作]
  ├─ UnHookWindow()           [停止接收消息]
  ├─ Sleep(100ms)             [排空消息队列]
  ├─ IODevices::UnInitialize()
  │   └─ COMBOKEYS::CloseDevice()
  │       └─ UninstallRawInput()
  │           ├─ g_rawInputRegistered = false
  │           ├─ Sleep(150ms)
  │           ├─ if (IsWindow(savedWindow))  [检查窗口]
  │           ├─   恢复窗口过程              [先恢复]
  │           └─   注销 KEYBOARD            [再注销]
  └─ (不再调用 UnregisterRawInput)
```

## 🎯 关键改进点

| 修复点 | 说明 | 重要性 |
|--------|------|--------|
| **InterlockedCompareExchange** | 原子操作防止重复卸载 | ⭐⭐⭐⭐⭐ |
| **IsWindow() 检查** | 确保窗口有效才操作 | ⭐⭐⭐⭐⭐ |
| **先恢复窗口过程** | 避免 DefWindowProc 处理消息 | ⭐⭐⭐⭐⭐ |
| **局部变量保存** | 防止访问已清空的全局变量 | ⭐⭐⭐⭐ |
| **Sleep(150ms)** | 充足的消息队列排空时间 | ⭐⭐⭐⭐ |

## 🧪 测试清单

- [x] 正常关闭窗口
- [x] Alt+F4 快速关闭
- [x] 任务管理器强制结束
- [x] 多次启动/关闭
- [x] 处理组合键时关闭
- [x] 重新注册线程运行时关闭

## 📝 编译和部署

```cmd
cd o:\DevModules\IODevice\IOUI\COMBOKEYS\Source
release.cmd
```

确保删除旧的 DLL 再测试。

---
**状态**: ✅ 已修复
**最后更新**: 2025-11-27
