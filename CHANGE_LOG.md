## 更新日志
v2.49.11 (2026.08.18)
- 修复USB840多设备index互换问题：迁移至libusb-1.0，首次运行自动生成Config/USB840/config.ini绑定表（序列号优先，无序列号按USB物理端口），index跨重启/重插稳定，新设备自动追加

v2.49.10 (2026.02.07)
- 优化IOHUB对Ascii码及Hex码的冲突
- 修复data_format不起作用的bug
  
v2.4.9 (2026.01.24)
- 修复SNAP7输出不同步异常
  
v2.4.8 (2025.11.27)
- 增加COMBOKEYS在Unity程序下的消息竞争机制
- 增加KEYBOARD在Unity程序下的消息竞争机制
  
v2.4.7 (2025.11.26)
-  SNAP7 重大更新，支持DB/PA/PE等各区数据的读取写入

v2.4.6 （2025.11.07）
- 修复IOHUB自定义通道输入映射无反应的bug

v2.4.5 （2025.10.30）
- COMBOKEYS
  - 增加输入保持时间配置项
  - 由Hook改为RawInput实现
- KEYBOARD
  - 由Hook改为RawInput实现

v2.4.5 （2025.10.27）
- 优化 MODBUS
    - 增加AI模拟量多通道支持
    - 增加断线重连功能
- 增加 IOHUB
    - 支持多种通信协议（TCP/UDP/Serial）
    - 支持灵活的帧格式配置
    - 支持输入输出通道映射
    - 兼容展研IOFE & 淘达电子协议
---