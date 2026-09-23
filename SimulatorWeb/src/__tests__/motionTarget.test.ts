import { describe, expect, it } from 'vitest';
import type { SimulatorIoSnapshot } from '../types';
import { motionTargetFromSnapshot } from '../motion3d/motionTarget';
import { motionChannelOf } from '../motionChannels';

function emptyIo(): SimulatorIoSnapshot {
  return {
    counts: { do: 256, di: 256, ad: 256 },
    do: new Array(256).fill(0),
    di: new Array(256).fill(0),
    ad: new Array(256).fill(0),
  };
}

describe('motionTargetFromSnapshot', () => {
  it('空快照返回静止目标态', () => {
    const target = motionTargetFromSnapshot(null);
    expect(target.pitchDeg).toBe(0);
    expect(target.angleDeg).toBe(0);
    expect(target.status.emergencyActive).toBe(false);
    expect(target.effects.active.wind).toBe(false);
  });

  it('默认按 DO 指令驱动姿态，含转台角度 DO[7]', () => {
    const io = emptyIo();
    io.do[motionChannelOf('pitch')] = 20;
    io.do[motionChannelOf('angle')] = 45;
    io.do[motionChannelOf('speed_level')] = 3;
    const target = motionTargetFromSnapshot(io);
    expect(target.pitchDeg).toBe(20);
    expect(target.angleDeg).toBe(45);
    expect(target.status.speedLevel).toBe(3);
  });

  it('poseSource=feedback 时改用 AD 实际反馈值', () => {
    const io = emptyIo();
    io.do[motionChannelOf('pitch')] = 20;
    io.ad[motionChannelOf('actual_pitch')] = 5;
    io.ad[motionChannelOf('actual_angle')] = -10;
    const target = motionTargetFromSnapshot(io, { poseSource: 'feedback' });
    expect(target.pitchDeg).toBe(5);
    expect(target.angleDeg).toBe(-10);
  });

  it('运动状态优先取 snapshot.motion', () => {
    const io = emptyIo();
    io.do[motionChannelOf('motion_enable')] = 1;
    const target = motionTargetFromSnapshot(io, {
      motion: {
        enabled: false,
        emergency: true,
        alarm: false,
        fault: false,
        pitch: 0, yaw: 0, roll: 0, x: 0, y: 0, z: 0, angle: 0, speed_level: 0,
      },
    });
    expect(target.status.motionEnabled).toBe(false);
    expect(target.status.emergencyActive).toBe(true);
  });

  // ---- ABI v2: do_f 浮点无损 (预览即所播) ----

  it('do_f 存在时优先用浮点无损值，而不是整型投影', () => {
    const io = emptyIo();
    io.do[motionChannelOf('pitch')] = -12; // 整型投影 (已被量化)
    io.do_f = new Array(256).fill(0);
    io.do_f[motionChannelOf('pitch')] = -11.6; // 浮点无损
    io.do_f[motionChannelOf('angle')] = 45.25;
    const target = motionTargetFromSnapshot(io);
    expect(target.pitchDeg).toBe(-11.6);
    expect(target.angleDeg).toBe(45.25);
  });

  it('do_f 缺失时回落到整型 do (老插件兼容)', () => {
    const io = emptyIo();
    io.do[motionChannelOf('pitch')] = -12;
    expect(io.do_f).toBeUndefined();
    const target = motionTargetFromSnapshot(io);
    expect(target.pitchDeg).toBe(-12);
  });

  it('do_f 为空数组时也回落 do (不把姿态读成 0)', () => {
    const io = emptyIo();
    io.do[motionChannelOf('pitch')] = 7;
    io.do_f = [];
    const target = motionTargetFromSnapshot(io);
    expect(target.pitchDeg).toBe(7);
  });

  it('poseSource=feedback 时忽略 do_f，仍用 AD 反馈', () => {
    const io = emptyIo();
    io.do_f = new Array(256).fill(0);
    io.do_f[motionChannelOf('pitch')] = -11.6;
    io.ad[motionChannelOf('actual_pitch')] = 5;
    const target = motionTargetFromSnapshot(io, { poseSource: 'feedback' });
    expect(target.pitchDeg).toBe(5);
  });
});

describe('基础信号控制类映射', () => {
  it('DI[0..7] / DO[8] 映射到 status', () => {
    const io = emptyIo();
    io.di[motionChannelOf('system_ready')] = 1;
    io.di[motionChannelOf('motion_enabled')] = 1;
    io.di[motionChannelOf('emergency_active')] = 1;
    io.di[motionChannelOf('fault_active')] = 1;
    io.di[motionChannelOf('homed')] = 1;
    io.di[motionChannelOf('busy')] = 1;
    io.do[motionChannelOf('speed_level')] = 500;
    io.ad[motionChannelOf('motion_progress')] = 40;

    const target = motionTargetFromSnapshot(io);
    expect(target.status.systemReady).toBe(true);
    expect(target.status.motionEnabled).toBe(true);
    expect(target.status.emergencyActive).toBe(true);
    expect(target.status.faultActive).toBe(true);
    expect(target.status.homed).toBe(true);
    expect(target.status.busy).toBe(true);
    expect(target.status.speedRatio).toBeCloseTo(0.5, 5);
    expect(target.status.motionProgress).toBeCloseTo(0.4, 5);
  });

  it('特效按 DI[16..22] 实际状态 + AD[32..36] 强度映射', () => {
    const io = emptyIo();
    io.di[motionChannelOf('wind')] = 1;
    io.ad[33] = 60; // wind_level
    io.di[motionChannelOf('water')] = 1; // water_level 走 AD[32]，此处为 0 → 但开关为真

    const target = motionTargetFromSnapshot(io);
    expect(target.effects.active.wind).toBe(true);
    expect(target.effects.levels.wind).toBeCloseTo(0.6, 5);
    expect(target.effects.active.water).toBe(true);
    expect(target.effects.active.snow).toBe(false);
  });
});
