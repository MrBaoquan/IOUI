import { describe, expect, it } from 'vitest';
import { Euler, Matrix4, Quaternion, Vector3 } from 'three';
import type { SimulatorIoSnapshot } from '../types';
import { ROD_BASE_ATTACH_Y, ROD_BASE_CORNERS, ROD_PLATE_ATTACH_Y, ROD_PLATE_CORNERS, computeRodTransform } from './rodKinematics';
import { motionTargetFromSnapshot } from './motionTarget';
import { motionChannelOf, MOTION_LEG_DEFAULT, MOTION_MM_PER_UNIT, MOTION_TRAVEL_DEFAULT } from '../motionChannels';

const DEG = Math.PI / 180;
const PLATFORM_REST_Y = 1.56;

/** 复现 platformScene 中的平台位姿 → 载具坐标系变换。 */
function platformMatrix(pitchDeg: number, rollDeg: number, heaveMm: number): Matrix4 {
    const rotation = new Quaternion().setFromEuler(new Euler(pitchDeg * DEG, 0, -rollDeg * DEG, 'YXZ'));
    return new Matrix4().compose(new Vector3(0, PLATFORM_REST_Y + heaveMm / MOTION_MM_PER_UNIT, 0), rotation, new Vector3(1, 1, 1));
}

function solveAll(matrix: Matrix4): Array<{ length: number; position: Vector3; direction: Vector3 }> {
    return ROD_BASE_CORNERS.map(([baseX, baseZ], index) => {
        const [plateX, plateZ] = ROD_PLATE_CORNERS[index];
        const baseCorner = new Vector3(baseX, ROD_BASE_ATTACH_Y, baseZ);
        const plateCorner = new Vector3(plateX, ROD_PLATE_ATTACH_Y, plateZ).applyMatrix4(matrix);
        const position = new Vector3();
        const quaternion = new Quaternion();
        const length = computeRodTransform(baseCorner, plateCorner, position, quaternion);
        return { length, position, direction: new Vector3(0, 1, 0).applyQuaternion(quaternion) };
    });
}

describe('computeRodTransform', () => {
    it('水平平台下四根杆等长且垂直', () => {
        const rods = solveAll(platformMatrix(0, 0, 0));
        expect(rods).toHaveLength(4);
        const reference = rods[0].length;
        for (const rod of rods) {
            expect(rod.length).toBeCloseTo(reference, 6);
            expect(rod.direction.y).toBeCloseTo(1, 6);
            expect(Math.abs(rod.direction.x)).toBeLessThan(1e-6);
            expect(Math.abs(rod.direction.z)).toBeLessThan(1e-6);
        }
    });

    it('杆件中点是支点与平台角点的中点，且方向指向平台角点', () => {
        const matrix = platformMatrix(12, -8, 0);
        ROD_BASE_CORNERS.forEach(([baseX, baseZ], index) => {
            const [plateX, plateZ] = ROD_PLATE_CORNERS[index];
            const baseCorner = new Vector3(baseX, ROD_BASE_ATTACH_Y, baseZ);
            const plateCorner = new Vector3(plateX, ROD_PLATE_ATTACH_Y, plateZ).applyMatrix4(matrix);
            const position = new Vector3();
            const quaternion = new Quaternion();
            const length = computeRodTransform(baseCorner, plateCorner, position, quaternion);

            const expectedMid = baseCorner.clone().add(plateCorner).multiplyScalar(0.5);
            expect(position.distanceTo(expectedMid)).toBeLessThan(1e-6);

            const expectedDirection = plateCorner.clone().sub(baseCorner).normalize();
            const actualDirection = new Vector3(0, 1, 0).applyQuaternion(quaternion);
            expect(actualDirection.distanceTo(expectedDirection)).toBeLessThan(1e-6);

            expect(length).toBeCloseTo(baseCorner.distanceTo(plateCorner), 6);
        });
    });

    it('抬头（+pitch）时车头侧杆件伸长、车尾侧缩短', () => {
        // 平台局部 -Z 为车头方向（ROD_PLATE_CORNERS 前两点 z = -1.0）
        const rods = solveAll(platformMatrix(15, 0, 0));
        const front = Math.min(rods[0].length, rods[1].length);
        const rear = Math.min(rods[2].length, rods[3].length);
        expect(front).toBeGreaterThan(rear);
    });

    it('右侧下沉（+roll）时右侧杆件缩短、左侧伸长', () => {
        // 平台局部 +X 为右侧（ROD_PLATE_CORNERS 第 2、3 点 x = +1.55）
        const rods = solveAll(platformMatrix(0, 15, 0));
        const right = Math.min(rods[1].length, rods[2].length);
        const left = Math.min(rods[0].length, rods[3].length);
        expect(right).toBeLessThan(left);
    });

    it('上升时四根杆同时变长', () => {
        const level = solveAll(platformMatrix(0, 0, 0));
        const raised = solveAll(platformMatrix(0, 0, 200));
        for (let index = 0; index < 4; index += 1) {
            expect(raised[index].length).toBeGreaterThan(level[index].length);
        }
    });

    it('角点重合时返回零长且姿态为单位四元数', () => {
        const corner = new Vector3(1, 2, 3);
        const position = new Vector3(9, 9, 9);
        const quaternion = new Quaternion(1, 0, 0, 0).normalize();
        const length = computeRodTransform(corner.clone(), corner.clone(), position, quaternion);
        expect(length).toBe(0);
        expect(position.distanceTo(corner)).toBe(0);
        expect(quaternion.angleTo(new Quaternion())).toBeLessThan(1e-9);
    });
});

describe('motionTargetFromSnapshot', () => {
    const emptyIo = (): SimulatorIoSnapshot => ({
        counts: { do: 256, di: 256, ad: 256 },
        do: new Array(256).fill(0),
        di: new Array(256).fill(0),
        ad: new Array(256).fill(0),
    });

    it('空快照返回静止目标态', () => {
        expect(motionTargetFromSnapshot(null).pitchDeg).toBe(0);
        expect(motionTargetFromSnapshot(emptyIo()).zMm).toBe(0);
    });

    it('姿态取 DO，机构取 AD', () => {
        const io = emptyIo();
        io.do[motionChannelOf('pitch')] = 20;
        io.do[motionChannelOf('yaw')] = -7;
        io.do[motionChannelOf('roll')] = 12;
        io.do[motionChannelOf('z')] = 150;
        io.ad[motionChannelOf('door_position_percent')] = 80;
        io.ad[motionChannelOf('lap_bar_position_percent')] = 100;
        io.ad[motionChannelOf('carrier_position_percent')] = 60;

        const target = motionTargetFromSnapshot(io);
        expect(target).toMatchObject({
            pitchDeg: 20,
            yawDeg: -7,
            rollDeg: 12,
            zMm: 150,
            doorPercent: 80,
            lapBarPercent: 100,
            carrierPercent: 60,
        });
    });
});

describe('motionChannelOf', () => {    it('核心姿态通道号符合协议约定', () => {
        expect(motionChannelOf('duration_ms')).toBe(0);
        expect(motionChannelOf('pitch')).toBe(1);
        expect(motionChannelOf('yaw')).toBe(2);
        expect(motionChannelOf('roll')).toBe(3);
        expect(motionChannelOf('z')).toBe(6);
        expect(motionChannelOf('angle')).toBe(7);
    });

    it('机构与反馈通道号符合协议约定', () => {
        expect(motionChannelOf('reset')).toBe(9);
        expect(motionChannelOf('water')).toBe(16);
        expect(motionChannelOf('door_opened')).toBe(35);
        expect(motionChannelOf('carrier_at_presentation')).toBe(48);
        expect(motionChannelOf('door_position_percent')).toBe(16);
        expect(motionChannelOf('carrier_position_percent')).toBe(22);
    });

    it('未知语义名返回 -1', () => {
        expect(motionChannelOf('no_such_channel')).toBe(-1);
    });
});

describe('机构尺度自洽性', () => {
    // 静止态杆长 = 动平台板底 − 电缸顶
    const restRodMm = (PLATFORM_REST_Y + ROD_PLATE_ATTACH_Y - ROD_BASE_ATTACH_Y) * MOTION_MM_PER_UNIT;

    it('静止态电缸长度落在配置行程区间内', () => {
        expect(restRodMm).toBeGreaterThanOrEqual(MOTION_LEG_DEFAULT.strokeMinMm);
        expect(restRodMm).toBeLessThanOrEqual(MOTION_LEG_DEFAULT.strokeMaxMm);
    });

    it('升降软限位后电缸仍在行程区间内', () => {
        const travel = MOTION_TRAVEL_DEFAULT.zMm;
        expect(restRodMm - travel).toBeGreaterThanOrEqual(MOTION_LEG_DEFAULT.strokeMinMm);
        expect(restRodMm + travel).toBeLessThanOrEqual(MOTION_LEG_DEFAULT.strokeMaxMm);
    });

    it('比例尺下行程与平台尺度同量级（不是 100mm/单位）', () => {
        // 平台板宽 2.2 单位在 1000mm/单位下为 2.2m；若比例尺误设为 100，
        // 300mm 升降会被放大成 3 单位（超过平台板宽），明显失真。
        const heaveUnits = MOTION_TRAVEL_DEFAULT.zMm / MOTION_MM_PER_UNIT;
        expect(heaveUnits).toBeLessThan(0.5);
    });
});
