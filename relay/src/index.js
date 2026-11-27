// Relay do assistente na Cloudflare (conta do usuário).
//
// V1 (D22 → D41): o chatgpt.com recusa chamadas vindas da Cloudflare (HTTP 403), então o
// token do ChatGPT continua na placa e este Worker não repassa nada ao ChatGPT. O repasse e
// o armazenamento do token foram removidos; a migração v2 apagou os dados guardados.
// A versão testada está no histórico do git (commit 02b4310).
//
// Fica no ar para o que não passa pelo chatgpt.com: ponte com o Lumen em redes diferentes
// (D27) e agenda do Google (D32). Segredo: RELAY_KEY.

function json(status, obj) {
  return new Response(JSON.stringify(obj), {
    status,
    headers: { "Content-Type": "application/json; charset=utf-8" },
  });
}

function authorized(request, env) {
  const m = /^Bearer (\S{32,128})$/.exec(request.headers.get("Authorization") || "");
  if (!m || !env.RELAY_KEY) return false;
  const a = new TextEncoder().encode(m[1]);
  const b = new TextEncoder().encode(env.RELAY_KEY);
  return a.byteLength === b.byteLength && crypto.subtle.timingSafeEqual(a, b);
}

const MAX_USAGE_BYTES = 512;
const MAX_BRIDGE_BYTES = 65536;
const MAX_BRIDGE_ITEMS = 32;
const BRIDGE_TTL_SEC = 3600;
const AGENDA_CACHE_TTL_SEC = 600;
const MAX_AGENDA_EVENTS = 12;
const ROOM_RE = /^[A-Za-z0-9_-]{8,64}$/;

const USAGE_PCT_KEYS = new Set([
  "claudeSessionPct",
  "claudeWeekPct",
  "codexSessionPct",
  "codexWeekPct",
  "antigravitySessionPct",
  "antigravityWeekPct",
]);
const USAGE_MIN_KEYS = new Set([
  "claudeSessionResetMin",
  "claudeWeekResetMin",
  "codexSessionResetMin",
  "codexWeekResetMin",
  "antigravitySessionResetMin",
  "antigravityWeekResetMin",
]);
const USAGE_BOOL_KEYS = new Set(["claudeStale", "codexStale", "antigravityStale"]);

function validateUsagePayload(data) {
  if (!data || typeof data !== "object" || Array.isArray(data)) return null;
  const clean = {};
  for (const [k, v] of Object.entries(data)) {
    if (v === null) {
      if (
        !USAGE_PCT_KEYS.has(k) &&
        !USAGE_MIN_KEYS.has(k) &&
        !USAGE_BOOL_KEYS.has(k) &&
        k !== "updatedAt"
      ) {
        return null;
      }
      clean[k] = null;
      continue;
    }
    if (USAGE_PCT_KEYS.has(k)) {
      if (typeof v !== "number" || !Number.isFinite(v) || v < 0 || v > 100) return null;
      clean[k] = v;
    } else if (USAGE_MIN_KEYS.has(k)) {
      if (typeof v !== "number" || !Number.isFinite(v) || v < 0 || v > 20000) return null;
      clean[k] = v;
    } else if (USAGE_BOOL_KEYS.has(k)) {
      if (typeof v !== "boolean") return null;
      clean[k] = v;
    } else if (k === "updatedAt") {
      if (typeof v !== "number" || !Number.isInteger(v) || v <= 0) return null;
      clean[k] = v;
    } else {
      return null;
    }
  }
  return clean;
}

function saoPauloYyyymmdd(utcMs = Date.now()) {
  const sp = new Date(utcMs - 3 * 3600 * 1000);
  const y = sp.getUTCFullYear();
  const m = String(sp.getUTCMonth() + 1).padStart(2, "0");
  const d = String(sp.getUTCDate()).padStart(2, "0");
  return `${y}${m}${d}`;
}

export function parseIcsForDate(icsText, yyyymmdd) {
  if (typeof icsText !== "string" || !/^\d{8}$/.test(String(yyyymmdd || ""))) return [];
  const unfolded = icsText
    .replace(/\r\n/g, "\n")
    .replace(/\r/g, "\n")
    .replace(/\n[ \t]/g, "");

  const matched = [];
  let inEvent = false;
  let dtstart = null;
  let summary = null;

  for (const line of unfolded.split("\n")) {
    const upper = line.trim().toUpperCase();
    if (upper === "BEGIN:VEVENT") {
      inEvent = true;
      dtstart = null;
      summary = null;
      continue;
    }
    if (upper === "END:VEVENT") {
      if (inEvent && dtstart && summary) {
        const parsed = parseDtstart(dtstart.value, dtstart.params, yyyymmdd);
        if (parsed) {
          matched.push({
            time: parsed.time.slice(0, 16),
            title: summary.slice(0, 80),
            sortKey: parsed.sortKey,
          });
        }
      }
      inEvent = false;
      continue;
    }
    if (!inEvent) continue;
    const colon = line.indexOf(":");
    if (colon <= 0) continue;
    const [propName, ...params] = line.slice(0, colon).split(";");
    const prop = propName.trim().toUpperCase();
    const val = line.slice(colon + 1);
    if (prop === "DTSTART") {
      dtstart = { value: val.trim(), params };
    } else if (prop === "SUMMARY") {
      summary = val
        .replace(/\\([\\,;nN])/g, (_, c) => (c === "n" || c === "N" ? " " : c))
        .trim();
    }
  }

  matched.sort((a, b) => a.sortKey - b.sortKey);
  return matched.slice(0, MAX_AGENDA_EVENTS).map(({ time, title }) => ({ time, title }));
}

function parseDtstart(value, params, targetYyyymmdd) {
  const m = /^(\d{4})(\d{2})(\d{2})(?:T(\d{2})(\d{2})(\d{2})(Z)?)?$/.exec(value);
  if (!m) return null;
  const [, yr, mo, dy, hh, mm, ss, zFlag] = m;
  const datePart = `${yr}${mo}${dy}`;

  if (!hh) {
    if (datePart !== targetYyyymmdd) return null;
    return { time: "Dia todo", sortKey: -1 };
  }

  const isUtc =
    zFlag === "Z" ||
    params.some((p) => /^TZID=(?:Etc\/)?UTC$/i.test(p.trim()));

  if (isUtc) {
    const utcMs = Date.UTC(
      Number(yr),
      Number(mo) - 1,
      Number(dy),
      Number(hh),
      Number(mm),
      Number(ss)
    );
    const sp = new Date(utcMs - 3 * 3600 * 1000);
    if (saoPauloYyyymmdd(utcMs) !== targetYyyymmdd) return null;
    const spH = String(sp.getUTCHours()).padStart(2, "0");
    const spM = String(sp.getUTCMinutes()).padStart(2, "0");
    return {
      time: `${spH}:${spM}`,
      sortKey: sp.getUTCHours() * 60 + sp.getUTCMinutes(),
    };
  }

  if (datePart !== targetYyyymmdd) return null;
  return {
    time: `${hh}:${mm}`,
    sortKey: Number(hh) * 60 + Number(mm),
  };
}

export class HubStore {
  constructor(ctx, env) {
    this.ctx = ctx;
    this.env = env;
  }

  async fetch(request) {
    const url = new URL(request.url);
    if (url.pathname === "/v1/usage") return this.handleUsage(request);
    if (url.pathname === "/v1/agenda") return this.handleAgenda(request);
    if (url.pathname.startsWith("/v1/bridge/")) return this.handleBridge(request);
    return json(404, { erro: "rota desconhecida" });
  }

  async handleUsage(request) {
    if (request.method === "GET") {
      const stored = await this.ctx.storage.get("usage");
      return json(200, stored ?? {});
    }
    if (request.method === "PUT") {
      const buf = await request.arrayBuffer();
      if (buf.byteLength > MAX_USAGE_BYTES) {
        return json(400, { erro: "payload excede 512 bytes" });
      }
      let parsed;
      try {
        parsed = JSON.parse(new TextDecoder().decode(buf));
      } catch {
        return json(400, { erro: "JSON inválido" });
      }
      const clean = validateUsagePayload(parsed);
      if (!clean) return json(400, { erro: "payload inválido" });
      await this.ctx.storage.put("usage", clean);
      return json(200, clean);
    }
    return json(405, { erro: "método não permitido" });
  }

  async handleAgenda(request) {
    if (request.method === "PUT") {
      let body;
      try {
        body = await request.json();
      } catch {
        return json(400, { erro: "JSON inválido" });
      }
      if (!body || typeof body !== "object" || Array.isArray(body) || !Array.isArray(body.events)) {
        return json(400, { erro: "payload inválido" });
      }
      const events = [];
      for (const ev of body.events.slice(0, MAX_AGENDA_EVENTS)) {
        if (!ev || typeof ev !== "object" || typeof ev.time !== "string" || typeof ev.title !== "string") {
          return json(400, { erro: "evento inválido" });
        }
        events.push({
          time: ev.time.trim().slice(0, 16),
          title: ev.title.trim().slice(0, 80),
        });
      }
      const updatedAt =
        Number.isInteger(body.updatedAt) && body.updatedAt > 0
          ? body.updatedAt
          : Math.floor(Date.now() / 1000);
      const agenda = { events, updatedAt };
      await this.ctx.storage.put("agenda", agenda);
      return json(200, agenda);
    }

    if (request.method === "GET") {
      let agenda = await this.ctx.storage.get("agenda");
      const gcalUrl =
        request.headers.get("x-internal-gcal-ics-url") || this.env?.GCAL_ICS_URL || "";
      const nowSec = Math.floor(Date.now() / 1000);
      const updatedSec =
        agenda && Number.isFinite(agenda.updatedAt)
          ? agenda.updatedAt > 1e12
            ? Math.floor(agenda.updatedAt / 1000)
            : agenda.updatedAt
          : 0;
      const stale =
        !agenda ||
        !Array.isArray(agenda.events) ||
        updatedSec <= 0 ||
        nowSec - updatedSec > AGENDA_CACHE_TTL_SEC;

      if (gcalUrl && stale) {
        try {
          const res = await fetch(gcalUrl);
          if (res.ok) {
            const icsText = await res.text();
            agenda = {
              events: parseIcsForDate(icsText, saoPauloYyyymmdd()),
              updatedAt: nowSec,
            };
            await this.ctx.storage.put("agenda", agenda);
          }
        } catch {
          // Nunca expor GCAL_ICS_URL em erros ou respostas.
        }
      }

      return json(
        200,
        agenda && Array.isArray(agenda.events) ? agenda : { events: [], updatedAt: 0 }
      );
    }

    return json(405, { erro: "método não permitido" });
  }

  async loadActiveBridgeQueue(nowSec) {
    const raw = await this.ctx.storage.get("bridge");
    if (!Array.isArray(raw)) return [];
    return raw.filter((m) => m && typeof m.ts === "number" && nowSec - m.ts < BRIDGE_TTL_SEC);
  }

  async handleBridge(request) {
    const nowSec = Math.floor(Date.now() / 1000);
    if (request.method === "POST") {
      const buf = await request.arrayBuffer();
      if (buf.byteLength > MAX_BRIDGE_BYTES) {
        return json(413, { erro: "payload excede 65536 bytes" });
      }
      const body = new TextDecoder().decode(buf);
      const queue = await this.loadActiveBridgeQueue(nowSec);
      const item = { id: crypto.randomUUID(), body, ts: nowSec };
      queue.push(item);
      const trimmed = queue.length > MAX_BRIDGE_ITEMS ? queue.slice(-MAX_BRIDGE_ITEMS) : queue;
      await this.ctx.storage.put("bridge", trimmed);
      return json(200, { ok: true, id: item.id, ts: item.ts });
    }

    if (request.method === "GET") {
      const messages = await this.loadActiveBridgeQueue(nowSec);
      await this.ctx.storage.put("bridge", []);
      return json(200, { messages });
    }

    if (request.method === "DELETE") {
      await this.ctx.storage.put("bridge", []);
      return json(200, { ok: true });
    }

    return json(405, { erro: "método não permitido" });
  }
}

async function forwardToHub(request, env, storeName) {
  if (!env.HUB_STORE) return json(500, { erro: "HUB_STORE não configurado" });
  const headers = new Headers(request.headers);
  headers.delete("x-internal-gcal-ics-url");
  if (env.GCAL_ICS_URL) headers.set("x-internal-gcal-ics-url", env.GCAL_ICS_URL);
  const hasBody = request.method === "PUT" || request.method === "POST";
  const body = hasBody ? await request.arrayBuffer() : undefined;
  const stub = env.HUB_STORE.get(env.HUB_STORE.idFromName(storeName));
  return stub.fetch(new Request(request.url, { method: request.method, headers, body }));
}

export default {
  async fetch(request, env) {
    if (!authorized(request, env)) return json(401, { erro: "chave inválida" });
    const url = new URL(request.url);
    if (url.pathname === "/v1/ping" && request.method === "GET") return json(200, { ok: true });
    if (url.pathname === "/v1/usage" || url.pathname === "/v1/agenda") {
      return forwardToHub(request, env, "global");
    }
    if (url.pathname.startsWith("/v1/bridge/")) {
      const room = url.pathname.slice("/v1/bridge/".length);
      if (!ROOM_RE.test(room)) return json(400, { erro: "sala inválida" });
      return forwardToHub(request, env, `bridge:${room}`);
    }
    return json(404, { erro: "rota desconhecida" });
  },
};
