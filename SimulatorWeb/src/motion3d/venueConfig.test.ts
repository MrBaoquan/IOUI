import { describe, expect, it } from 'vitest';
import { carrierPosition, VENUE } from './venueConfig';

describe('venue variants', () => {
  it('shows direct boarding as stationary even when an unrelated carrier signal changes', () => {
    expect(carrierPosition('direct', 0)).toBe(-2.6);
    expect(carrierPosition('direct', 100)).toBe(-2.6);
  });
  it('preserves track feedback travel and bounds invalid feedback', () => {
    expect(carrierPosition('track', 0)).toBe(2.6);
    expect(carrierPosition('track', 100)).toBe(-2.6);
    expect(carrierPosition('track', 50)).toBe(0);
    expect(carrierPosition('track', NaN)).toBe(2.6);
    expect(carrierPosition('track', 200)).toBe(-2.6);
  });
  it('provides 320 square metres without changing the physical platform scale', () => {
    expect(VENUE.halfX * VENUE.halfZ * 4).toBe(320);
    expect(VENUE.height).toBe(7.2);
  });
});
