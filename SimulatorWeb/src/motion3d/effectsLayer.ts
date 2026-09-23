// 环境特效的三维表达层（DO[16..22] 命令 / DI[16..22] 实际状态 / AD[32..36] 强度）。
//
// 关键前提：这些设备在真实影院里都装在「房间里」，不是座椅上。所以本层不再挂在会
// 随平台移动的 carrier 下面，而是挂在场景根节点，并把每类特效表达成「房间设备 +
// 粒子」，粒子在整个厅的体积内运动：
//
//   water  → 左右墙面喷淋管上的喷嘴，向场内斜下方喷射水雾
//   snow   → 顶棚桁架上的飘雪机，雪片覆盖整个厅
//   wind   → 左墙壁挂风机，气流横穿全厅
//   fog    → 地坪四周的雾口，雾团贴地上浮并扩散
//   hot    → 两侧壁挂加热器，热风沿墙面上升
//   light  → 顶棚灯带（双闪 + 停顿，比等频频闪更像闪电）+ 厅内点光源
//   vibrate→ 座椅/平台的高频微抖（唯一真正属于座椅的效果，由 platformScene 施加）
//
// 每台设备的外壳材质会在对应特效动作时点亮，因此一眼能看出「是哪台设备在动作」，
// 而不是只看到一团粒子。
//
// 全部由 DI/AD（实际状态与强度）驱动，因此天然反映插件的确认延迟。
// 只读：本层不写回任何通道。

import * as THREE from 'three';
import { EFFECT_KEYS, type EffectKey, type MotionViewEffects } from './types';
import { ROOM_TRUSS_INSET, ROOM_TRUSS_Y, type RoomBounds } from './roomLayer';

interface ParticleSpec {
  count: number;
  size: number;
  color: number;
  opacity: number;
  gravity: number;
  /** 重新生成一个粒子位置。 */
  respawn: (out: THREE.Vector3) => void;
  /**
   * 每帧速度（恒定，用于示意而非物理）。
   * 注意：入参 out 里带的是刚 respawn 出来的位置，因此可以按「从哪台设备喷出」
   * 决定方向（例如左侧喷嘴往 +X 喷、右侧往 -X 喷）。
   */
  velocity: (out: THREE.Vector3) => void;
  /** 判定粒子需要重生。 */
  recycle: (p: THREE.Vector3) => boolean;
}

function rand(min: number, max: number): number {
  return min + Math.random() * (max - min);
}

function pick<T>(list: readonly T[]): T {
  return list[Math.floor(Math.random() * list.length)];
}

/** 生成一张径向渐变贴图，让粒子是柔和的圆点而不是方块。 */
function createDotTexture(): THREE.CanvasTexture {
  const size = 64;
  const canvas = document.createElement('canvas');
  canvas.width = size;
  canvas.height = size;
  const ctx = canvas.getContext('2d');
  const texture = new THREE.CanvasTexture(canvas);
  if (!ctx) {
    return texture;
  }
  const gradient = ctx.createRadialGradient(size / 2, size / 2, 0, size / 2, size / 2, size / 2);
  gradient.addColorStop(0, 'rgba(255,255,255,1)');
  gradient.addColorStop(0.5, 'rgba(255,255,255,0.65)');
  gradient.addColorStop(1, 'rgba(255,255,255,0)');
  ctx.fillStyle = gradient;
  ctx.fillRect(0, 0, size, size);
  texture.needsUpdate = true;
  return texture;
}

// ---- 设备布置（均为房间坐标，单位米）----
/** 左右墙面喷淋管上的喷嘴 Z 位置。 */
const WATER_NOZZLE_Z = [-2.7, -0.9, 0.9, 2.7];
/** 左墙壁挂风机的 Z 位置。 */
const WIND_FAN_Z = [-2, 2];
/** 两侧壁挂加热器的 Z 位置。 */
const HEATER_Z = [-1.5, 1.5];
/** 地坪雾口的平面位置：环绕**动作位**（z ≈ −2.6），使雾团正好罩住演出中的平台；
 *  同时避开后端(+Z)的登乘平台。 */
const FOG_OUTLETS: ReadonlyArray<readonly [number, number]> = [
  [-2.9, -1.2], [2.9, -1.2], [-2.9, -4.0], [2.9, -4.0],
];

export class EffectsLayer {
  private readonly parent: THREE.Object3D;
  private readonly room: RoomBounds;
  private readonly dotTexture: THREE.CanvasTexture;
  private readonly systems = new Map<
    EffectKey,
    { points: THREE.Points; material: THREE.PointsMaterial; spec: ParticleSpec; positions: Float32Array; velocities: Float32Array }
  >();
  private readonly disposables: Array<{ dispose(): void }> = [];

  // 设备材质：活动时点亮，用来指示「哪台设备在动作」
  private readonly nozzleMat: THREE.MeshStandardMaterial;
  private readonly fanBladeMat: THREE.MeshStandardMaterial;
  private readonly heaterMat: THREE.MeshStandardMaterial;
  private readonly fogOutletMat: THREE.MeshStandardMaterial;
  private readonly lightBarMat: THREE.MeshStandardMaterial;
  private readonly structMat: THREE.MeshStandardMaterial;

  /** 各设备的喷出位置，粒子从这里生成。 */
  private readonly waterEmitters: THREE.Vector3[] = [];
  private readonly hotEmitters: THREE.Vector3[] = [];
  private readonly fogEmitters: THREE.Vector3[] = [];

  /** 风机转子（每帧按风效强度旋转）。 */
  private readonly fanRotors: THREE.Group[] = [];
  private readonly roomLight: THREE.PointLight;

  private elapsedMs = 0;
  private readonly scratch = new THREE.Vector3();

  constructor(parent: THREE.Object3D, room: RoomBounds) {
    this.parent = parent;
    this.room = room;
    this.dotTexture = createDotTexture();

    this.structMat = this.track(new THREE.MeshStandardMaterial({ color: 0x6f7c88, roughness: 0.65 }));
    this.nozzleMat = this.track(new THREE.MeshStandardMaterial({
      color: 0x8a97a4, roughness: 0.5, metalness: 0.3, emissive: 0x2f9fe0, emissiveIntensity: 0,
    }));
    this.fanBladeMat = this.track(new THREE.MeshStandardMaterial({
      color: 0xb9c4ce, roughness: 0.5, emissive: 0x3f8fd0, emissiveIntensity: 0,
    }));
    this.heaterMat = this.track(new THREE.MeshStandardMaterial({
      color: 0x9aa5b0, roughness: 0.6, emissive: 0xf4741f, emissiveIntensity: 0,
    }));
    this.fogOutletMat = this.track(new THREE.MeshStandardMaterial({
      color: 0x9aa5b0, roughness: 0.7, emissive: 0x8fa0aa, emissiveIntensity: 0,
    }));
    this.lightBarMat = this.track(new THREE.MeshStandardMaterial({
      color: 0x30373d, roughness: 0.5, emissive: 0xffffff, emissiveIntensity: 0,
    }));

    this.buildWaterFixtures();
    this.buildSnowFixtures();
    this.buildWindFixtures();
    this.buildHeaterFixtures();
    this.buildFogFixtures();
    this.buildLightFixtures();

    for (const key of EFFECT_KEYS) {
      const spec = this.specFor(key);
      if (!spec) continue;
      this.systems.set(key, this.createSystem(spec));
    }

    // 厅内点光源：闪电时照亮整个房间（而不是只亮座舱顶）
    this.roomLight = new THREE.PointLight(0xffffff, 0, 22, 1.6);
    this.roomLight.position.set(0, this.room.height - 0.9, 0);
    parent.add(this.roomLight);
  }

  private track<T extends { dispose(): void }>(resource: T): T {
    this.disposables.push(resource);
    return resource;
  }

  // ---------- 设备 ----------

  /** 左右墙面喷淋管 + 喷嘴（喷水）。 */
  private buildWaterFixtures(): void {
    const { halfX } = this.room;
    const railX = halfX - 0.18;
    const nozzleGeo = this.track(new THREE.CylinderGeometry(0.06, 0.085, 0.3, 10));
    for (const sx of [-1, 1]) {
      for (const z of WATER_NOZZLE_Z) {
        const nozzle = new THREE.Mesh(nozzleGeo, this.nozzleMat);
        nozzle.rotation.z = Math.PI / 2; // 圆柱轴从 Y 转到 X，朝场内
        const x = sx * (railX - 0.12);
        nozzle.position.set(x, 1.85, z);
        this.parent.add(nozzle);
        // 喷出点：喷嘴口再往场内一点
        this.waterEmitters.push(new THREE.Vector3(x - sx * 0.14, 1.82, z));
      }
    }
  }

  /** 顶棚飘雪机（飘雪）——雪片覆盖整个厅，这里只放几个出雪口做视觉指示。
   *  一律装在顶棚**边梁**上（四角 + 各边中点），不放在厅中央，避免遮挡平台。 */
  private buildSnowFixtures(): void {
    const { halfX, halfZ } = this.room;
    const x = halfX - ROOM_TRUSS_INSET;
    const z = halfZ - ROOM_TRUSS_INSET;
    const geo = this.track(new THREE.BoxGeometry(0.34, 0.14, 0.34));
    const spots: ReadonlyArray<readonly [number, number]> = [
      [-x, -z], [x, -z], [-x, z], [x, z],
      [0, -z], [0, z], [-x, 0], [x, 0],
    ];
    for (const [sx, sz] of spots) {
      const unit = new THREE.Mesh(geo, this.structMat);
      unit.position.set(sx, ROOM_TRUSS_Y - 0.1, sz);
      this.parent.add(unit);
    }
  }

  /** 左墙壁挂风机（风）：外壳 + 4 叶转子。 */
  private buildWindFixtures(): void {
    const { halfX } = this.room;
    const housingGeo = this.track(new THREE.CylinderGeometry(0.36, 0.36, 0.14, 16, 1, true));
    const bladeGeo = this.track(new THREE.BoxGeometry(0.04, 0.5, 0.15));
    const hubGeo = this.track(new THREE.CylinderGeometry(0.07, 0.07, 0.1, 10));
    for (const z of WIND_FAN_Z) {
      const x = -(halfX - 0.2);
      const fan = new THREE.Group();
      fan.position.set(x, 1.55, z);

      const housing = new THREE.Mesh(housingGeo, this.structMat);
      housing.rotation.z = Math.PI / 2; // 轴向沿 X，朝 +X 送风
      fan.add(housing);

      const rotor = new THREE.Group();
      const hub = new THREE.Mesh(hubGeo, this.structMat);
      hub.rotation.z = Math.PI / 2;
      rotor.add(hub);
      for (let i = 0; i < 4; i++) {
        const pivot = new THREE.Group();
        pivot.rotation.x = (i * Math.PI) / 2;
        const blade = new THREE.Mesh(bladeGeo, this.fanBladeMat);
        blade.position.set(0, 0.26, 0);
        pivot.add(blade);
        rotor.add(pivot);
      }
      fan.add(rotor);
      this.fanRotors.push(rotor);
      this.parent.add(fan);
    }
  }

  /** 两侧壁挂加热器（热风）。 */
  private buildHeaterFixtures(): void {
    const { halfX } = this.room;
    const geo = this.track(new THREE.BoxGeometry(0.14, 0.46, 0.78));
    for (const sx of [-1, 1]) {
      for (const z of HEATER_Z) {
        const heater = new THREE.Mesh(geo, this.heaterMat);
        const x = sx * (halfX - 0.2);
        heater.position.set(x, 1.1, z);
        this.parent.add(heater);
        this.hotEmitters.push(new THREE.Vector3(x - sx * 0.1, 1.2, z));
      }
    }
  }

  /** 地坪四周雾口（烟雾）。 */
  private buildFogFixtures(): void {
    const geo = this.track(new THREE.BoxGeometry(0.62, 0.07, 0.62));
    for (const [x, z] of FOG_OUTLETS) {
      const outlet = new THREE.Mesh(geo, this.fogOutletMat);
      outlet.position.set(x, 0.05, z);
      this.parent.add(outlet);
      this.fogEmitters.push(new THREE.Vector3(x, 0.16, z));
    }
  }

  /** 顶棚灯带（闪电）——一律装在顶棚桁架的**边梁**上，不放厅中央：
   *  中央灯带会横在视野上方压住平台，挪到边界后既保留「房间在闪光」的观感，
   *  又不遮挡机构状态。 */
  private buildLightFixtures(): void {
    const { halfX, halfZ } = this.room;
    const x = halfX - ROOM_TRUSS_INSET;
    const z = halfZ - ROOM_TRUSS_INSET;
    const y = ROOM_TRUSS_Y - 0.1;
    // 左右边梁上的灯带（沿 Z）
    const sideGeo = this.track(new THREE.BoxGeometry(0.2, 0.1, 3.6));
    for (const sx of [-1, 1]) {
      for (const cz of [-2.4, 2.4]) {
        const bar = new THREE.Mesh(sideGeo, this.lightBarMat);
        bar.position.set(sx * x, y, cz);
        this.parent.add(bar);
      }
    }
    // 后边梁上的灯带（沿 X）
    const backGeo = this.track(new THREE.BoxGeometry(4.4, 0.1, 0.2));
    const backBar = new THREE.Mesh(backGeo, this.lightBarMat);
    backBar.position.set(0, y, -z);
    this.parent.add(backBar);
  }

  // ---------- 粒子 ----------

  private createSystem(spec: ParticleSpec) {
    const positions = new Float32Array(spec.count * 3);
    const velocities = new Float32Array(spec.count * 3);
    const point = new THREE.Vector3();
    for (let i = 0; i < spec.count; i++) {
      spec.respawn(point);
      positions[i * 3] = point.x;
      positions[i * 3 + 1] = point.y;
      positions[i * 3 + 2] = point.z;
      spec.velocity(point);
      velocities[i * 3] = point.x;
      velocities[i * 3 + 1] = point.y;
      velocities[i * 3 + 2] = point.z;
    }
    const geometry = this.track(new THREE.BufferGeometry());
    geometry.setAttribute('position', new THREE.BufferAttribute(positions, 3));
    const material = this.track(new THREE.PointsMaterial({
      color: spec.color,
      size: spec.size,
      map: this.dotTexture,
      transparent: true,
      opacity: 0,
      depthWrite: false,
      sizeAttenuation: true,
      // 浅色背景下不用 Additive（会洗白），用普通混合 + 饱和色更可读。
      blending: THREE.NormalBlending,
    }));
    const points = new THREE.Points(geometry, material);
    points.frustumCulled = false;
    points.visible = false;
    this.parent.add(points);
    return { points, material, spec, positions, velocities };
  }

  private specFor(key: EffectKey): ParticleSpec | null {
    const { halfX, halfZ, height } = this.room;
    switch (key) {
      case 'water': {
        const emitters = this.waterEmitters;
        return {
          count: 210,
          // 水：饱和青蓝，与风的灰蓝拉开区分（浅底上必须够浓才看得见）
          size: 0.1,
          color: 0x0d8fd8,
          opacity: 0.95,
          // 重力偏小 + 水平速度偏大：水雾从墙面喷嘴斜向场内、能打到平台附近，
          // 否则只会贴着墙落一小段，看不出是「房间在喷水」。
          gravity: -2.4,
          respawn: p => {
            const e = pick(emitters);
            p.set(e.x, e.y + rand(-0.04, 0.04), e.z + rand(-0.16, 0.16));
          },
          // 左侧喷嘴往 +X 喷、右侧往 -X 喷，斜向下
          velocity: p => {
            const inward = p.x > 0 ? -1 : 1;
            p.set(inward * rand(3.4, 4.0), rand(-0.4, -0.2), rand(-0.24, 0.24));
          },
          recycle: p => p.y < 0.15 || Math.abs(p.x) < 0.9,
        };
      }
      case 'snow':
        return {
          count: 420,
          // 雪：偏冷的蓝白。纯白(0xeaf6ff)在 0xeef1f0 浅底上完全看不见。
          size: 0.12,
          color: 0x9fc9ea,
          opacity: 0.95,
          gravity: 0,
          respawn: p => p.set(rand(-halfX + 0.6, halfX - 0.6), height - 0.12, rand(-halfZ + 0.6, halfZ - 0.6)),
          velocity: () => this.scratch.set(rand(-0.16, 0.16), -0.44, rand(-0.16, 0.16)),
          recycle: p => p.y < 0.12,
        };
      case 'wind':
        return {
          count: 150,
          // 风：更浅更透的灰蓝，表达气流而不是水滴
          size: 0.085,
          color: 0x8fb8d4,
          opacity: 0.55,
          gravity: 0,
          respawn: p => p.set(-(halfX - 0.5), rand(1.25, 1.85), pick(WIND_FAN_Z) + rand(-0.55, 0.55)),
          velocity: () => this.scratch.set(rand(4.0, 4.8), rand(-0.05, 0.05), rand(-0.12, 0.12)),
          recycle: p => p.x > halfX - 0.4,
        };
      case 'fog': {
        const emitters = this.fogEmitters;
        return {
          count: 90,
          size: 1.7,
          // 雾：中灰蓝 + 稍高不透明度，否则浅底上几乎不可见
          color: 0x7f929e,
          opacity: 0.3,
          gravity: 0,
          respawn: p => {
            const e = pick(emitters);
            p.set(e.x + rand(-0.45, 0.45), e.y, e.z + rand(-0.45, 0.45));
          },
          velocity: () => this.scratch.set(rand(-0.2, 0.2), rand(0.06, 0.1), rand(-0.2, 0.2)),
          // 在厅高中段就回收：让雾形成贴地的低雾层，而不是一路飘到顶棚
          recycle: p => p.y > 2.4 || Math.abs(p.x) > halfX || Math.abs(p.z) > halfZ,
        };
      }
      case 'hot': {
        const emitters = this.hotEmitters;
        return {
          count: 110,
          size: 0.13,
          color: 0xf4741f,
          opacity: 0.85,
          gravity: 0,
          respawn: p => {
            const e = pick(emitters);
            p.set(e.x, e.y + rand(0, 0.3), e.z + rand(-0.35, 0.35));
          },
          // 沿墙面上升，并略向场内飘
          velocity: p => {
            const inward = p.x > 0 ? -1 : 1;
            p.set(inward * rand(0.2, 0.35), rand(0.75, 1.0), rand(-0.1, 0.1));
          },
          recycle: p => p.y > height - 0.25,
        };
      }
      default:
        // light / vibrate 由灯带与抖动表达，不用粒子
        return null;
    }
  }

  /** 返回震动强度 0..1，供 platformScene 施加到机构上。 */
  update(effects: MotionViewEffects, dtMs: number): number {
    this.elapsedMs += dtMs;
    const dt = Math.min(dtMs, 100) / 1000;

    const levelOf = (key: EffectKey): number => (effects.active[key] ? effects.levels[key] ?? 1 : 0);

    for (const [key, system] of this.systems) {
      const level = effects.levels[key] ?? 0;
      const on = effects.active[key] && level > 0.02;
      system.points.visible = on;
      if (!on) continue;

      system.material.opacity = system.spec.opacity * (0.3 + 0.7 * level);
      const { positions, velocities, spec } = system;
      const point = this.scratch;
      for (let i = 0; i < spec.count; i++) {
        const o = i * 3;
        velocities[o + 1] += spec.gravity * dt;
        positions[o] += velocities[o] * dt;
        positions[o + 1] += velocities[o + 1] * dt;
        positions[o + 2] += velocities[o + 2] * dt;
        point.set(positions[o], positions[o + 1], positions[o + 2]);
        if (spec.recycle(point)) {
          spec.respawn(point);
          positions[o] = point.x;
          positions[o + 1] = point.y;
          positions[o + 2] = point.z;
          spec.velocity(point);
          velocities[o] = point.x;
          velocities[o + 1] = point.y;
          velocities[o + 2] = point.z;
        }
      }
      (system.points.geometry.getAttribute('position') as THREE.BufferAttribute).needsUpdate = true;
    }

    // ---- 设备动作指示 ----
    const waterLevel = levelOf('water');
    this.nozzleMat.emissiveIntensity = waterLevel > 0.02 ? 0.9 * waterLevel : 0;

    const windLevel = levelOf('wind');
    this.fanBladeMat.emissiveIntensity = windLevel > 0.02 ? 0.8 * windLevel : 0;
    if (windLevel > 0.02) {
      for (const rotor of this.fanRotors) {
        rotor.rotation.x += (3 + 12 * windLevel) * dt;
      }
    }

    const hotLevel = levelOf('hot');
    this.heaterMat.emissiveIntensity = hotLevel > 0.02 ? 0.95 * hotLevel : 0;

    const fogLevel = levelOf('fog');
    this.fogOutletMat.emissiveIntensity = fogLevel > 0.02 ? 0.5 * fogLevel : 0;

    // ---- 闪电：不规则的「双闪 + 停顿」。
    // 周期与占空比要够大：原来 1700ms 周期 / 约 9% 占空比，演示时肉眼几乎抓不住，
    // 房间也没有明显的「一下亮起来」的感觉。
    const lightLevel = levelOf('light');
    const cycle = this.elapsedMs % 900;
    const flashing = cycle < 90 || (cycle > 170 && cycle < 250);
    const flash = lightLevel > 0.02 && flashing;
    this.lightBarMat.emissiveIntensity = flash ? 2.0 * lightLevel : 0;
    this.roomLight.intensity = flash ? 11 * lightLevel : 0;

    // 震动强度：唯一真正属于座椅/平台的效果
    return effects.active.vibrate ? Math.max(0.15, effects.levels.vibrate ?? 1) : 0;
  }

  dispose(): void {
    this.parent.remove(this.roomLight);
    for (const resource of this.disposables) {
      resource.dispose();
    }
    this.disposables.length = 0;
    this.dotTexture.dispose();
  }
}
