const MINUTE = 60 * 1000;
export const IP_SHORT_LIMIT = { limit: 5, periodMs: 10 * MINUTE, key: 'short' };
export const IP_DAY_LIMIT = { limit: 20, periodMs: 24 * 60 * MINUTE, key: 'day' };
export const GLOBAL_DAY_LIMIT = { limit: 200, periodMs: 24 * 60 * MINUTE, key: 'global' };

export function consumeWindow(saved, rule, now) {
  const state = saved && saved.resetAt > now
    ? saved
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

  async fetch(request) {
    const { scope } = await request.json();
    return this.state.blockConcurrencyWhile(async () => {
      const now = Date.now();
      const rules = scope === 'global' ? [GLOBAL_DAY_LIMIT] : [IP_SHORT_LIMIT, IP_DAY_LIMIT];
      let retryAfter = 0;
      for (const rule of rules) {
        const saved = await this.state.storage.get(rule.key);
        const result = consumeWindow(saved, rule, now);
        await this.state.storage.put(rule.key, result.state);
        if (!result.allowed) retryAfter = Math.max(retryAfter, result.retryAfter);
      }
      return Response.json({ allowed: retryAfter === 0, retryAfter });
    });
  }
}
