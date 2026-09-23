import { describe, expect, it } from 'vitest';
import { defaultMotionConfig, motionConfigFromCapabilities } from '../motionConfig';
import { MOTION_TRAVEL_DEFAULT } from '../motionChannels';

describe('motionConfigFromCapabilities', () => {
  it('capabilities 缺失时返回默认配置', () => {
    const config = motionConfigFromCapabilities(undefined);
    expect(config.poseSource).toBe('command');
    expect(config.travel.pitchDeg).toBe(MOTION_TRAVEL_DEFAULT.pitchDeg);
    expect(config.channels.pitch).toBe(1);
    expect(config.channels.motion_enable).toBe(11);
    expect(config.leg.strokeMinMm).toBeLessThan(config.leg.strokeMaxMm);
  });

  it('解析插件下发的 motion 块', () => {
    const config = motionConfigFromCapabilities({
      motion: {
        euler_order: 'ZYX',
        mm_per_unit: 50,
        pose_source: 'feedback',
        travel: { pitch_deg: 12, yaw_deg: 13, roll_deg: 14, x_mm: 100, y_mm: 110, z_mm: 120, angle_deg: 180 },
        leg: { stroke_min_mm: 300, stroke_max_mm: 900 },
        channels: { pitch: 21, yaw: 22 },
      },
    });
    expect(config.eulerOrder).toBe('ZYX');
    expect(config.mmPerUnit).toBe(50);
    expect(config.poseSource).toBe('feedback');
    expect(config.travel).toEqual({ pitchDeg: 12, yawDeg: 13, rollDeg: 14, xMm: 100, yMm: 110, zMm: 120, angleDeg: 180 });
    expect(config.leg).toEqual({ strokeMinMm: 300, strokeMaxMm: 900 });
    expect(config.channels.pitch).toBe(21);
    expect(config.channels.yaw).toBe(22);
    // 未覆盖的通道保持默认
    expect(config.channels.roll).toBe(3);
  });

  it('非法字段回落到默认值而不是抛异常', () => {
    const config = motionConfigFromCapabilities({
      motion: {
        euler_order: 'NOPE',
        mm_per_unit: 'abc',
        pose_source: 'weird',
        travel: { pitch_deg: 'x' },
        leg: { stroke_min_mm: 900, stroke_max_mm: 100 },
        channels: { pitch: -5, yaw: 'z' },
      },
    });
    expect(config.eulerOrder).toBe(defaultMotionConfig().eulerOrder);
    expect(config.mmPerUnit).toBe(defaultMotionConfig().mmPerUnit);
    expect(config.poseSource).toBe('command');
    expect(config.travel.pitchDeg).toBe(MOTION_TRAVEL_DEFAULT.pitchDeg);
    // stroke_max 至少比 min 大 1
    expect(config.leg.strokeMaxMm).toBeGreaterThan(config.leg.strokeMinMm);
    expect(config.channels.pitch).toBe(1);
    expect(config.channels.yaw).toBe(2);
  });
});
