import { afterEach, describe, expect, it, vi } from 'vitest';
import { BrandScreen } from './brandScreen';

afterEach(() => { vi.restoreAllMocks(); });

describe('brand idle animation', () => {
  it('labels decorative content and limits texture refresh frequency', () => {
    const fillText=vi.fn();
    const context={createLinearGradient:()=>({addColorStop:vi.fn()}),fillRect:vi.fn(),beginPath:vi.fn(),moveTo:vi.fn(),lineTo:vi.fn(),stroke:vi.fn(),fillText};
    vi.spyOn(HTMLCanvasElement.prototype,'getContext').mockReturnValue(context as unknown as CanvasRenderingContext2D);
    const screen=new BrandScreen();
    expect(fillText.mock.calls.some(call=>call[0]==='安达创展')).toBe(true);
    expect(fillText.mock.calls.some(call=>call[0]==='集成式动感影院播控平台')).toBe(true);
    expect(fillText.mock.calls.some(call=>call[0]==='动感平台播控系统')).toBe(false);
    expect(fillText.mock.calls.some(call=>call[0]==='品牌待机动画 · 非设备反馈')).toBe(true);
    const initial=screen.texture.version;
    screen.update(16);
    expect(screen.texture.version).toBe(initial);
    screen.update(100);
    expect(screen.texture.version).toBeGreaterThan(initial);
    const dispose=vi.spyOn(screen.texture,'dispose');screen.dispose();expect(dispose).toHaveBeenCalledOnce();
  });
});

