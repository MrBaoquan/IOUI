// 环境特效的三维表达层（DO[16..22] 命令 / DI[16..22] 实际状态 / AD[32..36] 强度）。
//
// 本方案使用房间固定机组与平台侧独立服务柱（其他产品也可使用座椅内置喷口）。不挂在会
// 随平台移动的 carrier 下面，而是挂在场景根节点，并把每类特效表达成「房间设备 +
// 粒子」，粒子在整个厅的体积内运动：
//
//   water  → 体验区两侧服务柱定向细雾喷口
//   snow   → 顶棚桁架上的飘雪机，雪片覆盖整个厅
//   wind   → 平台前侧定向机组，朝向座椅体验区送风
//   fog    → 地坪四周的雾口，雾团贴地上浮并扩散
//   hot    → 服务柱局部暖风出口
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
import { EffectParticles, type ParticleSpec, type ParticleKind } from './effectParticles';
import { ROOM_TRUSS_INSET, ROOM_TRUSS_Y, type RoomBounds } from './roomLayer';

function rand(min: number, max: number): number {
  return min + Math.random() * (max - min);
}

function pick<T>(list: readonly T[]): T {
  return list[Math.floor(Math.random() * list.length)];
}

// ---- 设备布置（均为房间坐标，单位米）----
/** 左右墙面喷淋管上的喷嘴 Z 位置。 */
const WATER_NOZZLE_Z = [-3.28,-1.92];
/** 前侧风效机组 X 位置。 */
const WIND_FAN_X = [-3.3,3.3];
/** 两侧服务柱暖风出口 Z 位置。 */
const HEATER_Z = [-3.25,-1.95];
/** 地坪雾口的平面位置：环绕**动作位**（z ≈ −2.6），使雾团正好罩住演出中的平台；
 *  同时避开后端(+Z)的登乘平台。 */
const FOG_OUTLETS: ReadonlyArray<readonly [number, number]> = [
  [-2.9,-1.2],[2.9,-1.2],[-2.9,-4.0],[2.9,-4.0],
];

export class EffectsLayer {
  private readonly parent: THREE.Object3D;
  private readonly overheadFixtures: THREE.Object3D[] = [];
  private readonly localFixtures: THREE.Object3D[] = [];
  private auditorium=false;
  private readonly labels = new THREE.Group();
  private readonly overheadLabels = new THREE.Group();
  private readonly cabinetMat = new THREE.MeshStandardMaterial({color:0x26313b,roughness:.65,metalness:.3});
  private readonly recessMat = new THREE.MeshStandardMaterial({color:0x080e14,roughness:.95});
  private readonly room: RoomBounds;
  private readonly systems = new Map<EffectKey,EffectParticles>();
  private readonly disposables: Array<{ dispose(): void }> = [];

  // 设备材质：活动时点亮，用来指示「哪台设备在动作」
  private readonly nozzleMat: THREE.MeshStandardMaterial;
  private readonly fanBladeMat: THREE.MeshStandardMaterial;
  private readonly heaterMat: THREE.MeshStandardMaterial;
  private readonly fogOutletMat: THREE.MeshStandardMaterial;
  private readonly lightBarMat: THREE.MeshStandardMaterial;
  private readonly structMat: THREE.MeshStandardMaterial;

  /** 各设备的喷出位置，粒子从这里生成。 */
  private readonly snowEmitters: THREE.Vector3[] = [];
  private readonly waterEmitters: THREE.Vector3[] = [];
  private readonly hotEmitters: THREE.Vector3[] = [];
  private readonly fogEmitters: THREE.Vector3[] = [];

  /** 风机转子（每帧按风效强度旋转）。 */
  private readonly fanRotors: THREE.Group[] = [];
  private readonly roomLight: THREE.PointLight;

  private elapsedMs = 0;

  constructor(parent: THREE.Object3D, room: RoomBounds) {
    this.parent = parent;
    this.room = room;

    this.structMat = this.track(new THREE.MeshStandardMaterial({ color: 0x6f7c88, roughness: 0.65 }));
    this.track(this.cabinetMat);this.track(this.recessMat);
    this.labels.name='Environmental device identification';
    this.labels.add(this.overheadLabels);this.parent.add(this.labels);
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

    const firstLocal=this.parent.children.length;
    for(const side of [-1,1])for(const z of WATER_NOZZLE_Z){
      this.block(.20,2.7,.28,this.cabinetMat,side*3.40,1.35,z);
      this.block(.46,.10,.52,this.cabinetMat,side*3.40,.05,z);
    }
    this.buildWaterFixtures();
    this.buildWindFixtures();
    this.buildHeaterFixtures();
    this.localFixtures.push(...this.parent.children.slice(firstLocal));
    this.buildSnowFixtures();
    this.buildFogFixtures();
    this.buildLightFixtures();

    for (const key of EFFECT_KEYS) {
      const spec = this.specFor(key);
      if (!spec) continue;
      const system=new EffectParticles(key as ParticleKind,spec);
      this.systems.set(key,system);this.parent.add(system.points);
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

  setLabelsVisible(enabled:boolean):void {this.labels.visible=enabled;}
  setAuditorium(enabled:boolean):void {
    this.auditorium=enabled;
    for(const object of this.localFixtures)object.visible=!enabled;
  }

  private block(w:number,h:number,d:number,material:THREE.Material,x:number,y:number,z:number):THREE.Mesh {
    const mesh=new THREE.Mesh(this.track(new THREE.BoxGeometry(w,h,d)),material);
    mesh.position.set(x,y,z);this.parent.add(mesh);return mesh;
  }

  private label(text:string,x:number,y:number,z:number,overhead=false):void {
    if(typeof navigator==='undefined'||/jsdom/i.test(navigator.userAgent))return;
    const canvas=document.createElement('canvas');canvas.width=512;canvas.height=96;
    const context=canvas.getContext('2d');if(!context)return;
    context.fillStyle='rgba(15,24,33,.94)';context.fillRect(0,0,512,96);
    context.fillStyle='#b8a17b';context.fillRect(0,0,5,96);
    context.fillStyle='#eef2f5';context.font='500 36px "Microsoft YaHei", sans-serif';
    context.textAlign='center';context.fillText(text,256,62);
    const texture=this.track(new THREE.CanvasTexture(canvas));texture.colorSpace=THREE.SRGBColorSpace;
    const material=this.track(new THREE.SpriteMaterial({map:texture,depthTest:true,depthWrite:false}));
    const sprite=new THREE.Sprite(material);sprite.name=text;sprite.position.set(x,y,z);sprite.scale.set(1.65,.31,1);
    (overhead?this.overheadLabels:this.labels).add(sprite);
  }

  /** 左右墙面喷淋管 + 喷嘴（喷水）。 */
  private buildWaterFixtures(): void {
    const { halfX } = this.room;
    const railX = 3.35;
    const nozzleGeo = this.track(new THREE.CylinderGeometry(0.06, 0.085, 0.3, 10));
    for (const sx of [-1, 1]) {
      for (const z of WATER_NOZZLE_Z) {
        const nozzle = new THREE.Mesh(nozzleGeo, this.nozzleMat);
        nozzle.rotation.z = Math.PI / 2; // 圆柱轴从 Y 转到 X，朝场内
        const x = sx * (railX - 0.12);
        nozzle.position.set(x,2.55,z);
        this.parent.add(nozzle);
        this.block(.14,.24,.22,this.cabinetMat,x+sx*.10,2.55,z);
        const ring=new THREE.Mesh(this.track(new THREE.TorusGeometry(.065,.012,8,16)),this.structMat);
        ring.rotation.y=Math.PI/2;ring.position.set(x-sx*.16,2.55,z);this.parent.add(ring);
        // 喷出点：喷嘴口再往场内一点
        this.waterEmitters.push(new THREE.Vector3(x-sx*.14,2.55,z));
      }
    }
    this.label('定向细雾喷头',3.55,2.9,-3.28);
  }

  /** 顶棚飘雪机（飘雪）——雪片覆盖整个厅，这里只放几个出雪口做视觉指示。
   *  一律装在顶棚**边梁**上（四角 + 各边中点），不放在厅中央，避免遮挡平台。 */
  private buildSnowFixtures(): void {
    // Flush snow outlets in two suspended technical rafts above the ride zone.
    // Lounge furniture is outside this footprint; emitted particles originate at the real outlets.
    const panelGeo = this.track(new THREE.BoxGeometry(5.2, 0.20, 0.78));
    const outletGeo = this.track(new THREE.BoxGeometry(0.24, 0.025, 0.24));
    const hangerGeo = this.track(new THREE.CylinderGeometry(0.012, 0.012, 0.24, 8));
    for (const z of [-2.8]) {
      const panel = new THREE.Mesh(panelGeo, this.cabinetMat);
      panel.position.set(0, ROOM_TRUSS_Y - 0.24, z);
      this.parent.add(panel);this.overheadFixtures.push(panel);
      for (const x of [-2.3, 2.3]) {
        const hanger = new THREE.Mesh(hangerGeo, this.structMat);
        hanger.position.set(x, ROOM_TRUSS_Y - 0.05, z);
        this.parent.add(hanger);this.overheadFixtures.push(hanger);
      }
      for (const x of [-1.8, 0, 1.8]) {
        const machine=this.block(.70,.38,.58,this.cabinetMat,x,ROOM_TRUSS_Y-.45,z);
        this.overheadFixtures.push(machine);
        const face=this.block(.52,.025,.40,this.recessMat,x,ROOM_TRUSS_Y-.65,z);
        this.overheadFixtures.push(face);
        for(let n=0;n<5;n++){
          const louvre=this.block(.45,.018,.025,this.structMat,x,ROOM_TRUSS_Y-.67,z-.14+n*.07);
          this.overheadFixtures.push(louvre);
        }
        const outlet = new THREE.Mesh(outletGeo, this.nozzleMat);
        outlet.position.set(x, ROOM_TRUSS_Y - 0.69, z);
        this.parent.add(outlet);this.overheadFixtures.push(outlet);
        this.snowEmitters.push(outlet.position.clone());
      }
    }
    this.label('吊装飘雪机组',0,ROOM_TRUSS_Y-.99,-2.8,true);
  }

  /** 左墙壁挂风机（风）：外壳 + 4 叶转子。 */
  private buildWindFixtures(): void {
    const { halfX } = this.room;
    const housingGeo = this.track(new THREE.CylinderGeometry(0.36, 0.36, 0.14, 16, 1, true));
    const bladeGeo = this.track(new THREE.BoxGeometry(.035,.27,.08));
    const hubGeo = this.track(new THREE.CylinderGeometry(0.07, 0.07, 0.1, 10));
    for (const x of WIND_FAN_X) {
      const z=-4.65;
      const fan = new THREE.Group();
      fan.position.set(x,2.45,z);fan.rotation.y=-Math.PI/2;
      this.block(.16,2.05,.18,this.cabinetMat,x,1.025,z);
      this.block(.6,.10,.6,this.cabinetMat,x,.05,z);

      const housing = new THREE.Mesh(housingGeo, this.structMat);
      housing.rotation.z = Math.PI / 2; // 轴向沿 X，朝 +X 送风
      fan.add(housing);
      // Recessed metal grille integrated into the technical wall panel.
      const grilleMat = this.structMat;
      const barGeo = this.track(new THREE.BoxGeometry(0.025, 0.025, 0.64));
      for (let row=-3;row<=3;row++) {
        const grille = new THREE.Mesh(barGeo, grilleMat);
        grille.position.set(0.10,row*0.085,0);fan.add(grille);
      }

      const rotor = new THREE.Group();
      const hub = new THREE.Mesh(hubGeo, this.structMat);
      hub.rotation.z = Math.PI / 2;
      rotor.add(hub);
      for (let i = 0; i < 4; i++) {
        const pivot = new THREE.Group();
        pivot.rotation.x = (i * Math.PI) / 2;
        const blade = new THREE.Mesh(bladeGeo, this.fanBladeMat);
        blade.position.set(0,.15,0);
        pivot.add(blade);
        rotor.add(pivot);
      }
      fan.add(rotor);
      this.fanRotors.push(rotor);
      this.parent.add(fan);
    }
    this.label('前向送风机组',-2.0,3.05,-4.65);
  }

  /** 两侧壁挂加热器（热风）。 */
  private buildHeaterFixtures(): void {
    const { halfX } = this.room;
    const geo = this.track(new THREE.BoxGeometry(0.10, 0.32, 0.7));
    for (const sx of [-1, 1]) {
      for (const z of HEATER_Z) {
        const heater = new THREE.Mesh(geo, this.heaterMat);
        const x = sx*3.27;
        heater.position.set(x,2.10,z);
        this.parent.add(heater);
        this.block(.18,.48,.88,this.cabinetMat,x,2.10,z);
        this.block(.015,.32,.70,this.recessMat,x-sx*.10,2.10,z);
        for(let n=0;n<6;n++)this.block(.025,.022,.66,this.heaterMat,x-sx*.12,1.97+n*.052,z);
        this.hotEmitters.push(new THREE.Vector3(x-sx*.1,2.10,z));
      }
    }
    this.label('局部暖风出口',3.55,2.05,-1.95);
  }

  /** 地坪四周雾口（烟雾）。 */
  private buildFogFixtures(): void {
    const geo = this.track(new THREE.BoxGeometry(0.74, 0.07, 0.30));
    for (const [x, z] of FOG_OUTLETS) {
      const outlet = new THREE.Mesh(geo, this.fogOutletMat);
      outlet.position.set(x, 0.045, z);
      this.parent.add(outlet);
      this.block(.64,.012,.22,this.recessMat,x,.086,z);
      for(let n=0;n<8;n++)this.block(.025,.015,.20,this.fogOutletMat,x-.27+n*.077,.097,z);
      this.fogEmitters.push(new THREE.Vector3(x, 0.16, z));
    }
    this.label('低位烟雾出口',2.9,.42,-4.0);
  }

  /** 顶棚灯带（闪电）——一律装在顶棚桁架的**边梁**上，不放厅中央：
   *  中央灯带会横在视野上方压住平台，挪到边界后既保留「房间在闪光」的观感，
   *  又不遮挡机构状态。 */
  setOverheadVisible(visible: boolean): void {
    this.overheadLabels.visible=visible;
    for (const fixture of this.overheadFixtures) fixture.visible = visible;
  }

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
        this.overheadFixtures.push(bar);
      }
    }
    // 后边梁上的灯带（沿 X）
    const backGeo = this.track(new THREE.BoxGeometry(4.4, 0.1, 0.2));
    const backBar = new THREE.Mesh(backGeo, this.lightBarMat);
    backBar.position.set(0, y, -z);
    this.parent.add(backBar);
    this.overheadFixtures.push(backBar);
  }

  // ---------- 粒子 ----------

  private specFor(key: EffectKey): ParticleSpec | null {
    const { halfX, halfZ, height } = this.room;
    switch (key) {
      case 'water': {
        const emitters = this.waterEmitters;
        return {
          count: 700,
          // Fine pale droplets with narrow shader silhouettes, emitted from actual nozzles.
          size: 0.085,
          color: 0xc9e8ed,
          opacity: 0.65,
          // 重力偏小 + 水平速度偏大：水雾从墙面喷嘴斜向场内、能打到平台附近，
          // 否则只会贴着墙落一小段，看不出是「房间在喷水」。
          gravity: -.45,
          respawn: p => {
            const e = pick(emitters);
            p.set(e.x, e.y + rand(-0.04, 0.04), e.z + rand(-0.16, 0.16));
          },
          // 左侧喷嘴往 +X 喷、右侧往 -X 喷，斜向下
          velocity: p => {
            const inward = p.x > 0 ? -1 : 1;
            p.set(inward*rand(2.7,3.2),rand(-.02,.12),rand(-.1,.1));
          },
          recycle: p => p.y < 1.6 || Math.abs(p.x)<.55,
        };
      }
      case 'snow':
        return {
          count: 1000,
          // Small irregular flakes, with flutter and gradual floor fade.
          size: 0.055,
          color: 0xe4edf3,
          opacity: 0.95,
          gravity: 0,
          respawn: p => { const e = pick(this.snowEmitters); p.set(e.x + rand(-0.12,0.12), e.y - 0.03, e.z + rand(-0.12,0.12)); },
          velocity: p => p.set(rand(-0.25,0.25),rand(-.95,-.75),rand(-.25,.25)),
          recycle: p => p.y < 0.12,
        };
      case 'wind':
        return {
          count: 90,
          // 风：更浅更透的灰蓝，表达气流而不是水滴
          size: 0.55,
          color: 0xb6cbd3,
          opacity: 0.16,
          gravity: 0,
          respawn:p=>p.set(pick(WIND_FAN_X)+rand(-.18,.18),rand(2.25,2.65),-4.45),
          velocity:p=>p.set(-p.x*.4,rand(-.06,.06),rand(1.8,2.2)),
          recycle:p=>p.z>-.7,
        };
      case 'fog': {
        const emitters = this.fogEmitters;
        return {
          count: 180,
          size: 2.7,
          // Overlapping broken silhouettes stay below the platform, leaving pose readable.
          color: 0xb3c0c8,
          opacity: 0.28,
          gravity: 0,
          respawn: p => {
            const e = pick(emitters);
            p.set(e.x + rand(-0.45, 0.45), e.y, e.z + rand(-0.45, 0.45));
          },
          velocity: p => p.set(-p.x*.14+rand(-.25,.25),rand(.025,.055),rand(-.25,.25)),
          // Keep the mist below the seating rather than obscuring the moving deck.
          recycle: p => p.y > .75 || Math.abs(p.x) > halfX || Math.abs(p.z) > halfZ,
        };
      }
      case 'hot': {
        const emitters = this.hotEmitters;
        return {
          count: 60,
          size: 0.65,
          color: 0xe6b88c,
          opacity: 0.15,
          gravity: 0,
          respawn: p => {
            const e = pick(emitters);
            p.set(e.x, e.y + rand(0, 0.3), e.z + rand(-0.35, 0.35));
          },
          // 沿墙面上升，并略向场内飘
          velocity: p => {
            const inward = p.x > 0 ? -1 : 1;
            p.set(inward*rand(.7,1.0),rand(.08,.15),rand(-.1,.1));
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

    for(const [key,system] of this.systems)system.update(this.auditorium&&['water','wind','hot'].includes(key)?0:levelOf(key),dt);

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
    for(const system of this.systems.values())system.dispose();
    this.systems.clear();
  }
}
