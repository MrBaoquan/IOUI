// 放映厅（4D 影院房间）的静态结构层。
//
// 为什么需要它：喷水、飘雪、热风、闪电、风、烟雾这些环境特效在真实影院里都不是
// 装在座椅上的，而是「装在房间里」——墙面喷头、顶棚飘雪与灯带、地面雾口、壁挂
// 风机与加热器。原来的实现把 EffectsLayer 挂在 carrier（会随平台移动）下面，
// 特效自然看起来像贴在座舱上。这一层先把房间搭出来，EffectsLayer 再把各类设备
// 挂到这些结构上，并让粒子在整个房间体积里运动。
//
// 表达方式：地坪 + 顶棚桁架 + 四角立柱 + 墙面横梁，而不是实心墙体。原因是相机可以
// 自由环绕（还带自动环绕），实心墙从外面会把平台整个挡住；框架结构从外面看不遮挡，
// 从里面看又明确是一个厅，同时天然提供设备的安装点。
//
// 另外承载**站台门**：业务语义上它是「待机位与动作位之间的一道门」，属于房间结构
// 而不是舱体（详见下方 DOOR_* 常量处的流程说明），由 AD[16] 驱动开合。
//
// 除站台门外只读，不含其它通道状态。

import * as THREE from 'three';
import { VENUE, type VenueMode } from './venueConfig';
import { BrandScreen } from './brandScreen';
import { PremiumInterior, type InteriorStyle } from './premiumInterior';

export interface RoomBounds {
  /** 半宽（X 方向，米）。 */
  halfX: number;
  /** 半深（Z 方向，米）。 */
  halfZ: number;
  /** 净高（米）。 */
  height: number;
}

/** Spacious 16 × 20 × 7.2 m venue; platform dimensions and mechanism travel remain unchanged. */
export const ROOM: RoomBounds = { ...VENUE };

/** 桁架/立柱离墙的距离（米）。 */
export const ROOM_TRUSS_INSET = 0.36;
/** 结构梁的截面边长（米）。 */
export const ROOM_BEAM = 0.12;
/** 顶棚桁架的高度（米）。 */
export const ROOM_TRUSS_Y = ROOM.height - 0.22;

// ---- 站台门（业务语义：待机位与动作位之间的一道门）----
//
// 业务流程：观众在**待机位**上平台 → 落下压杆 → **开门** → 小车**前进到动作位**
// → **关门** → 平台动作体验。所以舱门不是舱体的一部分，而是**装在房间里的固定门**，
// 门洞开在小车轨道上、位于待机位与动作位之间。DO[9]..DO[11]/DI 那套门控通道
// （`door_position_percent` AD[16]）驱动的正是这扇门。
/** 门所在的 Z（待机位 +2.6 与动作位 −2.6 的正中间）。 */
export const DOOR_Z = 0;
/** 门洞半宽（= 门框立柱的 |x|）。 */
export const DOOR_OPENING_HALF = 1.9;
/** 门洞净高。 */
export const DOOR_OPENING_H = 3.6;
/** 单扇门宽 / 高。 */
export const DOOR_LEAF_W = 1.9;
export const DOOR_LEAF_H = 3.5;
/** 关闭时每扇门中心的 |x|（两扇在中间合拢）。 */
export const DOOR_CLOSED_CENTER = DOOR_OPENING_HALF / 2;
/** 打开时每扇门中心的 |x|（滑到门框外侧）。 */
export const DOOR_OPEN_CENTER = 3.0;


export type RoomLayout = 'premium' | 'theater' | 'exhibition' | 'service';

export class RoomLayer {
  readonly group = new THREE.Group();
  private brandScreen: BrandScreen | null = null;
  private readonly gate = new THREE.Group();
  private readonly premium = new PremiumInterior();
  private readonly architecture = new THREE.Group();
  private readonly exhibitionMounts = new THREE.Group();
  private readonly boarding = new THREE.Group();
  private readonly projection = new THREE.Group();
  private auditorium = false;
  private venueMode: VenueMode = 'track';
  private layout: RoomLayout = 'premium';
  private readonly routeMarkings = new THREE.Group();
  private diagnostics = false;
  private readonly disposables: Array<{ dispose(): void }> = [];
  /** 站台门的两扇门叶（随 door_position_percent 开合）。 */
  private readonly floorMaterial: THREE.MeshStandardMaterial;
  private readonly screenMaterial: THREE.MeshStandardMaterial;
  private grid?: THREE.GridHelper;
  private readonly doorLeaves: Array<{ group: THREE.Group; side: number }> = [];

  constructor() {
    this.group.add(this.architecture, this.boarding, this.projection, this.exhibitionMounts, this.premium.group, this.gate);
    this.gate.name = 'Track isolation glass door';
    this.group.add(this.routeMarkings);
    this.routeMarkings.visible=false;
    this.boarding.name = 'Boarding landing and stairs';
    this.premium.group.visible = false;
    this.exhibitionMounts.visible = false;
    const { halfX, halfZ, height } = ROOM;
    const inset = ROOM_TRUSS_INSET;
    const beam = ROOM_BEAM;
    const trussY = ROOM_TRUSS_Y;

    const floorMat = this.track(new THREE.MeshStandardMaterial({ color: 0xdde3e2, roughness: 1 }));
    this.floorMaterial = floorMat;
    const structMat = this.track(new THREE.MeshStandardMaterial({ color: 0x303945, roughness: 0.5, metalness: 0.45 }));
    // 银幕：半透明浅蓝面板，放在后墙，从默认视角看正好在平台背后。
    // 稍微压深一点，让雪/雾这类浅色粒子在它前面能显出层次。
    const screenMat = this.track(new THREE.MeshStandardMaterial({
      color: 0xc9d8e4,
      roughness: 0.9,
      emissive: 0x263c50,
      emissiveIntensity: 0.3,
      transparent: false,
      opacity: 1,
      side: THREE.DoubleSide,
    }));

    this.screenMaterial = screenMat;
    // Tests can construct architectural geometry without a browser canvas implementation.
    if (typeof navigator !== 'undefined' && !/jsdom/i.test(navigator.userAgent)) {
      this.brandScreen = new BrandScreen();
      screenMat.map = this.brandScreen.texture;
      screenMat.emissiveMap = this.brandScreen.texture;
      screenMat.emissive.setHex(0xffffff);screenMat.emissiveIntensity=0.65;
    }

    // ---- 地坪 ----
    const floor = new THREE.Mesh(this.track(new THREE.PlaneGeometry(halfX * 2, halfZ * 2)), floorMat);
    floor.rotation.x = -Math.PI / 2;
    this.group.add(floor);

    const grid = new THREE.GridHelper(halfX * 2, Math.round(halfX * 2), 0x9aab9c, 0xc3d0c4);
    this.grid = grid;
    grid.position.y = 0.01;
    this.group.add(grid);
    this.disposables.push(grid.geometry, grid.material as THREE.Material);

    // ---- 顶棚桁架：只保留**外圈边梁** ----
    // 刻意不放厅中央的横梁：摄像机多数时候在厅内/侧前方，中央横梁正好横在画面
    // 上方压住平台顶部；飘雪机与灯带一律改装到边梁上（见 effectsLayer）。
    const alongX = halfX - inset;
    const alongZ = halfZ - inset;
    const beamAlongX = (z: number) => {
      const m = new THREE.Mesh(this.track(new THREE.BoxGeometry(alongX * 2, beam, beam)), structMat);
      m.position.set(0, trussY, z);
      this.architecture.add(m);
    };
    const beamAlongZ = (x: number) => {
      const m = new THREE.Mesh(this.track(new THREE.BoxGeometry(beam, beam, alongZ * 2)), structMat);
      m.position.set(x, trussY, 0);
      this.architecture.add(m);
    };
    beamAlongX(-alongZ);
    beamAlongX(alongZ);
    beamAlongZ(-alongX);
    beamAlongZ(alongX);

    // ---- 四角立柱 ----
    for (const sx of [-1, 1]) {
      for (const sz of [-1, 1]) {
        const post = new THREE.Mesh(this.track(new THREE.BoxGeometry(beam, trussY, beam)), structMat);
        post.position.set(sx * alongX, trussY / 2, sz * alongZ);
        this.architecture.add(post);
      }
    }

    // ---- 墙面横梁：喷头 / 风机 / 加热器的安装轨 ----
    // 只覆盖设备实际所在的 Z 区间(±3.2)，不通长到墙角：通长时近侧那根横梁会
    // 从相机旁边斜穿整个画面，正好压在平台上。
    const deviceRailLength = 6.4;
    for (const sx of [-1, 1]) {
      const rail = new THREE.Mesh(this.track(new THREE.BoxGeometry(beam * 0.8, beam * 0.8, deviceRailLength)), structMat);
      rail.position.set(sx * (halfX - 0.18), 1.85, 0);
      this.architecture.add(rail);
    }

    // Open installations retain freestanding supports instead of floating wall-mounted devices.
    for (const sx of [-1, 1]) {
      const x = sx * (halfX - 0.18);
      const support = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.1, 0.1, deviceRailLength)), structMat);
      support.position.set(x, 1.85, 0);
      this.exhibitionMounts.add(support);
      for (const z of [-2.8, 2.8]) {
        const post = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.12, trussY, 0.12)), structMat);
        post.position.set(x, trussY / 2, z);
        this.exhibitionMounts.add(post);
      }
    }

    // Cutaway auditorium: a rear acoustic wall and low perimeter upstands leave free orbit views.
    const acousticMat = this.track(new THREE.MeshStandardMaterial({ color: 0x151c26, roughness: 0.98 }));
    const plinthMat = this.track(new THREE.MeshStandardMaterial({ color: 0x242d39, metalness: 0.25, roughness: 0.62 }));
    const amberMat = this.track(new THREE.MeshStandardMaterial({ color: 0xb78f55, emissive: 0xe6ae62, emissiveIntensity: 1.1, roughness: 0.6 }));
    const rear = new THREE.Mesh(this.track(new THREE.BoxGeometry(halfX * 2, height, 0.16)), acousticMat);
    rear.position.set(0, height / 2, -halfZ); this.projection.add(rear);
    for (const side of [-1, 1]) {
      const sill = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.18, 0.3, halfZ * 2)), plinthMat);
      sill.position.set(side * halfX, 0.15, 0); this.architecture.add(sill);
      const strip = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.025, 0.025, halfZ * 2 - 0.4)), amberMat);
      strip.position.set(side * (halfX - 0.11), 0.3, 0); this.architecture.add(strip);
    }
    for (let x = -5; x <= 5; x += 0.28) {
      const rib = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.055, height - 0.3, 0.06)), plinthMat);
      rib.position.set(x, height / 2, -halfZ + 0.11); this.projection.add(rib);
    }
    // Flush floor joints and a recessed safety perimeter replace large floating direction graphics.
    const jointMat = this.track(new THREE.MeshBasicMaterial({ color: 0x101820 }));
    for (let x = -4; x <= 4; x += 2) {
      const joint = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.012, 0.002, halfZ * 2)), jointMat);
      joint.position.set(x, 0.002, 0); this.group.add(joint);
    }
    for (let z = -5; z <= 5; z += 2) {
      const joint = new THREE.Mesh(this.track(new THREE.BoxGeometry(halfX * 2, 0.002, 0.012)), jointMat);
      joint.position.set(0, 0.002, z); this.group.add(joint);
    }

    // ---- 银幕（后墙）----
    const screen = new THREE.Mesh(this.track(new THREE.PlaneGeometry(halfX * 2 - 1.6, 3.8)), screenMat);
    screen.position.set(0, 2.6, -(halfZ - 0.32));
    this.projection.add(screen);

    // 银幕边框和侧向灯带增强空间层次，不遮挡环绕视角。
    const trimMat = this.track(new THREE.MeshStandardMaterial({ color: 0x24394b, metalness: 0.55, roughness: 0.4 }));
    const glowMat = this.track(new THREE.MeshBasicMaterial({ color: 0x39b8c9 }));
    for (const side of [-1, 1]) {
      const trim = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.12, 2.85, 0.12)), trimMat);
      trim.position.set(side * (halfX - 0.73), 2, -(halfZ - 0.03));
      this.projection.add(trim);
      const light = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.035, 2.55, 0.04)), glowMat);
      light.position.set(side * (halfX - 0.69), 2, -(halfZ - 0.12));
      this.projection.add(light);
    }

    // =====================================================================
    // 方向语义：房间原本前后近似对称（都是柱子 + 横梁），很难分辨哪边是前。
    // 这里用「两类不同性质的建筑 + 地坪箭头」把方向钉死：
    //   前端(−Z) = 银幕 + 台口   ← 演出/观影方向，也是小车"前进"的方向
    //   后端(+Z) = 登乘平台 + 入口 ← 观众上下平台的位置
    // =====================================================================
    const accentMat = this.track(new THREE.MeshStandardMaterial({ color: 0x25313e, roughness: 0.65 }));
    const entryMat = this.track(new THREE.MeshStandardMaterial({ color: 0x414a55, roughness: 0.65, metalness: 0.3 }));

    // ---- 台口（银幕两侧立柱 + 门楣）：标记"前端/演出方向" ----
    const proscHalf = halfX - 0.8;
    for (const sx of [-1, 1]) {
      const col = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.26, 4.0, 0.26)), accentMat);
      col.position.set(sx * proscHalf, 2.0, -(halfZ - 0.34));
      this.projection.add(col);
    }
    const proscHeader = new THREE.Mesh(this.track(new THREE.BoxGeometry(proscHalf * 2 + 0.26, 0.26, 0.26)), accentMat);
    proscHeader.position.set(0, 4.05, -(halfZ - 0.34));
    this.projection.add(proscHeader);

    // ---- 登乘平台（观众入口位）：位于待机位旁、与动平台板同高 ----
    // 放在 −X 侧（默认机位在 +X 侧），既看得见又不会挡住平台。
    const deckInnerX = -1.9;
    const deckOuterX = -4.4;
    const deckZ0 = 1.8;
    const deckZ1 = 4.2;
    const deckTopY = 1.50;
    const deckW = deckInnerX - deckOuterX;
    const deckD = deckZ1 - deckZ0;
    const deckCx = (deckInnerX + deckOuterX) / 2;
    const deckCz = (deckZ0 + deckZ1) / 2;

    const deck = new THREE.Mesh(this.track(new THREE.BoxGeometry(deckW, 0.12, deckD)), entryMat);
    deck.position.set(deckCx, deckTopY - 0.06, deckCz);
    this.boarding.add(deck);
    // 四条支腿
    for (const lx of [deckInnerX - 0.14, deckOuterX + 0.14]) {
      for (const lz of [deckZ0 + 0.14, deckZ1 - 0.14]) {
        const leg = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.16, deckTopY - 0.12, 0.16)), entryMat);
        leg.position.set(lx, (deckTopY - 0.12) / 2, lz);
        this.boarding.add(leg);
      }
    }
    // A continuous ten-riser stair runs along the rear side of the landing.
    // This is a spatial study, not a building-code or accessibility certification.
    const stairWidth = 1.15;
    for (let i = 0; i < 10; i++) {
      const top = deckTopY * (i + 1) / 10;
      const z = 6.25 - i * 0.22;
      const step = new THREE.Mesh(this.track(new THREE.BoxGeometry(stairWidth, top, 0.22)), entryMat);
      step.position.set(deckCx, top / 2, z); this.boarding.add(step);
      const nosing = new THREE.Mesh(this.track(new THREE.BoxGeometry(stairWidth, 0.015, 0.02)), amberMat);
      nosing.position.set(deckCx, top + 0.008, z + 0.10); this.boarding.add(nosing);
    }
    // Stair handrails follow the full rise and remain outside the walking tread.
    for (const side of [-1, 1]) {
      const x = deckCx + side * 0.60;
      const start = new THREE.Vector3(x, 1.0, 6.38);
      const end = new THREE.Vector3(x, 2.50, 4.05);
      const delta = end.clone().sub(start);
      const handrail = new THREE.Mesh(this.track(new THREE.CylinderGeometry(0.025, 0.025, delta.length(), 12)), entryMat);
      handrail.position.copy(start).add(end).multiplyScalar(0.5);
      handrail.quaternion.setFromUnitVectors(new THREE.Vector3(0,1,0), delta.normalize());
      this.boarding.add(handrail);
      for (const t of [0, 0.5, 1]) {
        const z = 6.38 + (4.05 - 6.38) * t;
        const y = 1 + 1.5 * t;
        const post = new THREE.Mesh(this.track(new THREE.CylinderGeometry(0.02, 0.02, 1, 12)), entryMat);
        post.position.set(x, y - 0.5, z); this.boarding.add(post);
      }
    }
    // 平台边缘扶手（两根柱 + 一道横杆），提示"这是上下客区"
    for (const rz of [deckZ0 + 0.2, deckZ1 - 0.2]) {
      const rp = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.08, 0.95, 0.08)), entryMat);
      rp.position.set(deckOuterX + 0.25, deckTopY + 0.47, rz);
      this.boarding.add(rp);
    }
    const rail = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.1, 0.08, deckD - 0.3)), entryMat);
    rail.position.set(deckOuterX + 0.25, deckTopY + 0.95, deckCz);
    this.boarding.add(rail);

    // ---- 地坪行进箭头：从待机位指向动作位（−Z），最直观的前后线索 ----
    const arrowMat = this.track(new THREE.MeshStandardMaterial({ color: 0xd8a24a, roughness: 0.9 }));
    const arrowArm = (x1: number, z1: number, x2: number, z2: number) => {
      const dx = x2 - x1;
      const dz = z2 - z1;
      const len = Math.hypot(dx, dz);
      const arm = new THREE.Mesh(this.track(new THREE.BoxGeometry(len, 0.006, 0.055)), arrowMat);
      arm.position.set((x1 + x2) / 2, 0.028, (z1 + z2) / 2);
      arm.rotation.y = Math.atan2(-dz, dx);
      this.routeMarkings.add(arm);
    };
    for (const z of [1.5, -1.5, -3.3]) {
      arrowArm(0.3, z, 1.25, z - 0.65);
      arrowArm(-0.3, z, -1.25, z - 0.65);
    }

    // ---- 站台门：待机位 ↔ 动作位之间的固定门（见文件头常量处的业务说明）----
    const pillarGeo = this.track(new THREE.BoxGeometry(0.14, DOOR_OPENING_H + 0.24, 0.16));
    for (const sx of [-1, 1]) {
      const pillar = new THREE.Mesh(pillarGeo, structMat);
      pillar.position.set(sx * DOOR_OPENING_HALF, (DOOR_OPENING_H + 0.24) / 2, DOOR_Z);
      this.gate.add(pillar);
    }
    const lintel = new THREE.Mesh(
      this.track(new THREE.BoxGeometry(DOOR_OPENING_HALF * 2 + 1.2, 0.24, 0.3)),
      structMat,
    );
    lintel.position.set(0, DOOR_OPENING_H + 0.12, DOOR_Z);
    this.gate.add(lintel);

    // 门扇：半透明面板 + 边框。刻意做成可透视——关门时仍能看见门后平台状态。
    const leafMat = this.track(new THREE.MeshStandardMaterial({
      color: 0xbcd4e4,
      roughness: 0.3,
      metalness: 0.1,
      transparent: true,
      opacity: 0.09,
      side: THREE.DoubleSide,
      depthWrite: false,
    }));
    // Fixed side glazing completes the audience/ride separation; only the central leaves move.
    for (const side of [-1, 1]) {
      const wing = new THREE.Mesh(this.track(new THREE.BoxGeometry(ROOM.halfX - DOOR_OPENING_HALF, DOOR_LEAF_H, 0.035)), leafMat);
      wing.position.set(side * (ROOM.halfX + DOOR_OPENING_HALF) / 2, DOOR_LEAF_H / 2 + 0.04, DOOR_Z);
      this.gate.add(wing);
      const endPost = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.06, DOOR_OPENING_H, 0.06)), structMat);
      endPost.position.set(side * (ROOM.halfX - 0.1), DOOR_OPENING_H / 2, DOOR_Z);this.gate.add(endPost);
    }
    const panelGeo = this.track(new THREE.BoxGeometry(DOOR_LEAF_W, DOOR_LEAF_H, 0.05));
    const barVertGeo = this.track(new THREE.BoxGeometry(0.035, DOOR_LEAF_H, 0.06));
    const barHorzGeo = this.track(new THREE.BoxGeometry(DOOR_LEAF_W, 0.035, 0.06));
    for (const side of [-1, 1]) {
      const leaf = new THREE.Group();
      const panel = new THREE.Mesh(panelGeo, leafMat);
      panel.position.y = DOOR_LEAF_H / 2 + 0.04;
      leaf.add(panel);
      for (const bx of [-1, 1]) {
        const bar = new THREE.Mesh(barVertGeo, structMat);
        bar.position.set(bx * (DOOR_LEAF_W / 2 - 0.04), DOOR_LEAF_H / 2 + 0.04, 0);
        leaf.add(bar);
      }
      for (const by of [0.04, DOOR_LEAF_H + 0.04]) {
        const bar = new THREE.Mesh(barHorzGeo, structMat);
        bar.position.set(0, by, 0);
        leaf.add(bar);
      }
      leaf.position.set(side * DOOR_CLOSED_CENTER, 0, DOOR_Z);
      this.doorLeaves.push({ group: leaf, side });
      this.gate.add(leaf);
    }
  }

  /** Layout affects static scenery only; door, rails and feedback geometry stay truthful. */
  setLayout(layout: RoomLayout): void {
    this.layout = layout;
    this.premium.group.visible = layout === 'premium';
    this.architecture.visible = layout === 'theater';
    this.exhibitionMounts.visible = layout === 'exhibition';
    this.projection.visible = layout !== 'service';
    this.updateVenueVisibility();
  }

  setAuditorium(enabled: boolean): void {
    this.auditorium = enabled;
    this.premium.setAuditorium(enabled);
    this.updateVenueVisibility();
  }

  private updateVenueVisibility(): void {
    this.gate.visible = !this.auditorium && this.venueMode === 'track';
    this.boarding.visible = !this.auditorium && this.layout !== 'service';
    this.routeMarkings.visible = this.diagnostics && !this.auditorium;
  }

  setDiagnostics(enabled:boolean):void {this.diagnostics=enabled;this.updateVenueVisibility();}

  setInteriorStyle(style: InteriorStyle): void { this.premium.setStyle(style); }

  updateScreen(deltaMs: number): void { this.brandScreen?.update(deltaMs); }

  setVenueMode(mode: VenueMode): void {
    this.venueMode = mode;
    this.updateVenueVisibility();
    this.boarding.position.z = mode === 'direct' ? -5.2 : 0;
  }

  updateCutaway(cameraHeight: number): void {
    this.premium.ceiling.visible = cameraHeight < ROOM.height;
  }

  setScenePreset(preset: 'cinema' | 'studio' | 'inspection'): void {
    const enabled = preset === 'cinema';
    this.floorMaterial.color.setHex(enabled ? 0x1a222c : preset === 'studio' ? 0x8d979f : 0xdde3e2);
    this.screenMaterial.color.setHex(this.brandScreen ? 0xffffff : enabled ? 0x8aaec1 : 0xc9d8e4);
    this.screenMaterial.opacity = 1;
    this.floorMaterial.roughness = preset === 'studio' ? 0.65 : 0.92;
    if (this.grid) this.grid.visible = preset === 'inspection';
  }

  /**
   * 站台门开合：`percent` 0 = 关闭（两扇在中间合拢封住门洞），100 = 完全打开
   * （滑到门框外侧）。由 AD[16] `door_position_percent` 驱动。
   */
  setDoorOpen(percent: number): void {
    const t = Math.max(0, Math.min(1, (Number.isFinite(percent) ? percent : 0) / 100));
    const centre = DOOR_CLOSED_CENTER + (DOOR_OPEN_CENTER - DOOR_CLOSED_CENTER) * t;
    for (const leaf of this.doorLeaves) {
      leaf.group.position.x = leaf.side * centre;
    }
  }

  private track<T extends { dispose(): void }>(resource: T): T {
    this.disposables.push(resource);
    return resource;
  }

  dispose(): void {
    this.brandScreen?.dispose();
    this.premium.dispose();
    for (const resource of this.disposables) {
      resource.dispose();
    }
    this.disposables.length = 0;
  }
}
