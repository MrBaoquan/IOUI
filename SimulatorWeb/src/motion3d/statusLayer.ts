// 基础信号控制类的三维表达层。
//
// 设计原则：把"协议里的布尔状态"映射成"现场一眼能看懂的物理指示"，
// 而不是在场景里堆文字。
//
//   system_ready / motion_enabled  → 灯柱绿灯（就绪/使能）
//   alarm_active                   → 灯柱黄灯
//   fault_active / emergency_stop  → 灯柱红灯（急停闪烁）+ 地面红色脉冲环
//   homed                          → 地面绿色回零环
//   busy                           → 平台上方旋转环（执行中）
//   speed_level                    → 座舱上的速度条形表
//
// 只读：本层不写回任何通道。

import * as THREE from 'three';
import type { MotionViewStatus } from './types';

export interface StatusLayerParents {
  /** 座舱（随小车移动）。 */
  cabin: THREE.Object3D;
  /** 载具（地面环）。 */
  carrier: THREE.Object3D;
  /** 动平台（执行环）。 */
  platform: THREE.Object3D;
}

export interface StatusLayerOptions {
  beacon: { x: number; y: number; z: number };
  /** 地面环半径（略大于底座）。 */
  ringRadius: number;
  /** 速度表所在位置与高度。 */
  gauge: { x: number; y: number; z: number; height: number };
}

interface Lamp {
  mesh: THREE.Mesh;
  material: THREE.MeshStandardMaterial;
}

export class StatusLayer {
  private readonly beacon: THREE.Group;
  private readonly lamps: { green: Lamp; amber: Lamp; red: Lamp };
  private readonly homeRing: THREE.Mesh;
  private readonly emergencyRing: THREE.Mesh;
  private readonly busyRing: THREE.Mesh;
  private readonly gaugeFill: THREE.Mesh;
  private readonly gauge: THREE.Group;
  private diagnostics = false;
  private readonly gaugeFillMaterial: THREE.MeshStandardMaterial;
  private readonly disposables: Array<{ dispose(): void }> = [];
  private elapsedMs = 0;

  constructor(parents: StatusLayerParents, options: StatusLayerOptions) {
    // ---- 灯柱 ----
    this.beacon = new THREE.Group();
    this.beacon.position.set(options.beacon.x, options.beacon.y, options.beacon.z);

    const pole = this.mesh(this.track(new THREE.CylinderGeometry(0.02, 0.02, 0.36, 8)), 0x3a444e, 0x000000, 0);
    pole.position.y = 0.18;
    this.beacon.add(pole);

    const lamp = (color: number, y: number): Lamp => {
      const material = this.track(new THREE.MeshStandardMaterial({
        color: 0x2a3138,
        emissive: new THREE.Color(color),
        emissiveIntensity: 0.04,
        roughness: 0.4,
      }));
      const mesh = new THREE.Mesh(this.track(new THREE.SphereGeometry(0.055, 12, 10)), material);
      mesh.position.y = y;
      this.beacon.add(mesh);
      return { mesh, material };
    };

    this.lamps = {
      red: lamp(0xd92b2b, 0.4),
      amber: lamp(0xe0a021, 0.27),
      green: lamp(0x18a05e, 0.14),
    };
    parents.cabin.add(this.beacon);

    // ---- 地面环：回零（绿） / 急停（红，脉冲） ----
    this.homeRing = this.flatRing(options.ringRadius, 0x18a05e, 0.9);
    this.homeRing.position.y = 0.02;
    parents.carrier.add(this.homeRing);

    this.emergencyRing = this.flatRing(options.ringRadius + 0.35, 0xd92b2b, 0.55);
    this.emergencyRing.position.y = 0.03;
    parents.carrier.add(this.emergencyRing);

    // ---- 执行中旋转环 ----
    this.busyRing = new THREE.Mesh(
      this.track(new THREE.TorusGeometry(0.72, 0.018, 8, 48)),
      this.track(new THREE.MeshStandardMaterial({ color: 0x0f766e, emissive: 0x0f766e, emissiveIntensity: 0.5, roughness: 0.5 })),
    );
    this.busyRing.rotation.x = Math.PI / 2;
    this.busyRing.position.y = 0.09;
    parents.platform.add(this.busyRing);

    // ---- 速度条形表 ----
    const gauge = new THREE.Group();
    this.gauge = gauge;
    gauge.position.set(options.gauge.x, options.gauge.y, options.gauge.z);
    const plate = this.mesh(this.track(new THREE.BoxGeometry(0.1, options.gauge.height, 0.04)), 0x222a31, 0x000000, 0);
    gauge.add(plate);
    this.gaugeFillMaterial = this.track(new THREE.MeshStandardMaterial({
      color: 0x0f766e,
      emissive: 0x0f766e,
      emissiveIntensity: 0.35,
      roughness: 0.5,
    }));
    this.gaugeFill = new THREE.Mesh(this.track(new THREE.BoxGeometry(0.11, 1, 0.05)), this.gaugeFillMaterial);
    this.gaugeFill.scale.y = 0.001;
    gauge.add(this.gaugeFill);
    parents.cabin.add(gauge);
    this.gaugeHeight = options.gauge.height;
    this.setDiagnostics(false);
  }

  setDiagnostics(enabled:boolean):void {
    this.diagnostics=enabled;
    this.beacon.visible=enabled;this.gauge.visible=enabled;
    if(!enabled){this.homeRing.visible=false;this.busyRing.visible=false;this.emergencyRing.visible=false;}
  }

  private readonly gaugeHeight: number;

  private track<T extends { dispose(): void }>(resource: T): T {
    this.disposables.push(resource);
    return resource;
  }

  private mesh(geometry: THREE.BufferGeometry, color: number, emissive: number, emissiveIntensity: number): THREE.Mesh {
    const material = this.track(new THREE.MeshStandardMaterial({ color, emissive, emissiveIntensity, roughness: 0.7 }));
    return new THREE.Mesh(geometry, material);
  }

  private flatRing(radius: number, color: number, opacity: number): THREE.Mesh {
    const material = this.track(new THREE.MeshBasicMaterial({ color, transparent: true, opacity, depthWrite: false }));
    const ring = new THREE.Mesh(this.track(new THREE.TorusGeometry(radius, 0.02, 8, 64)), material);
    ring.rotation.x = Math.PI / 2;
    return ring;
  }

  update(status: MotionViewStatus, dtMs: number): void {
    this.elapsedMs += dtMs;

    // 灯柱：绿=就绪/使能，黄=告警，红=故障/急停（急停闪烁）
    const green = status.systemReady || status.motionEnabled;
    const amber = status.alarmActive && !status.faultActive;
    const red = status.faultActive || status.emergencyActive;
    const blink = status.emergencyActive ? (Math.sin(this.elapsedMs / 140) > 0 ? 1 : 0.08) : 1;
    this.lamps.green.material.emissiveIntensity = green ? 0.9 : 0.04;
    this.lamps.amber.material.emissiveIntensity = amber ? 0.9 : 0.04;
    this.lamps.red.material.emissiveIntensity = red ? 0.95 * blink : 0.04;

    // 回零环：已回零常亮
    (this.homeRing.material as THREE.MeshBasicMaterial).opacity = status.homed ? 0.85 : 0;
    this.homeRing.visible = this.diagnostics && status.homed;

    // 急停环：脉冲
    this.emergencyRing.visible = this.diagnostics && status.emergencyActive;
    if (status.emergencyActive) {
      const pulse = 0.35 + 0.45 * (0.5 + 0.5 * Math.sin(this.elapsedMs / 260));
      (this.emergencyRing.material as THREE.MeshBasicMaterial).opacity = pulse;
    }

    // 执行中环：旋转
    this.busyRing.visible = this.diagnostics && status.busy;
    if (status.busy) {
      this.busyRing.rotation.z += dtMs * 0.004;
    }

    // 速度表：0..1 高度
    const ratio = Math.max(0.001, Math.min(1, status.speedRatio));
    this.gaugeFill.scale.y = ratio;
    this.gaugeFill.position.y = -(this.gaugeHeight / 2) + (this.gaugeHeight * ratio) / 2;
    this.gaugeFillMaterial.color.setHex(ratio > 0.75 ? 0xb45309 : 0x0f766e);
    this.gaugeFillMaterial.emissive.setHex(ratio > 0.75 ? 0xb45309 : 0x0f766e);
  }

  dispose(): void {
    for (const resource of this.disposables) {
      resource.dispose();
    }
    this.disposables.length = 0;
  }
}
