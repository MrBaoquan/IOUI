// 动感平台三维视图（three.js）。
//
// 数据来源分工：
//   姿态   ← DO[1..7]（或 capabilities 声明 pose_source=feedback 时的 AD[0..6]）
//   机构   ← AD[16]/AD[18]/AD[22]，即插件状态机推进出的真实过程量
//   基础信号控制类 ← DO[8..11] / DI[0..7] / DO-DI[16..22] / AD[32..36]
//                    （由 StatusLayer 与 EffectsLayer 表达）
//
// 机构链（自下而上）——按「主流位姿语义」组织：位移在基准系、偏航在最外层。
//   carrier（轨道小车，沿 Z 进/退；轨道属于房间，不随平台动）
//   └─ slide（XY 平移台：基准系水平位移 x DO[4] / y DO[5]）
//      └─ turntable（转台：yaw DO[2] + angle DO[7]，绕基准竖直轴旋转）
//         └─ cylinders（4 根竖直电缸：heave DO[6] / pitch DO[1] / roll DO[3]）
//            └─ plate（动平台板）
//               └─ 座舱（座椅 / 压杆 / 立柱顶棚 / 舱门）——作为刚体整体运动
//
// 由此合成为 R = Ry(yaw) · Rx(pitch) · Rz(-roll)，即欧拉序 YXZ（偏航最外层），
// 与 motionChannels 的 MOTION_EULER_ORDER 及 README 的「偏航为最外层」一致；
// 位移 t 施加在基准系，得到主流平台位姿定义 p_world = t + R · p_body。
// 座舱整体挂在 cylinders 下，平台运动时框架/舱门与座椅不会互相穿透。
//
// 比例尺：1 场景单位 = config.mm_per_unit 毫米（默认 1000，即 1 单位 = 1 米）。
// 静止态电缸长度 ≈ 0.66 m，落在配置的电缸行程区间内并留出升降余量。
//
// 只读，不回写任何通道。渲染侧做指数阻尼，同时吃掉 20Hz 快照间隔与 DO 的 1° 整数量化。

import * as THREE from 'three';
import { RoundedBoxGeometry } from 'three/examples/jsm/geometries/RoundedBoxGeometry.js';
import { RoomEnvironment } from 'three/examples/jsm/environments/RoomEnvironment.js';
import type { InteriorStyle } from './premiumInterior';
import { CinemaProducts, type EquipmentForm } from './cinemaProducts';
import { PlatformBellows } from './platformBellows';
import { MotionSmoother, vibrationOffset } from './motionSmoothing';
import { cinematicEase } from './cameraMotion';
export type { EquipmentForm } from './cinemaProducts';
import { OrbitControls } from 'three/examples/jsm/controls/OrbitControls.js';
import { defaultMotionConfig, type MotionConfig } from '../motionConfig';
import { createIdleTarget, type MotionViewReadout, type MotionViewTarget } from './types';
import { ROD_BASE_ATTACH_Y, ROD_BASE_CORNERS, ROD_PLATE_ATTACH_Y, ROD_PLATE_CORNERS, computeRodTransform } from './rodKinematics';
import { StatusLayer } from './statusLayer';
import { EffectsLayer } from './effectsLayer';
import { RoomLayer, ROOM, type RoomLayout } from './roomLayer';
import { carrierPosition, type VenueMode } from './venueConfig';
import { solvePlatformPose } from './poseSolver';

/** 相机 Z 向跟随小车的系数（<1 保留少量相对位移，维持"在动"的观感）。 */
const CARRIER_CAMERA_FOLLOW = 0.8;

// ---- 机构几何（单位：米，与 rodKinematics 保持一致） ----
const CARRIER_TOP_Y = 0.30;
const BASE_TOP_Y = 0.54;
const CYL_TOP_Y = ROD_BASE_ATTACH_Y; // 0.84
const PLATFORM_REST_Y = 1.56;        // 静止态动平台板中心高度
const PLATE_THICKNESS = 0.12;
const BASE_W = 2.8;
const BASE_D = 2.0;
const PLATE_W = 2.2;
const PLATE_D = 1.5;
// 小车行程：待机位在近端（观众由此上下平台），动作位在远端（面向银幕）。
// 业务上是「车前进到动作位」，而车头为 -Z，所以动作位取 -Z 侧。
const CARRIER_PARKED_Z = 2.6;
const CARRIER_PRESENTATION_Z = -2.6;

// 环境特效装在放映厅里（墙面喷头 / 顶棚飘雪与灯带 / 地面雾口 / 壁挂风机与加热器），
// 不再挂在会随平台移动的 carrier 下面。房间尺寸见 roomLayer.ts 的 ROOM。



export type ScenePreset = 'cinema' | 'studio' | 'inspection';
export type RenderQuality = 'balanced' | 'high';

export type CameraPreset = 'platform' | 'wide' | 'mechanism' | 'side' | 'lounge' | 'screen' | 'audience';

export class PlatformScene {
    private readonly canvas: HTMLCanvasElement;
    private readonly renderer: THREE.WebGLRenderer;
    private readonly scene: THREE.Scene;
    private readonly camera: THREE.PerspectiveCamera;
    private readonly controls: OrbitControls;
    private readonly config: MotionConfig;
    private readonly disposables: Array<{ dispose(): void }> = [];

    private readonly products = new CinemaProducts();
    private readonly bellows = new PlatformBellows();
    private readonly engineeringAids = new THREE.Group();
    private diagnostics = false;
    private equipmentForm: EquipmentForm = 'cinema';
    private roomLayout: RoomLayout = 'premium';
    private venueMode: VenueMode = 'track';
    private readonly trackFurniture = new THREE.Group();
    private readonly carrier = new THREE.Group();
    /** XY 平移级：基准系水平位移，最外层，保证位移不随姿态一起旋转。 */
    private readonly slide = new THREE.Group();
    /** 转台级：yaw + angle，绕基准竖直轴，位于倾斜机构之下（旋转的最外层）。 */
    private readonly turntable = new THREE.Group();
    /** 电缸级：heave / pitch / roll，四根杆件解算的唯一目标帧。 */
    private readonly cylinders = new THREE.Group();
    private readonly rods: THREE.Mesh[] = [];
    private readonly lapBars: THREE.Group[] = [];

    private readonly statusLayer: StatusLayer;
    private readonly effectsLayer: EffectsLayer;
    private readonly effectsRoot = new THREE.Group();
    private readonly room: RoomLayer;

    private readonly current: MotionViewTarget = createIdleTarget();
    private readonly smoother = new MotionSmoother();
    private elapsedMotionMs=0;
    private vibrationLevel=0;
    /** 相机当前已跟随的 Z 偏移，用于按增量同步 camera 与 target。 */
    private cameraFocusZ = 0;
    private cameraPreset: CameraPreset = 'platform';
    private cameraFlight: {elapsed:number;duration:number;from:THREE.Vector3;to:THREE.Vector3;fromTarget:THREE.Vector3;toTarget:THREE.Vector3;fromFov:number;toFov:number} | null=null;
    private quality: RenderQuality = 'balanced';
    private readonly keyLight = new THREE.DirectionalLight(0xffeedc, 2.6);

    constructor(canvas: HTMLCanvasElement, config: MotionConfig = defaultMotionConfig()) {
        this.canvas = canvas;
        this.config = config;
        this.renderer = new THREE.WebGLRenderer({ canvas, antialias: true });
        this.renderer.outputColorSpace = THREE.SRGBColorSpace;
        this.renderer.toneMapping = THREE.ACESFilmicToneMapping;
        this.renderer.toneMappingExposure = 1.15;
        this.renderer.shadowMap.type = THREE.PCFShadowMap;
        this.renderer.setClearColor(0xeef1f0, 1);

        this.scene = new THREE.Scene();
        const generator = new THREE.PMREMGenerator(this.renderer);
        const studioEnvironment = new RoomEnvironment();
        const environment = this.track(generator.fromScene(studioEnvironment, 0.06));
        this.scene.environment = environment.texture;
        this.scene.environmentIntensity = 0.5;
        studioEnvironment.dispose();
        generator.dispose();
        this.camera = new THREE.PerspectiveCamera(45, 1, 0.1, 200);
        // 默认机位：后端(+Z)偏右的 3/4 俯视，取景以**平台**为主体（房间只作背景）。
        // x 必须小于墙面安装梁(|x|≈5.3)，否则近侧那根长梁正好横在相机前面；
        // z 取在厅内、待机位之前，保证近端平台够大、远端动作位也仍清晰。
        this.camera.position.set(5.0, 3.6, 4.8);

        this.controls = new OrbitControls(this.camera, canvas);
        this.controls.target.set(0, 1.3, 0);
        this.controls.enableDamping = true;
        this.controls.dampingFactor = 0.12;
        this.controls.minDistance = 2.5;
        this.controls.maxDistance = 35;
        this.controls.autoRotateSpeed = 0.9;
        this.controls.maxPolarAngle = Math.PI * 0.495;
        this.controls.update();

        this.scene.add(new THREE.HemisphereLight(0xcbdff5, 0x24262b, 0.75));
        const key = this.keyLight;
        key.castShadow = true;
        key.shadow.mapSize.set(2048, 2048);
        key.shadow.camera.left = -9;
        key.shadow.camera.right = 9;
        key.shadow.camera.top = 10;
        key.shadow.camera.bottom = -10;
        key.shadow.camera.near = 0.5;
        key.shadow.camera.far = 35;
        key.shadow.normalBias = 0.035;
        key.shadow.bias = -0.00015;
        key.position.set(6, 11, 7);
        this.scene.add(key);
        const fill = new THREE.DirectionalLight(0xb7d9ff, 1.2);
        fill.position.set(-7, 5, -6);
        this.scene.add(fill);

        // 放映厅：地坪 + 顶棚桁架 + 四角立柱 + 墙面横梁。
        // 环境特效设备（喷头/飘雪机/风机/加热器/雾口/灯带）都安装在这些结构上。
        this.room = new RoomLayer();
        this.scene.add(this.room.group);

        this.buildModel();

        this.statusLayer = new StatusLayer(
            // 灯柱与速度表挂在 cylinders（随平台/座舱运动），坐标已是动平台板局部系；
            // 地面环留在 carrier（基准系）。
            { cabin: this.cylinders, carrier: this.carrier, platform: this.cylinders },
            {
                // 座舱框架已移除，灯柱改立在动平台板右后角
                beacon: { x: PLATE_W / 2 - 0.12, y: PLATE_THICKNESS / 2 + 0.02, z: PLATE_D / 2 - 0.12 },
                // 基准系可平移 ±motion_travel_x/y，环半径要留出这个量才不会被底座压住
                ringRadius: 1.95,
                gauge: { x: PLATE_W / 2 + 0.03, y: 0.35, z: 0.3, height: 0.7 },
            },
        );
        this.setDiagnostics(false);
        // 环境特效挂在场景根节点（而不是 carrier）：设备装在厅里，不随平台移动。
        this.scene.add(this.effectsRoot);
        this.effectsLayer = new EffectsLayer(this.effectsRoot, ROOM);

        // Only opaque architecture and machinery cast shadows; particles and glass do not.
        this.scene.traverse(object => {
            if (object instanceof THREE.Mesh) {
                const materials = Array.isArray(object.material) ? object.material : [object.material];
                object.castShadow = materials.every(material => !material.transparent);
                object.receiveShadow = object.castShadow;
            }
        });
        this.products.batchStatic();
        this.setQuality('balanced');
        this.resize();
    }

    private track<T extends { dispose(): void }>(resource: T): T {
        this.disposables.push(resource);
        return resource;
    }

    private buildModel(): void {
        const railMat = this.track(new THREE.MeshStandardMaterial({ color: 0x717d8a, roughness: 0.85 }));
        const bodyMat = this.track(new THREE.MeshStandardMaterial({ color: 0x29333e, roughness: 0.4, metalness: 0.65 }));
        const frameMat = this.track(new THREE.MeshStandardMaterial({ color: 0x434f5a, roughness: 0.32, metalness: 0.75 }));
        const plateMat = this.track(new THREE.MeshStandardMaterial({ color: 0x596672, roughness: 0.45, metalness: 0.6 }));
        const rodMat = this.track(new THREE.MeshStandardMaterial({ color: 0xe4ebf1, roughness: 0.35, metalness: 0.5 }));
        const barMat = this.track(new THREE.MeshStandardMaterial({ color: 0x303944, roughness: 0.45, metalness: 0.35 }));
        const ringMat = this.track(new THREE.MeshStandardMaterial({ color: 0x9aa7b3, roughness: 0.4, metalness: 0.4 }));
        const frontMat = this.track(new THREE.MeshStandardMaterial({ color: 0xd08a2e, roughness: 0.6 }));

        const box = (w: number, h: number, d: number) => this.track(new RoundedBoxGeometry(w, h, d, 2, Math.min(0.045, w / 5, h / 5, d / 5)));
        const cyl = (r: number, h: number) => this.track(new THREE.CylinderGeometry(r, r, h, 24));

        // 导轨（比原值更窄更浅：太宽太深时会在画面下方形成压住构图的深色斜带）
        const rail = new THREE.Mesh(box(0.34, 0.08, 6.6), railMat);
        rail.position.set(0, 0.04, 0);
        this.trackFurniture.add(rail);
        this.scene.add(this.trackFurniture);

        this.scene.add(this.carrier);

        // 小车底盘
        const chassis = new THREE.Mesh(box(3.2, 0.22, 2.2), bodyMat);
        chassis.position.y = CARRIER_TOP_Y - 0.11;
        this.carrier.add(chassis);

        // 座舱框架刻意**不做**：顶棚与 4 根外围立柱原本只是用于撑起顶棚，
        // 去掉顶棚后它们既无结构意义、又会挡住座椅/压杆状态，因此一并移除。
        // 舱门也不是舱体的一部分——它是房间里的**站台门**（见 roomLayer.ts）。
        // 座舱只剩座椅 + 压杆（都挂 cylinders，仍是一体刚体）。

        // ---- 级间关系（自下而上）----
        // carrier → slide(基准系位移) → turntable(偏航) → cylinders(heave/pitch/roll)
        // 位移放在最外层 → 表达在基准系，不随姿态旋转；
        // 偏航在倾斜机构之外 → 合成旋转为 Ry(yaw)·Rx(pitch)·Rz(-roll)，即欧拉序 YXZ。
        this.carrier.add(this.slide);
        this.slide.add(this.turntable);
        this.turntable.add(this.cylinders);
        this.cylinders.rotation.order = this.config.eulerOrder;

        // 底座（随转台一起旋转）
        const base = new THREE.Mesh(box(BASE_W, BASE_TOP_Y - CARRIER_TOP_Y, BASE_D), bodyMat);
        base.position.y = (CARRIER_TOP_Y + BASE_TOP_Y) / 2;
        this.turntable.add(base);

        // 转台方向指示块：位于底座前缘，偏航时一眼看出转了多少
        const yawTab = new THREE.Mesh(box(0.14, 0.05, 0.3), frontMat);
        yawTab.position.set(0, BASE_TOP_Y + 0.02, -(BASE_D / 2 - 0.2));
        this.engineeringAids.add(yawTab);

        // Machined flange plates, fixing bolts and service panels make the mechanism readable.
        const boltGeo = this.track(new THREE.CylinderGeometry(0.035, 0.035, 0.025, 6));
        for (const [x, z] of ROD_BASE_CORNERS) {
            const flange = new THREE.Mesh(box(0.34, 0.045, 0.34), frameMat);
            flange.position.set(x, BASE_TOP_Y + 0.02, z); this.turntable.add(flange);
            for (const dx of [-0.12, 0.12]) for (const dz of [-0.12, 0.12]) {
                const bolt = new THREE.Mesh(boltGeo, rodMat);
                bolt.position.set(x + dx, BASE_TOP_Y + 0.055, z + dz); this.turntable.add(bolt);
            }
        }
        for (const side of [-1, 1]) {
            const panel = new THREE.Mesh(box(0.02, 0.13, 1.45), frameMat);
            panel.position.set(side * 1.405, 0.415, 0); this.turntable.add(panel);
        }

        // 四根电缸缸体 + 杆件（缸体随转台，杆件按 cylinders 帧解算）
        for (const [x, z] of ROD_BASE_CORNERS) {
            const tube = new THREE.Mesh(cyl(0.10, CYL_TOP_Y - BASE_TOP_Y), frameMat);
            tube.position.set(x, (BASE_TOP_Y + CYL_TOP_Y) / 2, z);
            this.turntable.add(tube);

            const rod = new THREE.Mesh(cyl(0.045, 1), rodMat);
            this.rods.push(rod);
            this.turntable.add(rod);
        }

        // 动平台板（杆件铰接面为板底）
        const plate = new THREE.Mesh(box(PLATE_W, PLATE_THICKNESS, PLATE_D), plateMat);
        plate.position.y = 0;
        this.cylinders.add(plate);

        // 前端方向标识：一个朝车头(-Z)的箭头（两条斜臂拼成 V 形），
        // 让"哪边是前"在任意视角下都能一眼看出。
        const noseGroup = new THREE.Group();
        noseGroup.position.set(0, PLATE_THICKNESS / 2 + 0.02, -PLATE_D / 2 + 0.1);
        const noseArm = (x1: number, z1: number, x2: number, z2: number) => {
            const dx = x2 - x1;
            const dz = z2 - z1;
            const len = Math.hypot(dx, dz);
            const arm = new THREE.Mesh(box(len, 0.05, 0.16), frontMat);
            arm.position.set((x1 + x2) / 2, 0, (z1 + z2) / 2);
            arm.rotation.y = Math.atan2(-dz, dx);
            noseGroup.add(arm);
        };
        noseArm(0, 0.02, 0.5, 0.62);
        noseArm(0, 0.02, -0.5, 0.62);
        // Internal orientation aid is reserved for mechanical inspection.
        noseGroup.visible = false;
        // Direction arrows are omitted from the product exterior.

        // XY 平移台的固定导轨：挂在 carrier（= 基准系），比底座宽出一点才看得见
        for (const z of [-0.5, 0.5]) {
            const guide = new THREE.Mesh(box(3.4, 0.03, 0.05), ringMat);
            guide.position.set(0, CARRIER_TOP_Y, z);
            this.carrier.add(guide);
        }
        for (const x of [-0.7, 0.7]) {
            const guide = new THREE.Mesh(box(0.05, 0.03, 2.5), ringMat);
            guide.position.set(x, CARRIER_TOP_Y + 0.005, 0);
            this.carrier.add(guide);
        }

        // 转台固定参考环：挂在 slide 上（不随转台转），底座在其上旋转，使 yaw/angle 可读
        const turntableRing = new THREE.Mesh(this.track(new THREE.TorusGeometry(1.52, 0.03, 8, 64)), ringMat);
        turntableRing.rotation.x = Math.PI / 2;
        turntableRing.position.y = CARRIER_TOP_Y + 0.02;
        // The circular reference ring was a debugging aid, not a product component.
        turntableRing.visible=false;
        this.slide.add(turntableRing);
        this.turntable.add(this.engineeringAids,this.bellows.mesh);

        this.cylinders.add(this.products.ride, this.products.pod, this.products.liveRow);
        this.turntable.add(this.products.skirts);
        this.scene.add(this.products.auditorium);
        this.lapBars.push(...this.products.restraints);

    }

    /** 用指令/反馈值更新目标态并推进一帧阻尼；dtMs 为距上一帧的毫秒数。 */
    update(target: MotionViewTarget, dtMs: number): MotionViewReadout {
        const stepMs = Math.max(0, Math.min(dtMs, 200));
        this.elapsedMotionMs+=stepMs;

        const travel = this.config.travel;
        const clamped =
            Math.abs(target.pitchDeg) > travel.pitchDeg ||
            Math.abs(target.yawDeg) > travel.yawDeg ||
            Math.abs(target.rollDeg) > travel.rollDeg ||
            Math.abs(target.xMm) > travel.xMm ||
            Math.abs(target.yMm) > travel.yMm ||
            Math.abs(target.zMm) > travel.zMm ||
            Math.abs(target.angleDeg) > travel.angleDeg;

        const limit = (value: number, max: number) => Math.max(-max, Math.min(max, value));
        type NumericTargetKey = { [K in keyof MotionViewTarget]: MotionViewTarget[K] extends number ? K : never }[keyof MotionViewTarget];
        const step = (key: NumericTargetKey, value: number) => {
            this.current[key] = this.smoother.step(key,this.current[key],value,stepMs);
        };

        step('pitchDeg', limit(target.pitchDeg, travel.pitchDeg));
        step('yawDeg', limit(target.yawDeg, travel.yawDeg));
        step('rollDeg', limit(target.rollDeg, travel.rollDeg));
        step('xMm', limit(target.xMm, travel.xMm));
        step('yMm', limit(target.yMm, travel.yMm));
        step('zMm', limit(target.zMm, travel.zMm));
        step('angleDeg', limit(target.angleDeg, travel.angleDeg));
        step('doorPercent', Math.max(0, Math.min(100, target.doorPercent)));
        step('lapBarPercent', Math.max(0, Math.min(100, target.lapBarPercent)));
        step('carrierPercent', Math.max(0, Math.min(100, target.carrierPercent)));

        const mmPerUnit = this.config.mmPerUnit;
        // 位姿语义集中在 solvePlatformPose（可单测）：
        //   位移在基准系、旋转为 YXZ（偏航最外层），p_world = t + R · p_body。
        const pose = solvePlatformPose(this.current, {
            mmPerUnit,
            platformRestY: PLATFORM_REST_Y,
        });
        // 1) 基准系位移（最外层，不随姿态旋转）
        this.slide.position.set(pose.translation[0], pose.translation[1], pose.translation[2]);
        // 2) 转台：绕基准竖直轴（旋转的最外层）
        this.turntable.rotation.set(0, pose.turntableYaw, 0);
        // 3) 电缸级：竖直升降 + pitch / roll
        this.cylinders.position.set(0, pose.platformRise, 0);
        this.cylinders.rotation.set(pose.platformEuler[0], pose.platformEuler[1], pose.platformEuler[2]);

        // 信号层与特效层
        const vibration = this.effectsLayer.update(target.effects, stepMs);
        this.statusLayer.update(target.status, stepMs);

        // 震动：叠加在机构位姿上的高频微抖，不累积
        this.vibrationLevel+=(vibration-this.vibrationLevel)*(1-Math.exp(-stepMs/70));
        const shake=vibrationOffset(this.elapsedMotionMs,this.vibrationLevel);
        this.cylinders.position.x+=shake[0];
        this.cylinders.position.y+=shake[1];
        this.cylinders.position.z+=shake[2];

        this.carrier.position.z = carrierPosition(this.equipmentForm === 'auditorium' ? 'direct' : this.venueMode, this.current.carrierPercent);
        // 相机沿 Z 跟随小车：平台在轨道上前后移动时始终保持居中构图。
        // 相机与 target 同步平移，所以不会改变用户当前的环绕角度与距离；
        // 跟随系数 <1 让平台在画面里仍有轻微位移，保留"在动"的观感。
        const focusZ = (this.cameraPreset === 'wide' || this.cameraPreset === 'lounge' || this.cameraPreset === 'screen' || this.cameraPreset === 'audience') ? 0 : this.carrier.position.z * CARRIER_CAMERA_FOLLOW;
        const focusDelta = focusZ - this.cameraFocusZ;
        if (focusDelta !== 0) {
            this.cameraFocusZ = focusZ;
            this.controls.target.z += focusDelta;
            this.camera.position.z += focusDelta;
        }
        // 站台门是房间结构（不是舱体），由 AD[16] door_position_percent 驱动开合：
        // 待机位落压杆 → 开门 → 小车前进到动作位 → 关门 → 平台动作。
        this.room.setDoorOpen(this.current.doorPercent);
        this.lapBars.forEach((pivot) => {
            const t = this.current.lapBarPercent / 100;
            pivot.rotation.x = -1.0 + 1.15 * t;
        });

        const rodStroke = this.updateRods();
        if(this.bellows.mesh.visible)this.bellows.update(this.cylinders.matrix);
        if(this.cameraFlight){
            const flight=this.cameraFlight;flight.elapsed+=stepMs;
            const progress=cinematicEase(flight.elapsed/flight.duration);
            this.camera.position.lerpVectors(flight.from,flight.to,progress);
            this.controls.target.lerpVectors(flight.fromTarget,flight.toTarget,progress);
            this.camera.fov=THREE.MathUtils.lerp(flight.fromFov,flight.toFov,progress);
            this.camera.updateProjectionMatrix();
            this.camera.lookAt(this.controls.target);
            if(progress>=1){this.cameraFlight=null;this.controls.enabled=true;this.controls.update();}
        } else this.controls.update();
        this.room.updateScreen(stepMs);
        this.room.updateCutaway(this.camera.position.y);
        this.effectsLayer.setOverheadVisible(this.camera.position.y < ROOM.height);
        this.renderer.render(this.scene, this.camera);
        return { clamped, rodStroke };
    }

    private updateRods(): { minMm: number; maxMm: number; outOfRange: boolean } {
        this.cylinders.updateMatrix();
        const toCylinders = this.cylinders.matrix;
        const baseCorner = new THREE.Vector3();
        const plateCorner = new THREE.Vector3();
        let min = Number.POSITIVE_INFINITY;
        let max = 0;

        this.rods.forEach((rod, index) => {
            const [baseX, baseZ] = ROD_BASE_CORNERS[index];
            const [plateX, plateZ] = ROD_PLATE_CORNERS[index];
            baseCorner.set(baseX, ROD_BASE_ATTACH_Y, baseZ);
            plateCorner.set(plateX, ROD_PLATE_ATTACH_Y, plateZ).applyMatrix4(toCylinders);

            const length = computeRodTransform(baseCorner, plateCorner, rod.position, rod.quaternion);
            rod.scale.set(1, Math.max(length, 0.01), 1);
            min = Math.min(min, length);
            max = Math.max(max, length);
        });

        const mmPerUnit = this.config.mmPerUnit;
        const minMm = min * mmPerUnit;
        const maxMm = max * mmPerUnit;
        const outOfRange = minMm < this.config.leg.strokeMinMm || maxMm > this.config.leg.strokeMaxMm;
        return { minMm, maxMm, outOfRange };
    }

    resize(): void {
        const width = Math.max(1, this.canvas.clientWidth);
        const height = Math.max(1, this.canvas.clientHeight);
        this.renderer.setPixelRatio(this.recordingProfile?1:Math.min(window.devicePixelRatio || 1, this.quality === 'high' ? 2 : 1.25));
        this.renderer.setSize(width, height, false);
        this.camera.aspect = width / height;
        this.camera.fov = this.cameraPreset === 'screen'
            ? THREE.MathUtils.radToDeg(2 * Math.atan(Math.max(2.3, 7.6 / this.camera.aspect) / 5.18))
            : 45;
        this.camera.updateProjectionMatrix();
    }

    setPresentationMode(enabled: boolean): void {
        this.setScenePreset(enabled ? 'cinema' : 'inspection');
    }

    setScenePreset(preset: ScenePreset): void {
        this.room.setScenePreset(preset);
        const dark = preset === 'cinema';
        this.renderer.setClearColor(dark ? 0x101b27 : preset === 'studio' ? 0xc5cdd3 : 0xeef1f0, 1);
        this.renderer.toneMappingExposure = dark ? 1.05 : 1.15;
        this.scene.fog = dark ? new THREE.Fog(0x101b27, 18, 45) : null;
    }

    setInteriorStyle(style: InteriorStyle): void { this.room.setInteriorStyle(style); }

    setEquipmentForm(form: EquipmentForm): void {
        this.equipmentForm = form;
        this.products.setForm(form);
        this.bellows.setForm(form);
        this.products.skirts.visible = form !== 'auditorium' && this.roomLayout !== 'service';
        this.products.auditorium.visible = form === 'auditorium' && this.roomLayout !== 'service';
        this.room.setAuditorium(form === 'auditorium');
        this.effectsLayer.setAuditorium(form==='auditorium');
        this.trackFurniture.visible = form !== 'auditorium' && this.venueMode === 'track';
        this.updateDiagnosticVisibility();
    }

    setVenueMode(mode: VenueMode): void {
        this.venueMode = mode;
        this.room.setVenueMode(mode);
        this.trackFurniture.visible = mode === 'track' && this.equipmentForm !== 'auditorium';
    }

    setLayout(layout: RoomLayout): void {
        this.roomLayout = layout;
        this.products.auditorium.visible = this.equipmentForm === 'auditorium' && layout !== 'service';
        this.products.skirts.visible = this.equipmentForm !== 'auditorium' && layout !== 'service';
        this.room.setLayout(layout);
        this.effectsRoot.visible = layout !== 'service';
        this.updateDiagnosticVisibility();
    }

    setDiagnostics(enabled:boolean):void {
        this.diagnostics=enabled;
        this.updateDiagnosticVisibility();
    }

    setEquipmentLabels(enabled:boolean):void {this.effectsLayer.setLabelsVisible(enabled);}

    private updateDiagnosticVisibility():void {
        const enabled=this.diagnostics||this.roomLayout==='service';
        this.engineeringAids.visible=enabled;
        this.statusLayer.setDiagnostics(enabled);
        this.room.setDiagnostics(enabled);
        this.bellows.mesh.visible=!enabled;
        this.products.skirts.visible=!enabled&&this.equipmentForm!=='auditorium';
    }

    setQuality(quality: RenderQuality): void {
        this.quality = quality;
        this.renderer.shadowMap.enabled = quality === 'high'&&!this.recordingProfile;
        this.renderer.shadowMap.needsUpdate = true;
        this.resize();
    }

    private recordingProfile=false;
    setRecordingProfile(enabled:boolean):void {
        this.recordingProfile=enabled;
        this.renderer.shadowMap.enabled=!enabled&&this.quality==='high';
        this.resize();
    }

    setCameraPreset(preset: CameraPreset): void {
        const from=this.camera.position.clone(),fromTarget=this.controls.target.clone(),fromFov=this.camera.fov;
        this.cameraPreset = preset;
        this.cameraFocusZ = (preset === 'wide' || preset === 'lounge' || preset === 'screen' || preset === 'audience') ? 0 : this.carrier.position.z * CARRIER_CAMERA_FOLLOW;
        const views: Record<CameraPreset, [number, number, number, number, number?, number?]> = {
            platform: [4.8,4.1,2.8,2.0,0,-2.6],
            audience: [5.7, 4.9, 7.7, 2.7, 0, -2.0],
            wide: [12.0, 10.5, 15.0, 2.1],
            mechanism: [3.2, 2.1, 3.5, 0.9],
            side: [5.8,4.6,.8,1.9,0,-2.6],
            lounge: [4.8, 3.5, 6.1, 1.4, 0, 1],
            // A wide lens in front of the ride clears seat backs and overhead technical rafts.
            screen: [0, 2.6, -4.5, 2.6, 0, -9.68],
        };
        const [x, y, z, targetY, targetX = 0, targetZ = this.cameraFocusZ] = views[preset];
        this.camera.position.set(x, y, z + this.cameraFocusZ);
        this.controls.target.set(targetX, targetY, targetZ);
        this.resize();
        this.cameraFlight={elapsed:0,duration:2800,from,to:this.camera.position.clone(),fromTarget,toTarget:this.controls.target.clone(),fromFov,toFov:this.camera.fov};
        this.camera.position.copy(from);this.controls.target.copy(fromTarget);this.camera.fov=fromFov;
        this.controls.enabled=false;
        this.camera.updateProjectionMatrix();
    }

    resetView(): void {
        this.setCameraPreset('platform');
    }

    /** 自动环绕：演示时无需手动拖动即可看到机构全貌。 */
    toggleAutoRotate(): boolean {
        this.controls.autoRotate = !this.controls.autoRotate;
        return this.controls.autoRotate;
    }

    dispose(): void {
        this.controls.dispose();
        this.statusLayer.dispose();
        this.effectsLayer.dispose();
        this.room.dispose();
        this.products.dispose();
        this.bellows.dispose();
        for (const resource of this.disposables) {
            resource.dispose();
        }
        this.disposables.length = 0;
        this.keyLight.shadow.dispose();
        this.renderer.dispose();
    }
}
