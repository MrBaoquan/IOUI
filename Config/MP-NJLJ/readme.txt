南京灵境 MP-NJLJ 统一通道协议对接
协议: motion-channel-v1

输出通道:
  DO[0]    duration_ms     已实现，映射 A*T 命令的时间参数；0 保留 config.xml 的默认 time
  DO[1]    pitch           已实现，单位 deg
  DO[2]    yaw             已实现，单位 deg
  DO[3]    roll            已实现，单位 deg
  DO[4]    x               已实现，单位 mm
  DO[5]    y               已实现，单位 mm
  DO[6]    z               已实现，单位 mm
  DO[7]    angle           已实现，单位 deg
  DO[8]    speed_level     厂商文本协议无独立速度倍率，安全忽略
  DO[9]    reset           已实现；保持期间只发送一次回中命令
  DO[10]   emergency_stop  厂商协议无独立急停命令，安全忽略
  DO[11]   motion_enable   厂商协议无独立使能命令，安全忽略

说明:
  - 具体命令由 config.xml 的 command 选择：A3/A3T、A4/A4T、A6/A6T、A7/A7T。
  - 命令未包含的轴不会发送，但对应标准通道仍保持统一语义。
  - 姿态输入为工程角度，位移输入为毫米，插件按 config.xml 限幅后发送。
  - ABI v2: 已导出 SetDeviceDOF / GetDeviceDOF，宿主优先走 float 工程量入口；
    GetDeviceDO 保留对应的 short 四舍五入镜像。
  - Android arm64-v8a 已纳入 IOUI-ANDROID-MP-NJLJ.so 构建。
