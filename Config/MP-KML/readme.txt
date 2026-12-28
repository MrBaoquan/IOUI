MP-KML —— 泰州科美伦三自由度动感平台插件
=========================================

协议
----
平台控制程序接收端口 9601 (本插件主动连接)
游戏程序接收端口   9600 (本插件默认监听)
双向 100ms / 10Hz, ASCII 文本, 一帧一行, \r\n 结尾, <=64 字节

  :A0,<P>,<R>,<Z>\r\n        P/R 固定 2 位小数, Z 1 位小数
  :A1,<h1>,<h2>,<h3>\r\n    三缸位置 0~100mm, 用于复位/测试
  :B0,<h1>,<h2>,<h3>\r\n    平台回报, 10Hz

统一通道映射
------------
DO[1]  pitch  -> A0 P   (默认限幅 +-10 deg)
DO[3]  roll   -> A0 R   (默认限幅 +-10 deg)
DO[6]  z      -> A0 Z   (默认限幅 +-50 mm)
DO[9]  reset  -> A1 回中 (上升沿触发, 持续到 B0 到位或超时)

DO[0] duration_ms / DO[2] yaw / DO[4] x / DO[5] y / DO[7] angle /
DO[8] speed_level / DO[10] emergency_stop / DO[11] motion_enable
均为厂商协议不支持项, 插件安全忽略, 不复用。

DI[0]  system_ready
DI[4]  alarm_active
DI[5]  fault_active        (仅通信/解析故障, 不是平台硬件故障码)
DI[6]  homed
DI[7]  busy
DI[44] platform_at_target  (未启用几何参数时只按 Z 轴判定)
DI[45] platform_in_motion
DI[46] interlock_ok        (1s 内收到过 B0)

AD[5]     actual_z         (三缸平均行程 - 中位, mm)
AD[48..50] h1..h3          (0.1mm, 即值 = mm * 10)

PluginChannel
-------------
in / out                    原始报文镜像与透传 (联调用)
_capabilities               能力声明
_event                      connection.changed / motion.state / alarm /
                            reset.started / reset.completed / reset.timeout
_rpc.req / _rpc.res         plugin.capabilities, kml.state, kml.reset,
                            kml.position.set (需 enable_direct_position=1)

部署
----
1. 复制 IOUI-Win64-MP-KML.dll 到 <RuntimeRoot>/ExternalLibraries/
2. 复制本目录到 <RuntimeRoot>/ExternalLibraries/Config/MP-KML/
   (Android/产品包模式下为 <RuntimeRoot>/Config/MP-KML/)
3. IODevice.xml:

   <Device Name="KML-0" Type="External" DllName="MP-KML" Index="0">
     <OAction Name="Pitch"><Key Name="OAxis_01" /></OAction>
     <OAction Name="Roll"><Key Name="OAxis_03" /></OAction>
     <OAction Name="Heave"><Key Name="OAxis_06" /></OAction>
     <OAction Name="Reset"><Key Name="OAxis_09" /></OAction>
     <Axis Name="ActualZ"><Key Name="Axis_05" /></Axis>
   </Device>

4. 若 9600 端口被占用, OpenDevice 会失败并写日志; 请检查是否已有
   科美伦平台程序或其他实例在监听。

日志
----
<RuntimeRoot>/Logs/MP-KML.log
级别可用环境变量 IOUI_LOG_LEVEL=debug|info|warn|error|off 调整。

安全说明
--------
- 厂商协议没有软件急停/使能命令, 必须由硬件安全回路保证。
- 不要在没有 B0 反馈的情况下长期运行; 建议保持 require_status_feedback=1。
- Z 量程在厂商确认前保持 lim_z=50。
