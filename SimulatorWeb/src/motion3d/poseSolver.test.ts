// 平台位姿语义护栏：位移在基准系、旋转为 YXZ（偏航最外层）。
//
// 这些断言按 platformScene 的实际层级（carrier → slide → turntable → cylinders）
// 复现场景图合成，并与「主流平台位姿定义」逐点比对：
//     p_world = t + R · p_body,  R = Ry(yaw+angle) · Rx(pitch) · Rz(-roll)
// 层级顺序、参考系、正方向任何一处改错都会在这里失败。

import { describe, expect, it } from 'vitest';
import { Euler, Matrix4, Object3D, Quaternion, Vector3 } from 'three';
import { solvePlatformPose, type PoseChannels } from './poseSolver';

const MM_PER_UNIT = 1000;
const PLATFORM_REST_Y = 1.56;
const OPTS = { mmPerUnit: MM_PER_UNIT, platformRestY: PLATFORM_REST_Y };
const DEG = Math.PI / 180;

function pose(partial: Partial<PoseChannels> = {}): PoseChannels {
    return { pitchDeg: 0, yawDeg: 0, rollDeg: 0, xMm: 0, yMm: 0, zMm: 0, angleDeg: 0, ...partial };
}

/** 复现 platformScene 的级间关系：carrier → slide → turntable → cylinders。 */
function buildChain(p: PoseChannels): Object3D {
    const t = solvePlatformPose(p, OPTS);
    const carrier = new Object3D();

    const slide = new Object3D();
    slide.position.set(t.translation[0], t.translation[1], t.translation[2]);
    carrier.add(slide);

    const turntable = new Object3D();
    turntable.rotation.y = t.turntableYaw;
    slide.add(turntable);

    const cylinders = new Object3D();
    cylinders.rotation.order = 'YXZ';
    cylinders.position.set(0, t.platformRise, 0);
    cylinders.rotation.set(t.platformEuler[0], t.platformEuler[1], t.platformEuler[2]);
    turntable.add(cylinders);

    carrier.updateMatrixWorld(true);
    return cylinders;
}

/** 主流定义：p_world = t + R · p_body。 */
function mainstreamMatrix(p: PoseChannels): Matrix4 {
    const scale = 1 / MM_PER_UNIT;
    const translation = new Vector3(p.xMm * scale, PLATFORM_REST_Y + p.zMm * scale, -p.yMm * scale);
    const rotation = new Quaternion().setFromEuler(
        new Euler(p.pitchDeg * DEG, (p.yawDeg + p.angleDeg) * DEG, -p.rollDeg * DEG, 'YXZ'),
    );
    return new Matrix4().compose(translation, rotation, new Vector3(1, 1, 1));
}

function worldPoint(node: Object3D, x: number, y: number, z: number): Vector3 {
    return new Vector3(x, y, z).applyMatrix4(node.matrixWorld);
}

function worldDirection(node: Object3D, x: number, y: number, z: number): Vector3 {
    return worldPoint(node, x, y, z).sub(worldPoint(node, 0, 0, 0));
}

describe('平台位姿语义', () => {
    it('整链合成与主流定义 p_world = t + R·p_body 完全一致', () => {
        const p = pose({ pitchDeg: 20, yawDeg: 90, rollDeg: -15, xMm: 300, yMm: -200, zMm: 150, angleDeg: 30 });
        const node = buildChain(p);
        const expected = mainstreamMatrix(p);
        const samples: Array<[number, number, number]> = [
            [0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 1], [-1, 0.5, 0.68], [0.85, 0.8, -1.1],
        ];
        for (const [x, y, z] of samples) {
            const got = worldPoint(node, x, y, z);
            const want = new Vector3(x, y, z).applyMatrix4(expected);
            expect(got.x).toBeCloseTo(want.x, 6);
            expect(got.y).toBeCloseTo(want.y, 6);
            expect(got.z).toBeCloseTo(want.z, 6);
        }
    });

    it('位移表达在基准系：yaw 不改变位移方向', () => {
        const noYaw = worldPoint(buildChain(pose({ xMm: 300, yMm: 200 })), 0, 0, 0);
        const withYaw = worldPoint(buildChain(pose({ xMm: 300, yMm: 200, yawDeg: 90 })), 0, 0, 0);
        // 协议 +x 向右 → 场景 +X；+y 向前 → 场景 -Z
        expect(noYaw.x).toBeCloseTo(0.3, 6);
        expect(noYaw.z).toBeCloseTo(-0.2, 6);
        // 偏航 90° 后位移方向不变（若位移在机体系，这里会整体转 90°）
        expect(withYaw.x).toBeCloseTo(noYaw.x, 6);
        expect(withYaw.z).toBeCloseTo(noYaw.z, 6);
    });

    it('旋转顺序为 YXZ：偏航 90° 后抬头方向倒向世界 +X', () => {
        const up = worldDirection(buildChain(pose({ pitchDeg: 20, yawDeg: 90 })), 0, 1, 0).normalize();
        expect(up.x).toBeCloseTo(Math.sin(20 * DEG), 6);
        expect(up.y).toBeCloseTo(Math.cos(20 * DEG), 6);
        // 若偏航被放在最内层（旧实现），法线会倒向 +Z，这里会得到约 0.34
        expect(Math.abs(up.z)).toBeLessThan(1e-9);
    });

    it('符号约定：+pitch 抬头、+roll 右侧下沉、+z 上升', () => {
        const nose = worldDirection(buildChain(pose({ pitchDeg: 10 })), 0, 0, -1).normalize();
        expect(nose.y).toBeGreaterThan(0);

        const right = worldDirection(buildChain(pose({ rollDeg: 10 })), 1, 0, 0).normalize();
        expect(right.y).toBeLessThan(0);

        const origin = worldPoint(buildChain(pose({ zMm: 150 })), 0, 0, 0);
        expect(origin.y).toBeCloseTo(PLATFORM_REST_Y + 0.15, 6);
    });

    it('yaw 与 angle 同轴叠加', () => {
        const byYaw = worldDirection(buildChain(pose({ yawDeg: 30 })), 0, 0, -1);
        const byAngle = worldDirection(buildChain(pose({ angleDeg: 30 })), 0, 0, -1);
        expect(byYaw.x).toBeCloseTo(byAngle.x, 6);
        expect(byYaw.z).toBeCloseTo(byAngle.z, 6);
    });
});
