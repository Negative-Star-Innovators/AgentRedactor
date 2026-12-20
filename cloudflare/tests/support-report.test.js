import test from 'node:test';
import assert from 'node:assert/strict';
import supportReport, { validateReport } from '../src/routes/support-report.js';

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
  return {
    sent,
    limiterUrls,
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
    EMAIL: {
      async send(message) {
        if (sendError) throw new Error('provider rejected message');
        sent.push(message);
      },
    },
  };
}

function request(report, { method = 'POST', headers = {} } = {}) {
  return new Request('https://api.example.com/support/report', {
    method,
    headers: { 'Content-Type': 'application/json', 'CF-Connecting-IP': '192.0.2.1', ...headers },
    body: method === 'POST' ? JSON.stringify(report) : undefined,
  });
}

test('accepts a report and sends only to support', async () => {
  const env = makeEnv();
  const response = await supportReport(request(makeReport()), env);
  assert.equal(response.status, 201);
  const body = await response.json();
  assert.match(body.reference, /^AR-[0-9A-F]{16}$/);
  assert.equal(env.sent.length, 1);
  assert.equal(env.sent[0].to, 'support@negativestarinnovators.com');
  assert.equal(env.sent[0].from, 'support@negativestarinnovators.com');
  assert.equal(env.sent[0].replyTo, 'person@example.com');
  assert.match(env.sent[0].subject, /\[Agent Redactor\] AR-/);
  assert.match(env.sent[0].text, /Proxy listener failed to start/);
  assert.equal(env.sent[0].attachments, undefined);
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
  const response = await supportReport(request(report), env);
  assert.equal(response.status, 201);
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
    const response = await supportReport(request(report), env);
    assert.equal(response.status, 400);
    assert.equal(env.sent.length, 0);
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
  const response = await supportReport(streamedRequest, env);
  assert.equal(response.status, 413);
  assert.equal(env.sent.length, 0);
});

test('allows 8000-char log details and rejects details above 8000 chars', async () => {
  const ok = makeReport();
  ok.logs[0].details = 'x'.repeat(8000);
  const env = makeEnv();
  const response = await supportReport(request(ok), env);
  assert.equal(response.status, 201);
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
  const response = await supportReport(request(report), env);
  assert.equal(response.status, 201);
  const body = await response.json();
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
  const response = await supportReport(request(report), env);
  assert.equal(response.status, 201);
  assert.equal(env.sent.length, 1);
  assert.equal(env.sent[0].attachments.length, 1);
  const decoded = Buffer.from(env.sent[0].attachments[0].content, 'base64').toString('utf8');
  assert.ok(decoded.includes('y'.repeat(8000)));
});

test('returns 429 with Retry-After and does not send when limited', async () => {
  const env = makeEnv({ limited: true });
  const response = await supportReport(request(makeReport()), env);
  assert.equal(response.status, 429);
  assert.equal(response.headers.get('Retry-After'), '60');
  assert.equal(env.sent.length, 0);
  assert.equal(env.limiterUrls.length, 1);
  assert.ok(env.limiterUrls[0].endsWith('/ip'));
});

test('IP-limited requests never touch or increment the global limiter', async () => {
  const env = makeEnv({ ipLimited: true });
  const response = await supportReport(request(makeReport()), env);
  assert.equal(response.status, 429);
  assert.equal(response.headers.get('Retry-After'), '60');
  assert.equal(env.limiterUrls.length, 1);
  assert.ok(env.limiterUrls[0].endsWith('/ip'));
  assert.equal(env.sent.length, 0);
});

test('allowed IP checks global limiter second and blocks when global is full', async () => {
  const env = makeEnv({ globalLimited: true });
  const response = await supportReport(request(makeReport()), env);
  assert.equal(response.status, 429);
  assert.equal(env.limiterUrls.length, 2);
  assert.ok(env.limiterUrls[0].endsWith('/ip'));
  assert.ok(env.limiterUrls[1].endsWith('/global'));
  assert.equal(env.sent.length, 0);
});

test('returns retryable 503 without sending email when the limiter errors', async () => {
  const env = makeEnv({ limiterHttpError: true });
  const response = await supportReport(request(makeReport()), env);
  assert.equal(response.status, 503);
  assert.equal(env.sent.length, 0);
});

test('does not return a success reference when the provider rejects the email', async () => {
  const env = makeEnv({ sendError: true });
  const response = await supportReport(request(makeReport()), env);
  assert.equal(response.status, 502);
  assert.equal((await response.json()).reference, undefined);
});

test('rejects non-POST methods', async () => {
  const response = await supportReport(request(makeReport(), { method: 'GET' }), makeEnv());
  assert.equal(response.status, 405);
  assert.equal(response.headers.get('Allow'), 'POST');
});
