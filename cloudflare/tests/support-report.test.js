import test from 'node:test';
import assert from 'node:assert/strict';
import supportReport, { validateReport, processSupportOutbox } from '../src/routes/support-report.js';
import worker from '../src/index.js';

function makeReport() {
  return {
    schemaVersion: 1,
    description: 'The proxy stopped responding.',
    email: 'person@example.com',
    build: {
      appVersion: '1.2.25',
      engineVersion: '1.2.25',
      os: 'windows',
      osVersion: '11',
      arch: 'x64',
      channel: 'self-release',
      package: 'velopack',
    },
    logs: [{
      id: 'entry-1',
      timestamp: '2026-01-01T00:00:00Z',
      session: 'previous',
      summary: 'Proxy listener failed to start',
      details: 'port=8080',
      sensitivity: 'shareable',
    }],
  };
}

function makeEnv({ limited = false, ipLimited = false, globalLimited = false, limiterHttpError = false, sendError = false } = {}) {
  const sent = [];
  const limiterUrls = [];
  const objects = new Map();
  const env = {
    sent,
    limiterUrls,
    objects,
    outboxPuts: 0,
    failEmail: sendError,
    failOutboxPut: false,
    failOutboxGet: false,
    sendDelayPromise: null,
    clockNow: null,
    SUPPORT_RATE_LIMITER: {
      idFromName(name) { return name; },
      get(id) {
        return {
          async fetch(url) {
            limiterUrls.push(String(url));
            if (limiterHttpError) return new Response('boom', { status: 500 });
            const isGlobal = String(url).endsWith('/global');
            const blocked = limited || (isGlobal ? globalLimited : ipLimited);
            return Response.json({ allowed: !blocked, retryAfter: blocked ? 60 : 0 });
          },
        };
      },
    },
    SUPPORT_OUTBOX: {
      async put(key, body) {
        env.outboxPuts += 1;
        if (env.failOutboxPut) throw new Error('r2 put failed');
        objects.set(key, { body: String(body), uploaded: new Date(env.clockNow ?? Date.now()) });
        return { key };
      },
      async get(key) {
        const item = objects.get(key);
        if (!item) return null;
        if (env.failOutboxGet) throw new Error('r2 get failed');
        return {
          async text() { return item.body; },
        };
      },
      async delete(key) {
        objects.delete(key);
      },
      async list() {
        return {
          objects: Array.from(objects.entries()).map(([key, value]) => ({
            key,
            size: value.body.length,
            uploaded: value.uploaded,
          })),
        };
      },
    },
    EMAIL: {
      async send(message) {
        if (env.sendDelayPromise) await env.sendDelayPromise;
        if (env.failEmail) throw new Error('provider rejected message');
        sent.push(message);
      },
    },
  };
  return env;
}

function makeCtx() {
  return {
    promises: [],
    waitUntil(promise) {
      this.promises.push(promise);
    },
  };
}

async function flushCtx(ctx) {
  await Promise.all(ctx.promises.splice(0));
}

function request(report, { method = 'POST', headers = {} } = {}) {
  return new Request('https://api.example.com/support/report', {
    method,
    headers: { 'Content-Type': 'application/json', 'CF-Connecting-IP': '192.0.2.1', ...headers },
    body: method === 'POST' ? JSON.stringify(report) : undefined,
  });
}

test('accepts a report, stores to R2 outbox before 201, sends to support and deletes outbox object', async () => {
  const env = makeEnv();
  let releaseEmail;
  env.sendDelayPromise = new Promise((resolve) => { releaseEmail = resolve; });
  const ctx = makeCtx();
  const response = await supportReport(request(makeReport()), env, ctx);
  assert.equal(response.status, 201);
  const body = await response.json();
  assert.match(body.reference, /^AR-[0-9A-F]{16}$/);
  assert.equal(env.objects.size, 1);
  assert.equal(env.sent.length, 0);
  assert.equal(ctx.promises.length, 1);

  const stored = env.objects.get(`${body.reference}.json`);
  assert.ok(stored);
  const storedJson = JSON.parse(stored.body);
  assert.equal(storedJson.reference, body.reference);
  assert.equal(storedJson.report.description, 'The proxy stopped responding.');

  releaseEmail();
  await flushCtx(ctx);
  assert.equal(env.objects.size, 0);
  assert.equal(env.sent.length, 1);
  assert.equal(env.sent[0].to, 'support@negativestarinnovators.com');
  assert.equal(env.sent[0].from, 'support@negativestarinnovators.com');
  assert.equal(env.sent[0].replyTo, 'person@example.com');
  assert.match(env.sent[0].subject, /\[Agent Redactor\] AR-/);
  assert.match(env.sent[0].text, /Proxy listener failed to start/);
  assert.equal(env.sent[0].attachments, undefined);
});

test('returns reference before EMAIL.send completes when waitUntil is provided', async () => {
  const env = makeEnv();
  let releaseEmail;
  env.sendDelayPromise = new Promise((resolve) => { releaseEmail = resolve; });
  const ctx = makeCtx();
  const response = await supportReport(request(makeReport()), env, ctx);
  assert.equal(response.status, 201);
  const body = await response.json();
  assert.equal(env.sent.length, 0);
  assert.equal(env.objects.size, 1);
  releaseEmail();
  await flushCtx(ctx);
  assert.equal(env.sent.length, 1);
  assert.equal(env.objects.size, 0);
});

test('accepts macOS App Store metadata', () => {
  const report = makeReport();
  report.build = { ...report.build, os: 'macos', arch: 'arm64', channel: 'app-store', package: 'pkg' };
  const valid = validateReport(report);
  assert.equal(valid.build.channel, 'app-store');
  assert.equal(valid.build.package, 'pkg');
});

test('omits replyTo without email', async () => {
  const report = makeReport();
  delete report.email;
  const env = makeEnv();
  const ctx = makeCtx();
  const response = await supportReport(request(report), env, ctx);
  await flushCtx(ctx);
  assert.equal(response.status, 201);
  assert.equal(env.sent.length, 1);
  assert.equal(env.sent[0].replyTo, undefined);
});

test('requires a non-empty description even when logs are included', async () => {
  for (const description of ['', '   ', undefined]) {
    const report = makeReport();
    if (description === undefined) {
      delete report.description;
    } else {
      report.description = description;
    }
    assert.throws(() => validateReport(report), /description (is required|must be a string)/);
    const env = makeEnv();
    const response = await supportReport(request(report), env, makeCtx());
    assert.equal(response.status, 400);
    assert.equal(env.sent.length, 0);
    assert.equal(env.outboxPuts, 0);
  }
});

test('rejects sensitive or unexpected fields', () => {
  const report = makeReport();
  report.logs[0].sensitivity = 'sensitive';
  assert.throws(() => validateReport(report), /Only shareable diagnostics/);
  const withSecret = makeReport();
  withSecret.apiKey = 'must-not-be-accepted';
  assert.throws(() => validateReport(withSecret), /Unexpected field/);
});

test('rejects an oversized streamed body without relying on Content-Length', async () => {
  const env = makeEnv();
  const body = new ReadableStream({
    start(controller) {
      controller.enqueue(new TextEncoder().encode('x'.repeat(2 * 1024 * 1024 + 256)));
      controller.close();
    },
  });
  const streamedRequest = new Request('https://api.example.com/support/report', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', 'CF-Connecting-IP': '192.0.2.1' },
    body,
    duplex: 'half',
  });
  assert.equal(streamedRequest.headers.get('content-length'), null);
  const response = await supportReport(streamedRequest, env, makeCtx());
  assert.equal(response.status, 413);
  assert.equal(env.sent.length, 0);
  assert.equal(env.outboxPuts, 0);
});

test('allows 8000-char log details and rejects details above 8000 chars', async () => {
  const ok = makeReport();
  ok.logs[0].details = 'x'.repeat(8000);
  const env = makeEnv();
  const ctx = makeCtx();
  const response = await supportReport(request(ok), env, ctx);
  await flushCtx(ctx);
  assert.equal(response.status, 201);
  assert.equal(env.sent.length, 1);
  assert.equal(env.sent[0].attachments, undefined);

  const tooLong = makeReport();
  tooLong.logs[0].details = 'x'.repeat(8001);
  assert.throws(() => validateReport(tooLong), /logs.details is too long/);
});

test('attaches logs over 32 KiB as a base64 .log file and keeps body concise', async () => {
  const report = makeReport();
  report.logs = Array.from({ length: 6 }, (_, index) => ({
    ...report.logs[0],
    id: `entry-${index}`,
    details: `${index}-marker-` + 'x'.repeat(7950),
  }));
  const env = makeEnv();
  const ctx = makeCtx();
  const response = await supportReport(request(report), env, ctx);
  assert.equal(response.status, 201);
  const body = await response.json();
  await flushCtx(ctx);
  assert.equal(env.sent.length, 1);
  const message = env.sent[0];
  assert.equal(message.attachments.length, 1);
  const attachment = message.attachments[0];
  assert.equal(attachment.filename, `${body.reference}.log`);
  assert.equal(attachment.disposition, 'attachment');
  assert.match(attachment.type, /^text\/plain/);
  assert.equal(typeof attachment.content, 'string');
  const decoded = Buffer.from(attachment.content, 'base64').toString('utf8');
  assert.match(decoded, /STANDARD LOGS \(6 entries\)/);
  for (let i = 0; i < 6; i += 1) assert.ok(decoded.includes(`${i}-marker-`));
  assert.ok(!message.text.includes('x'.repeat(200)));
  assert.ok(message.text.includes(report.description));
  assert.ok(message.text.includes('appVersion: 1.2.25'));
  assert.ok(message.text.includes(`${body.reference}.log`));
});

test('accepts 100 maximum-size entries under the 2 MiB POST cap and attaches them', async () => {
  const report = makeReport();
  report.logs = Array.from({ length: 100 }, (_, index) => ({
    ...report.logs[0],
    id: `entry-${index}`,
    details: 'y'.repeat(8000),
  }));
  const env = makeEnv();
  const ctx = makeCtx();
  const response = await supportReport(request(report), env, ctx);
  assert.equal(response.status, 201);
  await flushCtx(ctx);
  assert.equal(env.sent.length, 1);
  assert.equal(env.sent[0].attachments.length, 1);
  const decoded = Buffer.from(env.sent[0].attachments[0].content, 'base64').toString('utf8');
  assert.ok(decoded.includes('y'.repeat(8000)));
});

test('returns 429 with Retry-After without writing R2 or sending email when IP limited', async () => {
  const env = makeEnv({ ipLimited: true });
  const ctx = makeCtx();
  const response = await supportReport(request(makeReport()), env, ctx);
  assert.equal(response.status, 429);
  assert.equal(response.headers.get('Retry-After'), '60');
  assert.equal(env.limiterUrls.length, 1);
  assert.ok(env.limiterUrls[0].endsWith('/ip'));
  assert.equal(env.outboxPuts, 0);
  assert.equal(env.sent.length, 0);
  assert.equal(ctx.promises.length, 0);
});

test('IP-limited requests never touch or increment the global limiter', async () => {
  const env = makeEnv({ ipLimited: true });
  const response = await supportReport(request(makeReport()), env, makeCtx());
  assert.equal(response.status, 429);
  assert.equal(env.limiterUrls.length, 1);
  assert.ok(env.limiterUrls[0].endsWith('/ip'));
  assert.equal(env.outboxPuts, 0);
  assert.equal(env.sent.length, 0);
});

test('allowed IP checks global limiter second and blocks without R2 when global is full', async () => {
  const env = makeEnv({ globalLimited: true });
  const response = await supportReport(request(makeReport()), env, makeCtx());
  assert.equal(response.status, 429);
  assert.equal(env.limiterUrls.length, 2);
  assert.ok(env.limiterUrls[0].endsWith('/ip'));
  assert.ok(env.limiterUrls[1].endsWith('/global'));
  assert.equal(env.outboxPuts, 0);
  assert.equal(env.sent.length, 0);
});

test('returns retryable 503 without writing R2 when the limiter errors', async () => {
  const env = makeEnv({ limiterHttpError: true });
  const response = await supportReport(request(makeReport()), env, makeCtx());
  assert.equal(response.status, 503);
  assert.equal(env.outboxPuts, 0);
  assert.equal(env.sent.length, 0);
});

test('returns 503 without sending email when R2 outbox write fails', async () => {
  const env = makeEnv();
  env.failOutboxPut = true;
  const ctx = makeCtx();
  const response = await supportReport(request(makeReport()), env, ctx);
  assert.equal(response.status, 503);
  assert.equal(env.outboxPuts, 1);
  assert.equal(env.sent.length, 0);
  assert.equal(env.objects.size, 0);
  assert.equal(ctx.promises.length, 0);
});

test('immediate email failure keeps reference and R2 object; Cron retries after age threshold and deletes on success', async () => {
  const env = makeEnv({ sendError: true });
  const t0 = Date.now();
  env.clockNow = t0;
  const ctx = makeCtx();
  const response = await supportReport(request(makeReport()), env, ctx);
  assert.equal(response.status, 201);
  const { reference } = await response.json();
  await flushCtx(ctx);
  assert.equal(env.sent.length, 0);
  assert.equal(env.objects.size, 1);
  assert.equal(env.outboxPuts, 1);

  // Too young for Cron retry (<3 min since upload): nothing happens.
  const tooSoon = await processSupportOutbox(env, { now: t0 + 60 * 1000 });
  assert.deepEqual(tooSoon, { listedCount: 1, dueCount: 0, sent: 0, failed: 0 });
  assert.equal(env.outboxPuts, 1);

  // Due, still failing: stays in R2, body intact, uploaded refreshed for backoff.
  const now1 = t0 + 4 * 60 * 1000;
  env.clockNow = now1;
  const retryFail = await processSupportOutbox(env, { now: now1 });
  assert.equal(retryFail.dueCount, 1);
  assert.equal(retryFail.sent, 0);
  assert.equal(retryFail.failed, 1);
  assert.equal(env.objects.size, 1);
  assert.equal(env.outboxPuts, 2);
  const itemAfterFail = env.objects.get(`${reference}.json`);
  assert.equal(JSON.parse(itemAfterFail.body).report.description, 'The proxy stopped responding.');
  assert.equal(itemAfterFail.uploaded.getTime(), now1);

  // Backed off: immediate next Cron does not retry again.
  const stillBackedOff = await processSupportOutbox(env, { now: now1 + 1000 });
  assert.equal(stillBackedOff.dueCount, 0);

  // Email provider recovers: Cron sends and deletes outbox object.
  env.failEmail = false;
  const recovered = await processSupportOutbox(env, { now: now1 + 3 * 60 * 1000 + 1000 });
  assert.equal(recovered.sent, 1);
  assert.equal(env.objects.size, 0);
  assert.equal(env.sent.length, 1);
  assert.ok(env.sent[0].subject.includes(reference));
});

test('Cron leaves object untouched when R2 get or body parse fails (no clobber)', async () => {
  const env = makeEnv({ sendError: true });
  const ctx = makeCtx();
  await supportReport(request(makeReport()), env, ctx);
  await flushCtx(ctx);
  assert.equal(env.objects.size, 1);
  const key = Array.from(env.objects.keys())[0];
  const originalBody = env.objects.get(key).body;

  env.failOutboxGet = true;
  const r1 = await processSupportOutbox(env, { now: Date.now() + 4 * 60 * 1000 });
  assert.equal(r1.sent, 0);
  assert.equal(r1.failed, 0);
  assert.equal(env.outboxPuts, 1);
  assert.equal(env.objects.get(key).body, originalBody);
  env.failOutboxGet = false;

  env.objects.get(key).body = '{not-json';
  const putsBefore = env.outboxPuts;
  const r2 = await processSupportOutbox(env, { now: Date.now() + 4 * 60 * 1000 });
  assert.equal(r2.sent, 0);
  assert.equal(env.outboxPuts, putsBefore);
  assert.equal(env.sent.length, 0);
});

test('Cron processes up to maxBatch oldest-first and respects batch size cap', async () => {
  const env = makeEnv();
  for (let i = 0; i < 5; i += 1) {
    const key = `AR-${String(i).padStart(16, '0')}.json`;
    env.objects.set(key, {
      body: JSON.stringify({ reference: key.replace('.json', ''), report: makeReport() }),
      uploaded: new Date(Date.now() - (10 + i) * 60 * 1000),
    });
  }
  // Oldest has key ...04 (age 14 min); make maxBatch=2 pick 2 oldest.
  const result = await processSupportOutbox(env, { maxBatch: 2, now: Date.now() });
  assert.equal(result.sent, 2);
  assert.equal(env.objects.size, 3);
  assert.equal(env.sent.length, 2);
});

test('worker scheduled handler runs outbox retry', async () => {
  const env = makeEnv();
  env.objects.set('AR-OLD.json', {
    body: JSON.stringify({ reference: 'AR-OLD', report: makeReport() }),
    uploaded: new Date(Date.now() - 10 * 60 * 1000),
  });
  await worker.scheduled({ cron: '*/5 * * * *' }, env, makeCtx());
  assert.equal(env.sent.length, 1);
  assert.ok(env.sent[0].subject.includes('AR-OLD'));
  assert.equal(env.objects.size, 0);
});

test('does not throw and keeps outbox item when immediate EMAIL.send rejects under waitUntil', async () => {
  const env = makeEnv({ sendError: true });
  const ctx = makeCtx();
  const response = await supportReport(request(makeReport()), env, ctx);
  assert.equal(response.status, 201);
  await flushCtx(ctx);
  assert.equal(env.objects.size, 1);
});

test('rejects non-POST methods', async () => {
  const response = await supportReport(request(makeReport(), { method: 'GET' }), makeEnv(), makeCtx());
  assert.equal(response.status, 405);
  assert.equal(response.headers.get('Allow'), 'POST');
});
