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

export interface RoomBounds {
  /** 半宽（X 方向，米）。 */
  halfX: number;
  /** 半深（Z 方向，米）。 */
  halfZ: number;
  /** 净高（米）。 */
  height: number;
}

/** 放映厅尺寸：11m × 13m × 4.4m。沿 Z 是长边——小车轨道沿 Z、银幕在 −Z 端，
 *  因此房间做成"纵深大于面宽"更贴合实际布局（原来是 12×12 的方厅）。 */
export const ROOM: RoomBounds = { halfX: 5.5, halfZ: 6.5, height: 4.4 };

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


export class RoomLayer {
  readonly group = new THREE.Group();
  private readonly disposables: Array<{ dispose(): void }> = [];
  /** 站台门的两扇门叶（随 door_position_percent 开合）。 */
  private readonly doorLeaves: Array<{ group: THREE.Group; side: number }> = [];

  constructor() {
    const { halfX, halfZ, height } = ROOM;
    const inset = ROOM_TRUSS_INSET;
    const beam = ROOM_BEAM;
    const trussY = ROOM_TRUSS_Y;

    const floorMat = this.track(new THREE.MeshStandardMaterial({ color: 0xdde3e2, roughness: 1 }));
    const structMat = this.track(new THREE.MeshStandardMaterial({ color: 0x5a6672, roughness: 0.75 }));
    // 银幕：半透明浅蓝面板，放在后墙，从默认视角看正好在平台背后。
    // 稍微压深一点，让雪/雾这类浅色粒子在它前面能显出层次。
    const screenMat = this.track(new THREE.MeshStandardMaterial({
      color: 0xc9d8e4,
      roughness: 0.9,
      transparent: true,
      opacity: 0.55,
      side: THREE.DoubleSide,
    }));

    // ---- 地坪 ----
    const floor = new THREE.Mesh(this.track(new THREE.PlaneGeometry(halfX * 2, halfZ * 2)), floorMat);
    floor.rotation.x = -Math.PI / 2;
    this.group.add(floor);

    const grid = new THREE.GridHelper(halfX * 2, Math.round(halfX * 2), 0x9aab9c, 0xc3d0c4);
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
      this.group.add(m);
    };
    const beamAlongZ = (x: number) => {
      const m = new THREE.Mesh(this.track(new THREE.BoxGeometry(beam, beam, alongZ * 2)), structMat);
      m.position.set(x, trussY, 0);
      this.group.add(m);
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
        this.group.add(post);
      }
    }

    // ---- 墙面横梁：喷头 / 风机 / 加热器的安装轨 ----
    // 只覆盖设备实际所在的 Z 区间(±3.2)，不通长到墙角：通长时近侧那根横梁会
    // 从相机旁边斜穿整个画面，正好压在平台上。
    const deviceRailLength = 6.4;
    for (const sx of [-1, 1]) {
      const rail = new THREE.Mesh(this.track(new THREE.BoxGeometry(beam * 0.8, beam * 0.8, deviceRailLength)), structMat);
      rail.position.set(sx * (halfX - 0.18), 1.85, 0);
      this.group.add(rail);
    }

    // ---- 银幕（后墙）----
    const screen = new THREE.Mesh(this.track(new THREE.PlaneGeometry(halfX * 2 - 1.6, 2.6)), screenMat);
    screen.position.set(0, 2.0, -(halfZ - 0.1));
    this.group.add(screen);

    // =====================================================================
    // 方向语义：房间原本前后近似对称（都是柱子 + 横梁），很难分辨哪边是前。
    // 这里用「两类不同性质的建筑 + 地坪箭头」把方向钉死：
    //   前端(−Z) = 银幕 + 台口   ← 演出/观影方向，也是小车"前进"的方向
    //   后端(+Z) = 登乘平台 + 入口 ← 观众上下平台的位置
    // =====================================================================
    const accentMat = this.track(new THREE.MeshStandardMaterial({ color: 0x0f766e, roughness: 0.65 }));
    const entryMat = this.track(new THREE.MeshStandardMaterial({ color: 0xd08a2e, roughness: 0.7 }));

    // ---- 台口（银幕两侧立柱 + 门楣）：标记"前端/演出方向" ----
    const proscHalf = halfX - 0.8;
    for (const sx of [-1, 1]) {
      const col = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.26, 4.0, 0.26)), accentMat);
      col.position.set(sx * proscHalf, 2.0, -(halfZ - 0.34));
      this.group.add(col);
    }
    const proscHeader = new THREE.Mesh(this.track(new THREE.BoxGeometry(proscHalf * 2 + 0.26, 0.26, 0.26)), accentMat);
    proscHeader.position.set(0, 4.05, -(halfZ - 0.34));
    this.group.add(proscHeader);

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
    this.group.add(deck);
    // 四条支腿
    for (const lx of [deckInnerX - 0.14, deckOuterX + 0.14]) {
      for (const lz of [deckZ0 + 0.14, deckZ1 - 0.14]) {
        const leg = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.16, deckTopY - 0.12, 0.16)), entryMat);
        leg.position.set(lx, (deckTopY - 0.12) / 2, lz);
        this.group.add(leg);
      }
    }
    // 外侧三级踏步（观众由此上台）
    for (const [i, top] of [1.14, 0.76, 0.38].entries()) {
      const step = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.36, top, deckD * 0.6)), entryMat);
      step.position.set(deckOuterX - 0.18 - i * 0.36, top / 2, deckCz);
      this.group.add(step);
    }
    // 平台边缘扶手（两根柱 + 一道横杆），提示"这是上下客区"
    for (const rz of [deckZ0 + 0.2, deckZ1 - 0.2]) {
      const rp = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.08, 0.95, 0.08)), entryMat);
      rp.position.set(deckOuterX + 0.25, deckTopY + 0.47, rz);
      this.group.add(rp);
    }
    const rail = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.1, 0.08, deckD - 0.3)), entryMat);
    rail.position.set(deckOuterX + 0.25, deckTopY + 0.95, deckCz);
    this.group.add(rail);

    // ---- 地坪行进箭头：从待机位指向动作位（−Z），最直观的前后线索 ----
    const arrowMat = this.track(new THREE.MeshStandardMaterial({ color: 0xd8a24a, roughness: 0.9 }));
    const arrowArm = (x1: number, z1: number, x2: number, z2: number) => {
      const dx = x2 - x1;
      const dz = z2 - z1;
      const len = Math.hypot(dx, dz);
      const arm = new THREE.Mesh(this.track(new THREE.BoxGeometry(len, 0.02, 0.2)), arrowMat);
      arm.position.set((x1 + x2) / 2, 0.028, (z1 + z2) / 2);
      arm.rotation.y = Math.atan2(-dz, dx);
      this.group.add(arm);
    };
    for (const z of [1.5, -1.5, -3.3]) {
      arrowArm(0.3, z, 1.25, z - 0.65);
      arrowArm(-0.3, z, -1.25, z - 0.65);
    }

    // ---- 站台门：待机位 ↔ 动作位之间的固定门（见文件头常量处的业务说明）----
    const pillarGeo = this.track(new THREE.BoxGeometry(0.22, DOOR_OPENING_H + 0.24, 0.22));
    for (const sx of [-1, 1]) {
      const pillar = new THREE.Mesh(pillarGeo, structMat);
      pillar.position.set(sx * DOOR_OPENING_HALF, (DOOR_OPENING_H + 0.24) / 2, DOOR_Z);
      this.group.add(pillar);
    }
    const lintel = new THREE.Mesh(
      this.track(new THREE.BoxGeometry(DOOR_OPENING_HALF * 2 + 1.2, 0.24, 0.3)),
      structMat,
    );
    lintel.position.set(0, DOOR_OPENING_H + 0.12, DOOR_Z);
    this.group.add(lintel);

    // 门扇：半透明面板 + 边框。刻意做成可透视——关门时仍能看见门后平台状态。
    const leafMat = this.track(new THREE.MeshStandardMaterial({
      color: 0xbcd4e4,
      roughness: 0.3,
      metalness: 0.1,
      transparent: true,
      opacity: 0.22,
      side: THREE.DoubleSide,
      depthWrite: false,
    }));
    const panelGeo = this.track(new THREE.BoxGeometry(DOOR_LEAF_W, DOOR_LEAF_H, 0.05));
    const barVertGeo = this.track(new THREE.BoxGeometry(0.08, DOOR_LEAF_H, 0.1));
    const barHorzGeo = this.track(new THREE.BoxGeometry(DOOR_LEAF_W, 0.08, 0.1));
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
      this.group.add(leaf);
    }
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
    for (const resource of this.disposables) {
      resource.dispose();
    }
    this.disposables.length = 0;
  }
}
