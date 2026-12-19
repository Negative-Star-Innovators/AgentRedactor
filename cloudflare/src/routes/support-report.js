const MAX_BODY_BYTES = 64 * 1024;
const MAX_DESCRIPTION = 8000;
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
  const description = text(report.description, 'description', MAX_DESCRIPTION);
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
      details: text(entry.details, 'logs.details', 512),
      sensitivity: text(entry.sensitivity, 'logs.sensitivity', 16, { required: true }),
    };
    if (!['current', 'previous'].includes(clean.session)) throw new ReportError(400, 'logs.session is invalid.');
    if (clean.sensitivity !== 'shareable') throw new ReportError(400, 'Only shareable diagnostics may be submitted.');
    return clean;
  });
  if (!description.trim() && logs.length === 0) {
    throw new ReportError(400, 'Provide a description or include at least one diagnostic entry.');
  }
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

async function checkRateLimit(env, request) {
  const ip = request.headers.get('CF-Connecting-IP') || 'unknown';
  const namespace = env.SUPPORT_RATE_LIMITER;
  const key = await ipKey(ip);
  const response = await namespace.get(namespace.idFromName(key)).fetch('https://rate-limit/', {
    method: 'POST',
    body: JSON.stringify({ scope: 'ip' }),
  });
  const ipResult = await response.json();
  const globalResponse = await namespace.get(namespace.idFromName('global')).fetch('https://rate-limit/', {
    method: 'POST',
    body: JSON.stringify({ scope: 'global' }),
  });
  const globalResult = await globalResponse.json();
  return {
    allowed: ipResult.allowed && globalResult.allowed,
    retryAfter: Math.max(ipResult.retryAfter || 0, globalResult.retryAfter || 0),
  };
}

function emailText(report, reference) {
  const lines = [
    `Agent Redactor problem report ${reference}`,
    '',
    'BUILD',
    ...BUILD_KEYS.map((key) => `${key}: ${report.build[key]}`),
    '',
    `Reply email: ${report.email || 'Not provided'}`,
    '',
    'DESCRIPTION',
    report.description || '(No description provided; diagnostics included.)',
  ];
  if (report.logs.length) {
    lines.push('', `SHAREABLE DIAGNOSTICS (${report.logs.length} entries)`);
    for (const entry of report.logs) {
      lines.push('', `[${entry.timestamp}] [${entry.session}] ${entry.summary}`);
      if (entry.details) lines.push(entry.details);
    }
  }
  return lines.join('\n');
}

export default async function supportReport(request, env) {
  try {
    const raw = await readBody(request);
    let parsed;
    try {
      parsed = JSON.parse(raw);
    } catch {
      throw new ReportError(400, 'Malformed JSON.');
    }
    const report = validateReport(parsed);
    const limit = await checkRateLimit(env, request);
    if (!limit.allowed) {
      return json({ error: 'Too many reports. Please try again later.' }, 429, {
        'Retry-After': String(limit.retryAfter),
      });
    }

    const reference = referenceNumber();
    const message = {
      from: SUPPORT_ADDRESS,
      to: SUPPORT_ADDRESS,
      subject: `${env.SUPPORT_REPORT_SUBJECT_PREFIX || '[Agent Redactor]'} ${reference}`,
      text: emailText(report, reference),
    };
    if (report.email) message.replyTo = report.email;
    try {
      await env.EMAIL.send(message);
    } catch {
      return json({ error: 'The report could not be sent. Please try again later.' }, 502);
    }
    return json({ reference }, 201);
  } catch (error) {
    if (error instanceof ReportError) {
      const headers = error.status === 405 ? { Allow: 'POST' } : {};
      return json({ error: error.message }, error.status, headers);
    }
    return json({ error: 'The report could not be submitted.' }, 500);
  }
}
