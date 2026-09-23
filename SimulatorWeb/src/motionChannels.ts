// 动感平台通道语义与三维视图约定的单一来源。
// 依据 docs/动感平台统一通道协议约定.md §3，通道号与名称必须与插件 capabilities 一致。
// 三维视图与动感平台面板都从这里取通道号，避免出现第二份硬编码。

export interface MotionChannelSpec {
    /** 中文显示名 */
    label: string;
    /** ascii 语义名，与协议/事件字段一致 */
    name: string;
    channel: number;
    unit?: string;
    min?: number;
    max?: number;
    step?: number;
    note?: string;
}

/** 核心姿态输出 DO[0..7] */
export const MOTION_POSE_OUTPUTS: readonly MotionChannelSpec[] = [
    { label: '执行周期', name: 'duration_ms', channel: 0, unit: '毫秒', min: 0, max: 10000, step: 100 },
    { label: '俯仰角', name: 'pitch', channel: 1, unit: '度', min: -1000, max: 1000, step: 10 },
    { label: '偏航角', name: 'yaw', channel: 2, unit: '度', min: -1000, max: 1000, step: 10 },
    { label: '横滚角', name: 'roll', channel: 3, unit: '度', min: -1000, max: 1000, step: 10 },
    { label: 'X 向位移', name: 'x', channel: 4, unit: '毫米', min: -1000, max: 1000, step: 10 },
    { label: 'Y 向位移', name: 'y', channel: 5, unit: '毫米', min: -1000, max: 1000, step: 10 },
    { label: 'Z 向位移', name: 'z', channel: 6, unit: '毫米', min: -1000, max: 1000, step: 10 },
    { label: '转台角度', name: 'angle', channel: 7, unit: '度', min: -1000, max: 1000, step: 10 },
];

/** 公共控制输出 DO[8..11] */
export const MOTION_CONTROL_OUTPUTS: readonly MotionChannelSpec[] = [
    { label: '速度级别', name: 'speed_level', channel: 8, min: 0, max: 1000, step: 10 },
    { label: '平台复位', name: 'reset', channel: 9, min: 0, max: 1, step: 1 },
    { label: '急停', name: 'emergency_stop', channel: 10, min: 0, max: 1, step: 1 },
    { label: '运动使能', name: 'motion_enable', channel: 11, min: 0, max: 1, step: 1 },
];

/** 环境特效输出 DO[16..22] */
export const MOTION_EFFECT_OUTPUTS: readonly MotionChannelSpec[] = [
    { label: '喷水', name: 'water', channel: 16 },
    { label: '飘雪', name: 'snow', channel: 17 },
    { label: '风效', name: 'wind', channel: 18 },
    { label: '烟雾', name: 'fog', channel: 19 },
    { label: '热风', name: 'hot', channel: 20 },
    { label: '闪电/爆闪', name: 'light', channel: 21 },
    { label: '震动辅助', name: 'vibrate', channel: 22 },
];

/** 安全与运行态输入 DI[0..7] */
export const MOTION_STATUS_INPUTS: readonly MotionChannelSpec[] = [
    { label: '系统就绪', name: 'system_ready', channel: 0, note: '可接受运动/特效命令' },
    { label: '运动已使能', name: 'motion_enabled', channel: 1, note: '运动控制已启用' },
    { label: '特效已使能', name: 'effect_enabled', channel: 2, note: '环境特效已启用' },
    { label: '急停激活', name: 'emergency_active', channel: 3, note: '急停回路触发' },
    { label: '存在告警', name: 'alarm_active', channel: 4, note: '当前存在告警' },
    { label: '存在故障', name: 'fault_active', channel: 5, note: '当前存在故障' },
    { label: '已回零', name: 'homed', channel: 6, note: '已复位到初始态' },
    { label: '执行中', name: 'busy', channel: 7, note: '当前有动作正在执行' },
];

/** 机构过程状态输入 DI[32..52] */
export const MOTION_MECH_STATUS_INPUTS: readonly MotionChannelSpec[] = [
    { label: '安全带已锁止', name: 'seat_belt_locked', channel: 32 },
    { label: '压杆已下压', name: 'lap_bar_down_done', channel: 33 },
    { label: '压杆已抬起', name: 'lap_bar_up_done', channel: 34 },
    { label: '门已全开', name: 'door_opened', channel: 35 },
    { label: '门已全关', name: 'door_closed', channel: 36 },
    { label: '门打开中', name: 'door_opening', channel: 37 },
    { label: '门关闭中', name: 'door_closing', channel: 38 },
    { label: '机构运动中', name: 'mech_moving', channel: 39 },
    { label: '联锁满足', name: 'interlock_ok', channel: 46 },
    { label: '小车在演示位', name: 'carrier_at_presentation', channel: 48 },
    { label: '小车在初始位', name: 'carrier_at_parked', channel: 49 },
    { label: '小车前进中', name: 'carrier_moving_to_presentation', channel: 50 },
    { label: '小车回退中', name: 'carrier_moving_to_parked', channel: 51 },
    { label: '小车保持中', name: 'carrier_holding', channel: 52 },
];

/** 过程量反馈 AD */
export const MOTION_ANALOG_INPUTS: readonly MotionChannelSpec[] = [
    { label: '实际俯仰角', name: 'actual_pitch', channel: 0, unit: '度' },
    { label: '实际偏航角', name: 'actual_yaw', channel: 1, unit: '度' },
    { label: '实际横滚角', name: 'actual_roll', channel: 2, unit: '度' },
    { label: '实际 X 位移', name: 'actual_x', channel: 3, unit: '毫米' },
    { label: '实际 Y 位移', name: 'actual_y', channel: 4, unit: '毫米' },
    { label: '实际 Z 位移', name: 'actual_z', channel: 5, unit: '毫米' },
    { label: '实际转台角度', name: 'actual_angle', channel: 6, unit: '度' },
    { label: '实际速度', name: 'actual_speed', channel: 7 },
    { label: '运动进度', name: 'motion_progress', channel: 8, unit: '%' },
    { label: '运动错误码', name: 'motion_error_code', channel: 9, unit: 'int' },
    { label: '门开合百分比', name: 'door_position_percent', channel: 16, unit: '%' },
    { label: '门角度反馈', name: 'door_angle', channel: 17, unit: '度' },
    { label: '压杆位置百分比', name: 'lap_bar_position_percent', channel: 18, unit: '%' },
    { label: '小车位置百分比', name: 'carrier_position_percent', channel: 22, unit: '%' },
];

/** 按语义名取通道号，供三维视图等处使用。 */
export function motionChannelOf(name: string): number {
    const found = [...MOTION_POSE_OUTPUTS, ...MOTION_CONTROL_OUTPUTS, ...MOTION_EFFECT_OUTPUTS, ...MOTION_STATUS_INPUTS, ...MOTION_MECH_STATUS_INPUTS, ...MOTION_ANALOG_INPUTS].find((spec) => spec.name === name);
    return found ? found.channel : -1;
}

// ---------------------------------------------------------------------------
// 三维视图约定
//
// 协议只规定了 pitch/yaw/roll 的工程量与单位，未规定旋转顺序、正负方向与
// 水平轴的朝向。以下三条是 Simulator 三维视图的约定，改动会直接改变模型
// 动作方向，必须与 Config/Simulator/README.md 保持同步。
// ---------------------------------------------------------------------------

/** 偏航为最外层的旋转顺序（等价于先横滚、再俯仰、最后偏航）。 */
export const MOTION_EULER_ORDER = 'YXZ' as const;

/** 姿态正方向：+pitch 抬头、+yaw 左转、+roll 右侧下沉。 */
export const MOTION_ANGLE_SIGNS = { pitch: '+抬头', yaw: '+左转', roll: '+右侧下沉' } as const;

/** 位移正方向：+x 向右、+y 向前、+z 上升。 */
export const MOTION_OFFSET_SIGNS = { x: '+向右', y: '+向前', z: '+上升' } as const;

/**
 * 三维视图比例尺与行程上限的兜底默认值。
 * 运行时以插件 capabilities 的 `motion` 块下发值为准（见 motionConfig.ts），
 * 此表仅在 capabilities 缺失（离线页面/旧版插件）时生效。
 * 真实设备行程确定后应改由插件 config.ini 下发，无需改前端。
 */
export const MOTION_TRAVEL_DEFAULT = {
    pitchDeg: 30,
    yawDeg: 30,
    rollDeg: 30,
    xMm: 300,
    yMm: 300,
    zMm: 300,
} as const;

/** 电缸行程范围的兜底默认值（mm，信息展示用）。 */
export const MOTION_LEG_DEFAULT = {
    strokeMinMm: 250,
    strokeMaxMm: 1400,
} as const;

/**
 * 毫米 → 三维场景单位的兜底比例尺（1 单位 = 1000 毫米 = 1 米）。
 * 运行时以 capabilities 的 `motion.mm_per_unit` 为准；此值必须与机构几何一致，
 * 否则几百毫米的行程会相对几米的平台被放大成不合理位移。
 */
export const MOTION_MM_PER_UNIT = 1000;
