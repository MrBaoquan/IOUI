/** Bounded rolling frame intervals; measures browser delivery, not GPU execution time. */
export class FrameMetrics {
  private intervals: number[] = [];
  private hidden = false;

  reset(): void { this.intervals = []; }

  setHidden(hidden: boolean): void {
    if (hidden !== this.hidden) this.reset();
    this.hidden = hidden;
  }

  add(intervalMs: number): void {
    if (this.hidden || !Number.isFinite(intervalMs) || intervalMs <= 0) return;
    this.intervals.push(intervalMs);
    if (this.intervals.length > 180) this.intervals.shift();
  }

  snapshot(): { samples: number; fps: number; p95Ms: number } {
    const samples = this.intervals.length;
    if (!samples) return { samples: 0, fps: 0, p95Ms: 0 };
    const sorted = [...this.intervals].sort((a, b) => a - b);
    const average = this.intervals.reduce((sum, value) => sum + value, 0) / samples;
    return { samples, fps: 1000 / average, p95Ms: sorted[Math.ceil(samples * 0.95) - 1] };
  }
}
