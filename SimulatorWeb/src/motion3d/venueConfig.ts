/** Presentation variants never write device channels or alter backend interlocks. */
export type VenueMode = 'track' | 'direct';
export const VENUE = { halfX: 8, halfZ: 10, height: 7.2 } as const;

export function carrierPosition(mode: VenueMode, feedbackPercent: number): number {
  if (mode === 'direct') return -2.6;
  const t = Math.max(0, Math.min(100, Number.isFinite(feedbackPercent) ? feedbackPercent : 0)) / 100;
  return 2.6 - 5.2 * t;
}
