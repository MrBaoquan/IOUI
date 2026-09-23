// 三维视图的数据类型。刻意不引用 three.js，便于在非三维代码路径中静态导入。
export const EFFECT_KEYS = ['water', 'snow', 'wind', 'fog', 'hot', 'light', 'vibrate'] as const;
export type EffectKey = (typeof EFFECT_KEYS)[number];

export interface MotionViewEffects {
  /** 各特效的实际开关状态（DI[16..22]）。 */
  active: Record<EffectKey, boolean>;
  /** 各特效强度 0..1（AD[32..36]，无强度通道的特效回落到 0/1）。 */
  levels: Record<EffectKey, number>;
}

/** 协议 3.5.1 标准离散反馈 DI[0..7] + 公共控制 DO[8..11]。 */
export interface MotionViewStatus {
  systemReady: boolean;
  motionEnabled: boolean;
  effectEnabled: boolean;
  emergencyActive: boolean;
  alarmActive: boolean;
  faultActive: boolean;
  homed: boolean;
  busy: boolean;
  /** 速度级别原始值（DO[8]，平台自定单位）。 */
  speedLevel: number;
  /** 速度归一化 0..1，仅用于可视化。 */
  speedRatio: number;
  /** 运动进度 0..1（AD[8]）。 */
  motionProgress: number;
}

export interface MotionViewTarget {
  pitchDeg: number;
  yawDeg: number;
  rollDeg: number;
  /**
   * 基准系（固定坐标系）位移，直接对应协议 DO[4]/DO[5]/DO[6] 的 x / y / z。
   *
   * 与主流术语的对应（协议方向约定：+x 向右、+y 向前、+z 上升）：
   *   x = 横向 = sway，y = 纵向 = surge，z = 升降 = heave。
   * 这里刻意用协议通道名而不是 surge/sway，避免与「surge 是纵向、sway 是横向」
   * 的主流约定再次混淆。
   */
  xMm: number;
  yMm: number;
  zMm: number;
  /** 转台角度（DO[7] angle）。与 yaw 同轴叠加，绕基准竖直轴旋转。 */
  angleDeg: number;
  doorPercent: number;
  lapBarPercent: number;
  carrierPercent: number;
  status: MotionViewStatus;
  effects: MotionViewEffects;
}

export interface MotionViewReadout {
  /** 有任一姿态量超出配置行程，模型已钳制显示 */
  clamped: boolean;
  /** 四根电缸的实际长度（mm）与是否越出配置行程区间。 */
  rodStroke: { minMm: number; maxMm: number; outOfRange: boolean };
}

function emptyEffects(): MotionViewEffects {
  const active = {} as Record<EffectKey, boolean>;
  const levels = {} as Record<EffectKey, number>;
  for (const key of EFFECT_KEYS) {
    active[key] = false;
    levels[key] = 0;
  }
  return { active, levels };
}

function idleStatus(): MotionViewStatus {
  return {
    systemReady: false,
    motionEnabled: false,
    effectEnabled: false,
    emergencyActive: false,
    alarmActive: false,
    faultActive: false,
    homed: false,
    busy: false,
    speedLevel: 0,
    speedRatio: 0,
    motionProgress: 0,
  };
}

export function createIdleTarget(): MotionViewTarget {
  return {
    pitchDeg: 0,
    yawDeg: 0,
    rollDeg: 0,
    xMm: 0,
    yMm: 0,
    zMm: 0,
    angleDeg: 0,
    doorPercent: 0,
    lapBarPercent: 0,
    carrierPercent: 0,
    status: idleStatus(),
    effects: emptyEffects(),
  };
}
