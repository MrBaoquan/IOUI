import type { InstancesResponse, SimulatorSnapshot } from '../types';

async function json<T>(path: string, options?: RequestInit): Promise<T> {
  const response = await fetch(path, options);
  if (!response.ok) {
    throw new Error(`${response.status} ${response.statusText}`);
  }
  return (await response.json()) as T;
}

export const simulatorApi = {
  instances: () => json<InstancesResponse>('/api/instances'),
  snapshot: (deviceIndex: number) => json<SimulatorSnapshot>(`/api/instances/${deviceIndex}/snapshot`),
  capabilities: (deviceIndex: number) => json<unknown>(`/api/instances/${deviceIndex}/capabilities`),
  command: (deviceIndex: number, name: string) => json<{ accepted: boolean }>(`/api/instances/${deviceIndex}/commands/${name}`, { method: 'POST' }),
  setIo: (deviceIndex: number, kind: string, channel: number, value: number) => json<{ accepted: boolean }>(`/api/instances/${deviceIndex}/io/${kind}/${channel}/${value}`, { method: 'POST' }),
};