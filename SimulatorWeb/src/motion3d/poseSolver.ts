// 平台位姿解算：把协议通道值换算成三维机构各级的变换量。
//
// 这里刻意把「数值」与「场景图」分开，因为位姿语义（位移在哪个坐标系、旋转按什么
// 顺序合成）是最容易出错、也最容易被后续改动破坏的部分，必须能被单元测试锁住。
//
// 主流平台位姿定义（也是本实现采用的语义）：
//
//   p_world = t + R · p_body
//
//   t = (x, z, -y) / mm_per_unit   ← 平移表达在**基准（固定）坐标系**
//                                    协议 +x 向右 → 场景 +X
//                                    协议 +y 向前 → 场景 -Z（车头为 -Z）
//                                    协议 +z 上升 → 场景 +Y
//   R = Ry(yaw+angle) · Rx(pitch) · Rz(-roll)   ← 欧拉序 YXZ，偏航在最外层
//
// 对应到场景图（自下而上）：
//   carrier → slide(平移 t) → turntable(Ry) → cylinders(竖直 rise + Rx·Rz) → 座舱刚体
//
// 由于 Ry 不改变 Y 轴，链式相乘可化简为：
//   T(t) · Ry · T(0, rise, 0) · Rx · Rz
//     = T(t + (0, rise, 0)) · Ry · Rx · Rz
//     = T(t') · R                        ← 正是上面的主流定义
// 即：把平移放在最外层、偏航放在倾斜机构之外，就自动得到基准系位移 + YXZ 旋转。
//
// 只读：本模块不写回任何通道。

const DEG = Math.PI / 180;

/** 参与位姿解算的通道值（工程量：度 / 毫米）。 */
export interface PoseChannels {
  pitchDeg: number;
  yawDeg: number;
  rollDeg: number;
  /** 基准系位移，对应协议 DO[4] x（毫米）。 */
  xMm: number;
  /** 基准系位移，对应协议 DO[5] y（毫米）。 */
  yMm: number;
  /** 基准系位移，对应协议 DO[6] z（毫米，竖直）。 */
  zMm: number;
  /** 转台附加角度（DO[7]），与 yaw 同轴叠加。 */
  angleDeg: number;
}

export interface PoseSolverOptions {
  /** 场景比例尺：1 场景单位 = mmPerUnit 毫米。 */
  mmPerUnit: number;
  /** 静止态动平台板中心高度（场景单位）。 */
  platformRestY: number;
}

export interface PlatformPoseTransform {
  /** slide 级的平移（场景单位，基准系）。 */
  translation: [number, number, number];
  /** turntable 级绕基准竖直轴的旋转（弧度，yaw + angle）。 */
  turntableYaw: number;
  /** cylinders 级相对 turntable 的竖直偏移（场景单位，含静止高度）。 */
  platformRise: number;
  /** cylinders 级相对 turntable 的欧拉角（弧度；yaw 恒为 0，故此处只有 pitch/roll）。 */
  platformEuler: [number, number, number];
}

/**
 * 把协议位姿通道解算为机构各级变换量。
 * 语义见文件头：位移在基准系、旋转为 YXZ（偏航最外层）。
 */
export function solvePlatformPose(
  pose: PoseChannels,
  options: PoseSolverOptions,
): PlatformPoseTransform {
  const { mmPerUnit, platformRestY } = options;
  const scale = mmPerUnit > 0 ? 1 / mmPerUnit : 0;
  return {
    // 基准系平移：+x 向右、+y 向前（车头 -Z）、+z 上升
    translation: [pose.xMm * scale, 0, -pose.yMm * scale],
    turntableYaw: (pose.yawDeg + pose.angleDeg) * DEG,
    platformRise: platformRestY + pose.zMm * scale,
    // +pitch 抬头、+roll 右侧下沉（绕 +Z 正向为右侧抬起，故取负）
    platformEuler: [pose.pitchDeg * DEG, 0, -pose.rollDeg * DEG],
  };
}
