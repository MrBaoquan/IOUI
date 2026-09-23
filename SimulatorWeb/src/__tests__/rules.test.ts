import { describe, expect, it } from 'vitest';
import { ruleConditionMatches, ruleTargetValue } from '../rules';

describe('ruleConditionMatches', () => {
  it('支持 >= / <= / == / != 四种比较', () => {
    expect(ruleConditionMatches('>=', 5, 5)).toBe(true);
    expect(ruleConditionMatches('>=', 4, 5)).toBe(false);
    expect(ruleConditionMatches('<=', 4, 5)).toBe(true);
    expect(ruleConditionMatches('==', 5, 5)).toBe(true);
    expect(ruleConditionMatches('!=', 5, 5)).toBe(false);
  });

  it('负值与 0 阈值正确比较', () => {
    expect(ruleConditionMatches('<=', -1, 0)).toBe(true);
    expect(ruleConditionMatches('>=', 0, 1)).toBe(false);
  });
});

describe('ruleTargetValue', () => {
  it('条件成立写入 whenTrue', () => {
    expect(ruleTargetValue({ op: '>=', threshold: 1, whenTrue: 7, whenFalse: 0 }, true)).toBe(7);
  });

  it('条件不成立写入 whenFalse', () => {
    expect(ruleTargetValue({ op: '>=', threshold: 1, whenTrue: 7, whenFalse: 0 }, false)).toBe(0);
  });

  it('whenFalse 为 null 时表示不主动回置', () => {
    expect(ruleTargetValue({ op: '>=', threshold: 1, whenTrue: 7, whenFalse: null }, false)).toBeNull();
  });
});
