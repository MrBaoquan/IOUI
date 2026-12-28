南京全控 MP-NJQK 统一通道协议对接
协议: motion-channel-v1

输出通道:
  DO[0]    duration_ms     不支持，安全忽略
  DO[1]    pitch           已实现，单位 deg
  DO[2]    yaw             不支持，安全忽略
  DO[3]    roll            已实现，单位 deg
  DO[4..6] x/y/z           不支持，安全忽略
  DO[7]    angle           不支持，安全忽略
  DO[8]    speed_level     已实现；0 保留 config.xml 的默认 speed
  DO[9]    reset           已实现；保持期间只发送一次回中命令
  DO[10]   emergency_stop  厂商协议无独立急停命令，安全忽略
  DO[11]   motion_enable   厂商协议无独立使能命令，安全忽略

说明:
  - 厂商二进制协议实际支持 pitch/roll/速度，不支持 yaw/x/y/z/angle。
  - 未支持的标准通道只忽略，不挪用为厂商私有语义。
  - 姿态输入为工程角度，插件按 lim_pitch / lim_roll 限幅后发送。
  - ABI v2: 已导出 SetDeviceDOF / GetDeviceDOF，宿主优先走 float 工程量入口；
    GetDeviceDO 保留对应的 short 四舍五入镜像。
  - Android arm64-v8a 已纳入 IOUI-ANDROID-MP-NJQK.so 构建。
