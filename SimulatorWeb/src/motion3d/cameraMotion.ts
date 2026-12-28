export function cinematicEase(t:number):number {
  const x=Math.max(0,Math.min(1,t));return x*x*x*(x*(x*6-15)+10);
}
