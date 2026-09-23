// 快照 → 三维视图目标态。
//
// 分工：
//   姿态   默认取指令值 DO[1..7]（宿主下发），pose_source=feedback 时取 AD[0..6]
//   机构   取过程量反馈 AD[16]/[18]/[22]
//   基础信号控制类：
//     - 公共控制 DO[8..11]（speed_level / reset / emergency_stop / motion_enable）
//     - 标准离散反馈 DI[0..7]（就绪 / 使能 / 急停 / 告警 / 故障 / 回零 / 执行中）
//     - 环境特效 DO[16..22] 命令、DI[16..22] 实际状态、AD[32..36] 强度

import type { SimulatorIoSnapshot, SimulatorMotionSnapshot } from '../types';
import { motionChannelOf } from '../motionChannels';
import { createIdleTarget, EFFECT_KEYS, type EffectKey, type MotionViewTarget } from './types';

export interface MotionTargetOptions {
  poseSource?: 'command' | 'feedback';
  motion?: SimulatorMotionSnapshot | null;
}

/** 特效 → AD 强度通道（协议 §3.5.2 C）。无标准强度通道的返回 -1。 */
const EFFECT_AD_CHANNEL: Record<EffectKey, number> = {
  water: 32,
  snow: -1,
  wind: 33,
  fog: 34,
  hot: 35,
  light: -1,
  vibrate: 36,
};

function channel(values: readonly number[] | undefined, name: string): number {
  const index = motionChannelOf(name);
  if (index < 0 || !values) {
    return 0;
  }
  const value = Number(values[index] ?? 0);
  return Number.isFinite(value) ? value : 0;
}

function at(values: readonly number[] | undefined, index: number): number {
  const value = Number(values?.[index] ?? 0);
  return Number.isFinite(value) ? value : 0;
}

function ratio(value: number, max: number): number {
  if (!Number.isFinite(value) || max <= 0) return 0;
  return Math.max(0, Math.min(1, value / max));
}

export function motionTargetFromSnapshot(
  io: SimulatorIoSnapshot | null | undefined,
  options: MotionTargetOptions = {},
): MotionViewTarget {
  const target = createIdleTarget();
  if (!io) {
    return target;
  }

  const useFeedback = options.poseSource === 'feedback';
  // V2 精度: 非反馈模式优先用 do_f (浮点无损), 老插件未提供时回落 do (整型, 1 单位量化)。
  // 反馈模式仍走 io.ad (插件未提供浮点 AD)。用长度判断而非仅判存在, 避免半截数组把姿态读成 0。
  const floatPose = !useFeedback && io.do_f && io.do_f.length > 0 ? io.do_f : null;
  const pose = floatPose ?? (useFeedback ? io.ad : io.do);
  const angleSource = floatPose ?? (useFeedback ? io.ad : io.do);

  // 姿态：一律表达在基准（固定）坐标系里。协议 +x 向右、+y 向前、+z 上升。
  target.pitchDeg = channel(pose, useFeedback ? 'actual_pitch' : 'pitch');
  target.yawDeg = channel(pose, useFeedback ? 'actual_yaw' : 'yaw');
  target.rollDeg = channel(pose, useFeedback ? 'actual_roll' : 'roll');
  target.xMm = channel(pose, useFeedback ? 'actual_x' : 'x');
  target.yMm = channel(pose, useFeedback ? 'actual_y' : 'y');
  target.zMm = channel(pose, useFeedback ? 'actual_z' : 'z');
  target.angleDeg = channel(angleSource, useFeedback ? 'actual_angle' : 'angle');

  target.doorPercent = channel(io.ad, 'door_position_percent');
  target.lapBarPercent = channel(io.ad, 'lap_bar_position_percent');
  target.carrierPercent = channel(io.ad, 'carrier_position_percent');

  // ---- 基础信号控制类 ----
  const motion = options.motion;
  const speedLevel = channel(io.do, 'speed_level');
  target.status = {
    systemReady: at(io.di, motionChannelOf('system_ready')) !== 0,
    motionEnabled: motion ? motion.enabled : at(io.di, motionChannelOf('motion_enabled')) !== 0,
    effectEnabled: at(io.di, motionChannelOf('effect_enabled')) !== 0,
    emergencyActive: motion ? motion.emergency : at(io.di, motionChannelOf('emergency_active')) !== 0,
    alarmActive: at(io.di, motionChannelOf('alarm_active')) !== 0,
    faultActive: at(io.di, motionChannelOf('fault_active')) !== 0,
    homed: at(io.di, motionChannelOf('homed')) !== 0,
    busy: at(io.di, motionChannelOf('busy')) !== 0,
    speedLevel,
    speedRatio: ratio(speedLevel, 1000),
    motionProgress: ratio(channel(io.ad, 'motion_progress'), 100),
  };

  const active = {} as Record<EffectKey, boolean>;
  const levels = {} as Record<EffectKey, number>;
  for (const key of EFFECT_KEYS) {
    const diIndex = motionChannelOf(key);
    const isOn = at(io.di, diIndex) !== 0;
    active[key] = isOn;
    const adChannel = EFFECT_AD_CHANNEL[key];
    levels[key] = adChannel >= 0 ? ratio(at(io.ad, adChannel), 100) : isOn ? 1 : 0;
  }
  target.effects = { active, levels };

  return target;
}
