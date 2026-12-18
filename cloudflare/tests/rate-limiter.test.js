import test from 'node:test';
import assert from 'node:assert/strict';
import { consumeWindow, IP_SHORT_LIMIT, IP_DAY_LIMIT, GLOBAL_DAY_LIMIT } from '../src/rate_limiter.js';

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
  assert.equal(GLOBAL_DAY_LIMIT.limit, 200);
  const now = 1_000_000;
  let state;
  for (let index = 0; index < IP_DAY_LIMIT.limit; index += 1) {
    state = consumeWindow(state, IP_DAY_LIMIT, now).state;
  }
  assert.equal(consumeWindow(state, IP_DAY_LIMIT, now).allowed, false);
  assert.equal(consumeWindow(undefined, GLOBAL_DAY_LIMIT, now).allowed, true);
});
