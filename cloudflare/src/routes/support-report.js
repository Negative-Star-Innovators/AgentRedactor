const MAX_BODY_BYTES = 2 * 1024 * 1024;
const MAX_DESCRIPTION = 8000;
const MAX_LOG_DETAILS = 8000;
const INLINE_LOGS_MAX_BYTES = 32 * 1024;
const SUPPORT_ADDRESS = 'support@negativestarinnovators.com';
const BUILD_KEYS = ['appVersion', 'engineVersion', 'os', 'osVersion', 'arch', 'channel', 'package'];
const LOG_KEYS = ['id', 'timestamp', 'session', 'summary', 'details', 'sensitivity'];

class ReportError extends Error {
  constructor(status, message) {
    super(message);
    this.status = status;
  }
}

function json(body, status = 200, headers = {}) {
  return new Response(JSON.stringify(body), {
    status,
    headers: { 'Content-Type': 'application/json; charset=utf-8', ...headers },
  });
}

function checkKeys(value, allowed, name) {
  if (!value || typeof value !== 'object' || Array.isArray(value)) {
    throw new ReportError(400, `${name} must be an object.`);
  }
  for (const key of Object.keys(value)) {
    if (!allowed.includes(key)) throw new ReportError(400, `Unexpected field: ${name}.${key}`);
  }
}

function text(value, name, maximum, { required = false } = {}) {
  if (typeof value !== 'string') throw new ReportError(400, `${name} must be a string.`);
  if (required && value.trim().length === 0) throw new ReportError(400, `${name} is required.`);
  if (value.length > maximum) throw new ReportError(400, `${name} is too long.`);
  return value;
}

async function readBody(request) {
  if (request.method !== 'POST') {
    throw new ReportError(405, 'Method not allowed.');
  }
  const contentType = request.headers.get('content-type') || '';
  if (!contentType.toLowerCase().startsWith('application/json')) {
    throw new ReportError(415, 'Content-Type must be application/json.');
  }
  const declared = Number(request.headers.get('content-length'));
  if (Number.isFinite(declared) && declared > MAX_BODY_BYTES) {
    throw new ReportError(413, 'Report is too large.');
  }
  if (!request.body) throw new ReportError(400, 'Request body is required.');

  const reader = request.body.getReader();
  const chunks = [];
  let total = 0;
  while (true) {
    const { done, value } = await reader.read();
    if (done) break;
    total += value.byteLength;
    if (total > MAX_BODY_BYTES) {
      await reader.cancel();
      throw new ReportError(413, 'Report is too large.');
    }
    chunks.push(value);
  }
  const body = new Uint8Array(total);
  let offset = 0;
  for (const chunk of chunks) {
    body.set(chunk, offset);
    offset += chunk.byteLength;
  }
  return new TextDecoder().decode(body);
}

export function validateReport(report) {
  checkKeys(report, ['schemaVersion', 'description', 'email', 'build', 'logs'], 'report');
  if (report.schemaVersion !== 1) throw new ReportError(400, 'Unsupported report schema.');
  const description = text(report.description, 'description', MAX_DESCRIPTION, { required: true });
  const email = report.email === undefined ? '' : text(report.email, 'email', 254);
  if (email && (!/^[^\s@]+@[^\s@]+\.[^\s@]+$/.test(email) || /[\r\n]/.test(email))) {
    throw new ReportError(400, 'Email address is invalid.');
  }

  checkKeys(report.build, BUILD_KEYS, 'build');
  const build = {};
  for (const key of BUILD_KEYS) build[key] = text(report.build[key], `build.${key}`, 128, { required: true });
  if (!['windows', 'linux', 'macos'].includes(build.os)) throw new ReportError(400, 'build.os is invalid.');
  if (!['x64', 'arm64'].includes(build.arch)) throw new ReportError(400, 'build.arch is invalid.');
  if (!['microsoft-store', 'app-store', 'self-release', 'development'].includes(build.channel)) {
    throw new ReportError(400, 'build.channel is invalid.');
  }
  if (!['msix', 'velopack', 'appimage', 'dmg', 'pkg', 'development'].includes(build.package)) {
    throw new ReportError(400, 'build.package is invalid.');
  }

  if (!Array.isArray(report.logs) || report.logs.length > 100) {
    throw new ReportError(400, 'logs must contain at most 100 entries.');
  }
  const logs = report.logs.map((entry) => {
    checkKeys(entry, LOG_KEYS, 'logs');
    const clean = {
      id: text(entry.id, 'logs.id', 64, { required: true }),
      timestamp: text(entry.timestamp, 'logs.timestamp', 40, { required: true }),
      session: text(entry.session, 'logs.session', 16, { required: true }),
      summary: text(entry.summary, 'logs.summary', 256, { required: true }),
      details: text(entry.details, 'logs.details', MAX_LOG_DETAILS),
      sensitivity: text(entry.sensitivity, 'logs.sensitivity', 16, { required: true }),
    };
    if (!['current', 'previous'].includes(clean.session)) throw new ReportError(400, 'logs.session is invalid.');
    if (clean.sensitivity !== 'shareable') throw new ReportError(400, 'Only shareable diagnostics may be submitted.');
    return clean;
  });
  return { schemaVersion: 1, description, email, build, logs };
}

function referenceNumber() {
  const bytes = crypto.getRandomValues(new Uint8Array(8));
  return `AR-${Array.from(bytes, (value) => value.toString(16).padStart(2, '0')).join('').toUpperCase()}`;
}

async function ipKey(ip) {
  const digest = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(`support-report-v1:${ip}`));
  return Array.from(new Uint8Array(digest), (value) => value.toString(16).padStart(2, '0')).join('');
}

async function fetchLimiter(namespace, id, scope) {
  try {
    const response = await namespace.get(id).fetch(`https://rate-limit/${scope}`, { method: 'POST' });
    if (!response.ok) throw new Error(`rate limiter status ${response.status}`);
    return await response.json();
  } catch {
    throw new ReportError(503, 'The support service is temporarily busy. Please try again shortly.');
  }
}

async function checkRateLimit(env, request) {
  const ip = request.headers.get('CF-Connecting-IP') || 'unknown';
  const namespace = env.SUPPORT_RATE_LIMITER;
  const key = await ipKey(ip);
  const ipResult = await fetchLimiter(namespace, namespace.idFromName(key), 'ip');
  if (!ipResult.allowed) {
    return { allowed: false, retryAfter: Math.max(1, ipResult.retryAfter || 60) };
  }
  const globalResult = await fetchLimiter(namespace, namespace.idFromName('global'), 'global');
  return {
    allowed: Boolean(globalResult.allowed),
    retryAfter: globalResult.retryAfter || 0,
  };
}

function formatLogsText(logs) {
  const lines = [`STANDARD LOGS (${logs.length} entries)`];
  for (const entry of logs) {
    lines.push('', `[${entry.timestamp}] [${entry.session}] ${entry.summary}`);
    if (entry.details) lines.push(entry.details);
  }
  return lines.join('\n');
}

function toBase64(bytes) {
  let binary = '';
  const chunkSize = 0x8000;
  for (let i = 0; i < bytes.length; i += chunkSize) {
    binary += String.fromCharCode(...bytes.subarray(i, i + chunkSize));
  }
  return btoa(binary);
}

function emailText(report, reference, logText, attached, logBytes) {
  const lines = [
    `Agent Redactor problem report ${reference}`,
    '',
    'BUILD',
    ...BUILD_KEYS.map((key) => `${key}: ${report.build[key]}`),
    '',
    `Reply email: ${report.email || 'Not provided'}`,
    '',
    'DESCRIPTION',
    report.description,
  ];
  if (attached) {
    lines.push('', `LOGS: ${report.logs.length} standard log entries attached as ${reference}.log (${logBytes} bytes).`);
  } else if (logText) {
    lines.push('', logText);
  } else {
    lines.push('', 'LOGS: none included.');
  }
  return lines.join('\n');
}

const OUTBOX_MIN_AGE_MS = 3 * 60 * 1000;
const OUTBOX_CRON_BATCH = 20;
const OUTBOX_CRON_CONCURRENCY = 4;

function buildEmailPayload(env, reference, report) {
  const logText = report.logs.length ? formatLogsText(report.logs) : '';
  const encodedLogs = logText ? new TextEncoder().encode(logText) : new Uint8Array(0);
  const attached = encodedLogs.byteLength > INLINE_LOGS_MAX_BYTES;
  const message = {
    from: SUPPORT_ADDRESS,
    to: SUPPORT_ADDRESS,
    subject: `${env.SUPPORT_REPORT_SUBJECT_PREFIX || '[Agent Redactor]'} ${reference}`,
    text: emailText(report, reference, logText, attached, encodedLogs.byteLength),
  };
  if (attached) {
    message.attachments = [{
      content: toBase64(encodedLogs),
      filename: `${reference}.log`,
      type: 'text/plain; charset=utf-8',
      disposition: 'attachment',
    }];
  }
  if (report.email) message.replyTo = report.email;
  return { message, logBytes: encodedLogs.byteLength, attached };
}

function writeOutbox(env, key, rawBody) {
  return env.SUPPORT_OUTBOX.put(key, rawBody, { httpMetadata: { contentType: 'application/json' } });
}

async function deliverImmediate(env, key, message, logCount, logBytes) {
  const started = Date.now();
  try {
    await env.EMAIL.send(message);
    try { await env.SUPPORT_OUTBOX.delete(key); } catch {}
    try {
      console.log(JSON.stringify({
        event: 'support_outbox_delivery',
        phase: 'immediate',
        outcome: 'sent',
        msEmail: Date.now() - started,
        logCount,
        logBytes,
      }));
    } catch {}
  } catch {
    try {
      console.log(JSON.stringify({
        event: 'support_outbox_delivery',
        phase: 'immediate',
        outcome: 'email_failed',
        msEmail: Date.now() - started,
        logCount,
        logBytes,
      }));
    } catch {}
  }
}

export async function processSupportOutbox(env, { maxBatch = OUTBOX_CRON_BATCH, now = Date.now() } = {}) {
  const started = Date.now();
  const bucket = env.SUPPORT_OUTBOX;
  const listed = await bucket.list({ limit: 1000 });
  const objects = listed && Array.isArray(listed.objects) ? listed.objects : [];
  const due = objects
    .filter((item) => item && item.key && now - new Date(item.uploaded).getTime() >= OUTBOX_MIN_AGE_MS)
    .sort((a, b) => new Date(a.uploaded).getTime() - new Date(b.uploaded).getTime())
    .slice(0, maxBatch);

  let sent = 0;
  let failed = 0;
  for (let i = 0; i < due.length; i += OUTBOX_CRON_CONCURRENCY) {
    const chunk = due.slice(i, i + OUTBOX_CRON_CONCURRENCY);
    const results = await Promise.all(chunk.map(async (item) => {
      let rawBody = null;
      let message;
      try {
        const obj = await bucket.get(item.key);
        if (!obj) return 'gone';
        rawBody = await obj.text();
        const parsed = JSON.parse(rawBody);
        if (!parsed || typeof parsed.reference !== 'string' || !parsed.report || !Array.isArray(parsed.report.logs)) {
          return 'invalid';
        }
        ({ message } = buildEmailPayload(env, parsed.reference, parsed.report));
      } catch {
        return 'read_failed';
      }

      try {
        await env.EMAIL.send(message);
      } catch {
        if (rawBody !== null) {
          try { await writeOutbox(env, item.key, rawBody); } catch {}
        }
        return 'failed';
      }
      try { await bucket.delete(item.key); } catch {}
      return 'sent';
    }));
    for (const result of results) {
      if (result === 'sent') sent += 1;
      else if (result === 'failed') failed += 1;
    }
  }

  try {
    console.log(JSON.stringify({
      event: 'support_outbox_cron',
      listedCount: objects.length,
      dueCount: due.length,
      sent,
      failed,
      totalMs: Date.now() - started,
    }));
  } catch {}
  return { listedCount: objects.length, dueCount: due.length, sent, failed };
}

export default async function supportReport(request, env, ctx) {
  const startedAt = Date.now();
  let logCount = 0;
  let logBytes = 0;
  let timings = null;
  const logTiming = (outcome, status) => {
    if (!timings) return;
    try {
      console.log(JSON.stringify({
        event: 'support_report_timing',
        outcome,
        status,
        totalMs: Date.now() - startedAt,
        logCount,
        logBytes,
        ...timings,
      }));
    } catch {}
  };
  try {
    const raw = await readBody(request);
    const bodyReadAt = Date.now();
    let parsed;
    try {
      parsed = JSON.parse(raw);
    } catch {
      throw new ReportError(400, 'Malformed JSON.');
    }
    const report = validateReport(parsed);
    const validatedAt = Date.now();
    logCount = report.logs.length;
    timings = {
      msBodyRead: bodyReadAt - startedAt,
      msValidate: validatedAt - bodyReadAt,
    };
    const limit = await checkRateLimit(env, request);
    const rateLimitAt = Date.now();
    timings.msRateLimit = rateLimitAt - validatedAt;
    if (!limit.allowed) {
      logTiming('rate_limited', 429);
      return json({ error: 'Too many reports. Please try again later.' }, 429, {
        'Retry-After': String(limit.retryAfter),
      });
    }

    const reference = referenceNumber();
    const key = `${reference}.json`;
    const built = buildEmailPayload(env, reference, report);
    logBytes = built.logBytes;
    const beforeOutbox = Date.now();
    try {
      await writeOutbox(env, key, JSON.stringify({ reference, report }));
    } catch {
      timings.msOutbox = Date.now() - beforeOutbox;
      logTiming('outbox_failed', 503);
      return json({ error: 'The report could not be saved. Please try again later.' }, 503);
    }
    timings.msOutbox = Date.now() - beforeOutbox;

    const task = deliverImmediate(env, key, built.message, report.logs.length, logBytes);
    if (ctx && typeof ctx.waitUntil === 'function') ctx.waitUntil(task);
    else await task;

    logTiming('queued', 201);
    return json({ reference }, 201);
  } catch (error) {
    logTiming('error', error instanceof ReportError ? error.status : 500);
    if (error instanceof ReportError) {
      const headers = error.status === 405 ? { Allow: 'POST' } : {};
      return json({ error: error.message }, error.status, headers);
    }
    return json({ error: 'The report could not be submitted.' }, 500);
  }
}
