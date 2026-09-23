// 电缸杆件运动学：把"底座支点 → 动平台角点"解算为杆件的位置/朝向/长度。
// 抽成纯函数以便单测（three 的数学类在无 WebGL 环境下也可运行）。
//
// 单位：场景单位，1 单位 = MOTION_MM_PER_UNIT 毫米（默认 1000，即 1 单位 = 1 米）。
// 几何取自一台 6 座 4D 动感平台：底座约 2.8 m × 2.0 m，四根电缸位于底座四角，
// 动平台约 2.2 m × 1.5 m。静止态四杆垂直、等长（≈0.66 m），落在配置的电缸
// 行程区间内，并留出 ±motion_travel_z_mm 的升降余量。

import { Quaternion, Vector3 } from 'three';

const UP = new Vector3(0, 1, 0);
const scratch = new Vector3();

/** 底座侧支点（相对载具坐标系的 x/z），顺序与动平台角点一一对应。 */
export const ROD_BASE_CORNERS: ReadonlyArray<readonly [number, number]> = [
  [-1.0, -0.68],
  [1.0, -0.68],
  [1.0, 0.68],
  [-1.0, 0.68],
];

/** 动平台侧角点（平台局部坐标系的 x/z）。与底座支点同 x/z，静止态四杆垂直等长。 */
export const ROD_PLATE_CORNERS: ReadonlyArray<readonly [number, number]> = [
  [-1.0, -0.68],
  [1.0, -0.68],
  [1.0, 0.68],
  [-1.0, 0.68],
];

/** 电缸缸体上表面高度（杆件自此处伸出）。 */
export const ROD_BASE_ATTACH_Y = 0.84;
/** 动平台底面（杆件铰接面）。平台板厚 0.12，中心在 0，故底面为 -0.06。 */
export const ROD_PLATE_ATTACH_Y = -0.06;

/**
 * 解算一根电缸杆件。杆件几何为高度 1、以原点为中心的圆柱，故长度通过 Y 缩放表达。
 * 返回杆件长度（单位与传入坐标一致）。
 */
export function computeRodTransform(
  baseCorner: Vector3,
  plateCorner: Vector3,
  outPosition: Vector3,
  outQuaternion: Quaternion,
): number {
  scratch.copy(plateCorner).sub(baseCorner);
  const length = scratch.length();
  if (length <= 1e-6) {
    outQuaternion.identity();
    outPosition.copy(baseCorner);
    return 0;
  }

  scratch.multiplyScalar(1 / length);
  outQuaternion.setFromUnitVectors(UP, scratch);
  outPosition.copy(baseCorner).addScaledVector(scratch, length * 0.5);
  return length;
}
