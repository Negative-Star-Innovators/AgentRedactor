import test from 'node:test';
import assert from 'node:assert/strict';
import { SupportRateLimiter, consumeWindow, IP_SHORT_LIMIT, IP_DAY_LIMIT, GLOBAL_DAY_LIMIT } from '../src/rate_limiter.js';

function makeStorageState() {
  const map = new Map();
  return {
    map,
    state: {
      storage: {
        transactionSync(fn) {
          return fn();
        },
        kv: {
          get(key) { return map.get(key); },
          put(key, value) { map.set(key, value); },
        },
      },
    },
  };
}

test('short IP window allows five reports and limits the sixth', () => {
  const now = 1_000_000;
  let state;
  for (let index = 0; index < IP_SHORT_LIMIT.limit; index += 1) {
    const result = consumeWindow(state, IP_SHORT_LIMIT, now);
    assert.equal(result.allowed, true);
    state = result.state;
  }
  const rejected = consumeWindow(state, IP_SHORT_LIMIT, now + 1);
  assert.equal(rejected.allowed, false);
  assert.ok(rejected.retryAfter > 0);
  const reset = consumeWindow(rejected.state, IP_SHORT_LIMIT, rejected.state.resetAt);
  assert.equal(reset.allowed, true);
  assert.equal(reset.state.count, 1);
});

test('daily limits are independent', () => {
  assert.equal(IP_DAY_LIMIT.limit, 20);
  assert.equal(GLOBAL_DAY_LIMIT.limit, 1000);
  const now = 1_000_000;
  let state;
  for (let index = 0; index < IP_DAY_LIMIT.limit; index += 1) {
    state = consumeWindow(state, IP_DAY_LIMIT, now).state;
  }
  assert.equal(consumeWindow(state, IP_DAY_LIMIT, now).allowed, false);
  assert.equal(consumeWindow(undefined, GLOBAL_DAY_LIMIT, now).allowed, true);
});

test('SQLite DO limiter uses sync kv inside transactionSync and does not burn daily quota on rejected requests', async () => {
  const { state, map } = makeStorageState();
  const limiter = new SupportRateLimiter(state);
  for (let i = 0; i < 5; i += 1) {
    const res = limiter.fetch(new Request('https://rate-limit/ip', { method: 'POST' }));
    assert.equal(res instanceof Response, true);
    assert.equal((await res.json()).allowed, true);
  }
  assert.equal(map.get('day').count, 5);
  const blocked = await limiter.fetch(new Request('https://rate-limit/ip', { method: 'POST' })).json();
  assert.equal(blocked.allowed, false);
  assert.ok(blocked.retryAfter > 0);
  assert.equal(map.get('short').count, 5);
  assert.equal(map.get('day').count, 5);

  const globalRes = await limiter.fetch(new Request('https://rate-limit/global', { method: 'POST' })).json();
  assert.equal(globalRes.allowed, true);
  assert.equal(map.get('global').count, 1);
});

test('consumeWindow does not mutate saved objects in place', () => {
  const saved = { count: 1, resetAt: 2_000_000 };
  consumeWindow(saved, IP_SHORT_LIMIT, 1_000_000);
  assert.equal(saved.count, 1);
});
