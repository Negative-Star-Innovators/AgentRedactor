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

function makeEnv({ limited = false, sendError = false } = {}) {
  const sent = [];
  return {
    sent,
    SUPPORT_RATE_LIMITER: {
      idFromName(name) { return name; },
      get() {
        return {
          async fetch() {
            return Response.json({ allowed: !limited, retryAfter: limited ? 60 : 0 });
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
      controller.enqueue(new TextEncoder().encode(JSON.stringify({ value: 'x'.repeat(65 * 1024) })));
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

test('returns 429 with Retry-After and does not send when limited', async () => {
  const env = makeEnv({ limited: true });
  const response = await supportReport(request(makeReport()), env);
  assert.equal(response.status, 429);
  assert.equal(response.headers.get('Retry-After'), '60');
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
