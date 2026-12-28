export type IoKind = 'do' | 'di' | 'ad';

export interface SimulatorIoSnapshot {
  counts: Record<IoKind, number>;
  do: number[];
  /**
   * DO 的浮点无损镜像（ABI v2）。插件实现 `SetDeviceDOF` 时提供，值就是工程量本身
   * （deg / mm），不再有 1 单位量化；未提供时消费方应回落到 `do`。
   */
  do_f?: number[];
  di: number[];
  ad: number[];
}

export interface SimulatorMotionSnapshot {
  enabled: boolean;
  emergency: boolean;
  alarm: boolean;
  fault: boolean;
  pitch: number;
  yaw: number;
  roll: number;
  x: number;
  y: number;
  z: number;
  angle: number;
  speed_level: number;
}

export interface SimulatorSnapshot {
  plugin_name: string;
  preset: string;
  io: SimulatorIoSnapshot;
  array?: {
    simulation: boolean;
    managed: boolean;
    enabled: boolean;
    frames: number;
    dmx_slots: number[];
  };
  motion?: SimulatorMotionSnapshot;
  door: {
    position_percent: number;
    angle: number;
    opened: boolean;
    closed: boolean;
    opening: boolean;
    closing: boolean;
  };
  lap_bar?: {
    position_percent: number;
    locked: boolean;
    down_done: boolean;
    up_done: boolean;
    moving: boolean;
  };
  carrier?: {
    position_percent: number;
    at_presentation: boolean;
    at_parked: boolean;
    moving_to_presentation: boolean;
    moving_to_parked: boolean;
    holding: boolean;
  };
  effects: Record<string, number>;
  ui: Record<string, unknown>;
}

export interface SimulatorInstance {
  device_index: number;
  snapshot?: SimulatorSnapshot;
}

export interface InstancesResponse {
  instances: SimulatorInstance[];
}

export interface SocketMessage {
  type: string;
  device_index: number;
  payload: unknown;
}
