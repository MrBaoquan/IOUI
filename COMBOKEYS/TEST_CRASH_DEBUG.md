# 崩溃调试测试计划

## 当前状态：阶段 3 - 启用 Raw Input 注册/卸载，禁用消息处理

## 测试结果记录
- ✅ 阶段 1：完全禁用 - **测试通过，不崩溃**
- ✅ 阶段 2：配置读取 + 资源管理 - **测试通过，不崩溃**

### 测试步骤

**阶段 1：完全禁用（当前）**
- OpenDevice: 只输出调试信息，直接返回成功
- CloseDevice: 只输出调试信息，直接返回成功
- GetDeviceDI: 只返回全零数据
- GetDeviceDO: 直接返回成功
- SetDeviceDO: 直接返回成功
- **预期结果**：如果还崩溃，说明问题不在插件代码逻辑中，而是主程序或DLL加载机制问题

---

**阶段 2：只启用 INI 配置读取**
如果阶段 1 不崩溃，则启用：
```cpp
// 在 OpenDevice 中启用
std::string path = DevelopHelper::Paths::Instance().GetModuleDir();
std::string config_file_path = path + "Config\\COMBOKEYS\\config.ini";
g_iniFIle = new mINI::INIFile(config_file_path);
g_iniStructure = new mINI::INIStructure();
g_iniFIle->read(*g_iniStructure);
// ... 读取配置

// 在 CloseDevice 中启用
delete g_iniFIle; g_iniFIle = nullptr;
delete g_iniStructure; g_iniStructure = nullptr;
```
- **预期结果**：如果崩溃，说明问题在 INI 对象的生命周期管理

---

**阶段 3：启用 InstallRawInput (不启用重注册)**
如果阶段 2 不崩溃，则在 OpenDevice 返回前调用：
```cpp
g_enableReRegister = false;  // 先禁用重注册机制
return InstallRawInput();
```
在 CloseDevice 中调用：
```cpp
return UninstallRawInput();
```
- **预期结果**：如果崩溃，说明问题在 Raw Input 的注册/卸载基础逻辑

---

**阶段 4：启用窗口子类化但禁用消息处理**
修改 SubclassWndProc：
```cpp
LRESULT CALLBACK SubclassWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    // 直接转发给原始窗口过程，不做任何处理
    return CallWindowProc(g_originalWndProc, hwnd, msg, wParam, lParam);
}
```
- **预期结果**：如果崩溃，说明问题在窗口子类化本身

---

**阶段 5：启用 WM_INPUT 消息处理**
在 SubclassWndProc 中恢复 WM_INPUT 处理逻辑
- **预期结果**：如果崩溃，说明问题在消息处理逻辑

---

**阶段 6：启用重注册机制**
设置 `g_enableReRegister = true`
- **预期结果**：如果崩溃，说明问题在重注册的线程管理

---

## 关键观察点

1. **崩溃时机**：在 OpenDevice 还是 CloseDevice？
2. **崩溃地址**：是否在 DLL 的代码段内？
3. **调用堆栈**：是否涉及窗口消息处理？
4. **线程计数**：g_activeThreadCount 的值是多少？

## 当前测试

请编译并运行，观察是否还会崩溃。

- ✅ 如果不崩溃：说明问题在被注释的代码中，继续阶段 2
- ❌ 如果还崩溃：说明问题在其他地方（可能是主程序的调用时机或其他插件干扰）
