// 联动规则的纯逻辑，抽出来以便单测（App.vue 的 evaluateRules 直接复用）。
//
// 语义：当源通道值满足条件时，把目标通道置为 whenTrue；否则置为 whenFalse
// （whenFalse 为 null 表示仅在条件成立时触发，不主动回置）。

export type RuleOp = '>=' | '<=' | '==' | '!=';

export interface RuleLike {
  op: RuleOp;
  threshold: number;
  whenTrue: number;
  whenFalse: number | null;
}

export function ruleConditionMatches(op: RuleOp, value: number, threshold: number): boolean {
  switch (op) {
    case '>=':
      return value >= threshold;
    case '<=':
      return value <= threshold;
    case '==':
      return value === threshold;
    case '!=':
      return value !== threshold;
    default:
      return false;
  }
}

/** 条件结果对应的目标写入值；返回 null 表示本次不写。 */
export function ruleTargetValue(rule: RuleLike, matched: boolean): number | null {
  if (matched) {
    return rule.whenTrue;
  }
  return rule.whenFalse;
}
