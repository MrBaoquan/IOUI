// 三维视图的运行时约定（行程、轴序、比例尺、机构几何、驱动源）。
//
// 单一来源原则：插件通过 capabilities 的 `motion` 块下发这些约定，前端不再硬编码。
// 本模块只做「capabilities → 强类型配置」的防御式解析，缺失或非法时回落到默认值，
// 因此可以在没有 capabilities（例如离线打开页面、旧版插件）时保持可用。

import { MOTION_ANGLE_SIGNS, MOTION_EULER_ORDER, MOTION_LEG_DEFAULT, MOTION_MM_PER_UNIT, MOTION_OFFSET_SIGNS, MOTION_TRAVEL_DEFAULT } from './motionChannels';

export type MotionEulerOrder = 'XYZ' | 'XZY' | 'YXZ' | 'YZX' | 'ZXY' | 'ZYX';

export interface MotionTravel {
  pitchDeg: number;
  yawDeg: number;
  rollDeg: number;
  /** 基准系位移软限位，对应协议 DO[4]/DO[5]/DO[6] 的 x / y / z。 */
  xMm: number;
  yMm: number;
  zMm: number;
  angleDeg: number;
}

export interface MotionLegSpec {
  strokeMinMm: number;
  strokeMaxMm: number;
}

export interface MotionConfig {
  /** 姿态旋转顺序（偏航位于最外层时为 YXZ）。 */
  eulerOrder: MotionEulerOrder;
  mmPerUnit: number;
  travel: MotionTravel;
  leg: MotionLegSpec;
  /** command: 三维视图由 DO 指令驱动；feedback: 由 AD 实际反馈驱动。 */
  poseSource: 'command' | 'feedback';
  /** 通道号（语义名 → 通道号）。 */
  channels: Record<string, number>;
  angleSigns: Record<string, string>;
  offsetSigns: Record<string, string>;
}

const EULER_ORDERS: readonly MotionEulerOrder[] = ['XYZ', 'XZY', 'YXZ', 'YZX', 'ZXY', 'ZYX'];

function asRecord(value: unknown): Record<string, unknown> | null {
  return value && typeof value === 'object' ? (value as Record<string, unknown>) : null;
}

function finiteNumber(value: unknown, fallback: number): number {
  const parsed = Number(value);
  return Number.isFinite(parsed) ? parsed : fallback;
}

function num(record: Record<string, unknown> | null, key: string, fallback: number): number {
  return record ? finiteNumber(record[key], fallback) : fallback;
}

function defaultChannels(): Record<string, number> {
  return {
    duration_ms: 0,
    pitch: 1,
    yaw: 2,
    roll: 3,
    x: 4,
    y: 5,
    z: 6,
    angle: 7,
    speed_level: 8,
    reset: 9,
    emergency_stop: 10,
    motion_enable: 11,
  };
}

export function defaultMotionConfig(): MotionConfig {
  return {
    eulerOrder: MOTION_EULER_ORDER,
    mmPerUnit: MOTION_MM_PER_UNIT,
    travel: { ...MOTION_TRAVEL_DEFAULT, angleDeg: 360 },
    leg: { ...MOTION_LEG_DEFAULT },
    poseSource: 'command',
    channels: defaultChannels(),
    angleSigns: { ...MOTION_ANGLE_SIGNS },
    offsetSigns: { ...MOTION_OFFSET_SIGNS },
  };
}

/**
 * 从 capabilities 解析三维视图配置。接受任意形状（capabilities 在网络边界上是 unknown），
 * 任何字段缺失/非法都回落到默认值，绝不抛异常。
 */
export function motionConfigFromCapabilities(capabilities: unknown): MotionConfig {
  const base = defaultMotionConfig();
  const capabilitiesRecord = asRecord(capabilities);
  const motion = asRecord(capabilitiesRecord?.motion);
  if (!motion) {
    return base;
  }

  const travelRecord = asRecord(motion.travel);
  const legRecord = asRecord(motion.leg);
  const channelsRecord = asRecord(motion.channels);
  const angleSignsRecord = asRecord(motion.angle_signs);
  const offsetSignsRecord = asRecord(motion.offset_signs);

  const eulerCandidate = typeof motion.euler_order === 'string' ? (motion.euler_order as MotionEulerOrder) : null;
  const eulerOrder = eulerCandidate && EULER_ORDERS.includes(eulerCandidate) ? eulerCandidate : base.eulerOrder;

  const poseSourceCandidate = motion.pose_source === 'feedback' ? 'feedback' : 'command';

  const channels = { ...base.channels };
  if (channelsRecord) {
    for (const [key, value] of Object.entries(channelsRecord)) {
      const parsed = Number(value);
      if (Number.isInteger(parsed) && parsed >= 0) {
        channels[key] = parsed;
      }
    }
  }

  const legMin = Math.max(0, num(legRecord, 'stroke_min_mm', base.leg.strokeMinMm));
  const legMax = Math.max(legMin + 1, num(legRecord, 'stroke_max_mm', base.leg.strokeMaxMm));

  const angleSigns = { ...base.angleSigns };
  if (angleSignsRecord) {
    for (const [key, value] of Object.entries(angleSignsRecord)) {
      if (typeof value === 'string') angleSigns[key] = value;
    }
  }

  const offsetSigns = { ...base.offsetSigns };
  if (offsetSignsRecord) {
    for (const [key, value] of Object.entries(offsetSignsRecord)) {
      if (typeof value === 'string') offsetSigns[key] = value;
    }
  }

  return {
    eulerOrder,
    mmPerUnit: Math.max(1, num(motion, 'mm_per_unit', base.mmPerUnit)),
    travel: {
      pitchDeg: Math.max(1, num(travelRecord, 'pitch_deg', base.travel.pitchDeg)),
      yawDeg: Math.max(1, num(travelRecord, 'yaw_deg', base.travel.yawDeg)),
      rollDeg: Math.max(1, num(travelRecord, 'roll_deg', base.travel.rollDeg)),
      xMm: Math.max(1, num(travelRecord, 'x_mm', base.travel.xMm)),
      yMm: Math.max(1, num(travelRecord, 'y_mm', base.travel.yMm)),
      zMm: Math.max(1, num(travelRecord, 'z_mm', base.travel.zMm)),
      angleDeg: Math.max(1, num(travelRecord, 'angle_deg', base.travel.angleDeg)),
    },
    leg: { strokeMinMm: legMin, strokeMaxMm: legMax },
    poseSource: poseSourceCandidate,
    channels,
    angleSigns,
    offsetSigns,
  };
}
