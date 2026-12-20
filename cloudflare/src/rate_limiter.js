const MINUTE = 60 * 1000;
export const IP_SHORT_LIMIT = { limit: 5, periodMs: 10 * MINUTE, key: 'short' };
export const IP_DAY_LIMIT = { limit: 20, periodMs: 24 * 60 * MINUTE, key: 'day' };
export const GLOBAL_DAY_LIMIT = { limit: 1000, periodMs: 24 * 60 * MINUTE, key: 'global' };

export function consumeWindow(saved, rule, now) {
  const state = saved && saved.resetAt > now
    ? { count: saved.count, resetAt: saved.resetAt }
    : { count: 0, resetAt: now + rule.periodMs };
  if (state.count >= rule.limit) {
    return { allowed: false, retryAfter: Math.max(1, Math.ceil((state.resetAt - now) / 1000)), state };
  }
  state.count += 1;
  return { allowed: true, retryAfter: 0, state };
}

export class SupportRateLimiter {
  constructor(state) {
    this.state = state;
  }

  fetch(request) {
    const scope = new URL(request.url).pathname === '/global' ? 'global' : 'ip';
    const rules = scope === 'global' ? [GLOBAL_DAY_LIMIT] : [IP_SHORT_LIMIT, IP_DAY_LIMIT];
    const outcome = this.state.storage.transactionSync(() => {
      const now = Date.now();
      const computed = rules.map((rule) => consumeWindow(this.state.storage.kv.get(rule.key), rule, now));
      const retryAfter = computed.reduce((max, item) => (item.allowed ? max : Math.max(max, item.retryAfter)), 0);
      if (retryAfter === 0) {
        for (let i = 0; i < rules.length; i += 1) {
          this.state.storage.kv.put(rules[i].key, computed[i].state);
        }
      }
      return { allowed: retryAfter === 0, retryAfter };
    });
    return Response.json(outcome);
  }
}
