// Relay do assistente (V1, D22): guarda o token de renovação do ChatGPT e repassa à
// assinatura só os dois pedidos que a placa faz. A placa usa uma chave própria (RELAY_KEY),
// que se troca a qualquer momento sem mexer na conta do ChatGPT.
//
// Segredos (wrangler secret put): RELAY_KEY, CHATGPT_REFRESH_TOKEN, CHATGPT_ACCOUNT_ID.
// Nada de token, áudio ou texto vai para o log.

import { DurableObject } from "cloudflare:workers";

const TOKEN_URL = "https://auth.openai.com/oauth/token";
const CLIENT_ID = "app_EMoamEEZ73f0CkXaXp7hrann";
const UPSTREAM = {
  "/v1/transcribe": "https://chatgpt.com/backend-api/transcribe",
  "/v1/responses": "https://chatgpt.com/backend-api/codex/responses",
};
const MAX_BODY = 1024 * 1024; // 1 MB: ~30 s de áudio a 16 kHz
const USER_AGENT = "esp32-assistente-relay/0.1";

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

async function sha256(text) {
  const d = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(text));
  return [...new Uint8Array(d)].map((x) => x.toString(16).padStart(2, "0")).join("");
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    if (!authorized(request, env)) return json(401, { erro: "chave inválida" });

    if (url.pathname === "/v1/ping" && request.method === "GET") return json(200, { ok: true });

    const upstream = UPSTREAM[url.pathname];
    if (!upstream || request.method !== "POST") return json(404, { erro: "rota desconhecida" });

    const declared = Number(request.headers.get("Content-Length") || 0);
    if (declared > MAX_BODY) return json(413, { erro: "corpo grande demais" });
    const body = await request.arrayBuffer();
    if (body.byteLength > MAX_BODY) return json(413, { erro: "corpo grande demais" });

    const store = env.TOKENS.get(env.TOKENS.idFromName("conta"));
    const t0 = Date.now();

    let access = await store.accessToken(false);
    if (!access) return json(502, { erro: "renovação do token falhou" });
    const tToken = Date.now();

    const send = (token) =>
      fetch(upstream, {
        method: "POST",
        headers: {
          Authorization: `Bearer ${token}`,
          "ChatGPT-Account-Id": env.CHATGPT_ACCOUNT_ID,
          originator: "codex_cli_rs",
          "User-Agent": USER_AGENT,
          "Content-Type": request.headers.get("Content-Type") || "application/octet-stream",
          Accept: request.headers.get("Accept") || "application/json",
        },
        body,
      });

    let resp = await send(access);
    if (resp.status === 401) {
      // token recusado antes da hora: renova uma vez e tenta de novo
      access = await store.accessToken(true);
      if (!access) return json(502, { erro: "renovação do token falhou" });
      resp = await send(access);
    }

    const headers = new Headers();
    for (const h of ["Content-Type", "Cache-Control"]) {
      const v = resp.headers.get(h);
      if (v) headers.set(h, v);
    }
    // Tempos para o teste da V1: quanto o relay gastou com o token e até a resposta começar.
    headers.set("X-Relay-Token-Ms", String(tToken - t0));
    headers.set("X-Relay-Upstream-Ms", String(Date.now() - tToken));
    return new Response(resp.body, { status: resp.status, headers });
  },
};

// Um único objeto guarda o token de acesso e o de renovação, que gira a cada renovação.
// O segredo CHATGPT_REFRESH_TOKEN é só a semente: trocá-lo recomeça do zero.
export class TokenStore extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    this.refreshing = null;
    ctx.blockConcurrencyWhile(async () => {
      ctx.storage.sql.exec(
        "CREATE TABLE IF NOT EXISTS tokens (id INTEGER PRIMARY KEY CHECK (id = 1), seed TEXT, refresh TEXT, access TEXT, exp INTEGER)"
      );
    });
  }

  row() {
    return this.ctx.storage.sql.exec("SELECT seed, refresh, access, exp FROM tokens WHERE id = 1").toArray()[0];
  }

  async accessToken(force) {
    const seed = await sha256(this.env.CHATGPT_REFRESH_TOKEN || "");
    let r = this.row();
    if (!r || r.seed !== seed) {
      this.ctx.storage.sql.exec(
        "INSERT OR REPLACE INTO tokens (id, seed, refresh, access, exp) VALUES (1, ?, ?, NULL, 0)",
        seed,
        this.env.CHATGPT_REFRESH_TOKEN || ""
      );
      r = this.row();
    }
    const now = Math.floor(Date.now() / 1000);
    if (!force && r.access && now < r.exp - 300) return r.access;

    // Pedidos ao mesmo tempo esperam a mesma renovação (o token de renovação só vale uma vez).
    if (!this.refreshing) {
      this.refreshing = this.refresh(r.refresh).finally(() => (this.refreshing = null));
    }
    return this.refreshing;
  }

  async refresh(refreshToken) {
    const resp = await fetch(TOKEN_URL, {
      method: "POST",
      headers: { "Content-Type": "application/json", "User-Agent": USER_AGENT },
      body: JSON.stringify({
        client_id: CLIENT_ID,
        grant_type: "refresh_token",
        refresh_token: refreshToken,
        scope: "openid profile email",
      }),
    });
    if (resp.status !== 200) {
      console.log(`renovação do token falhou: HTTP ${resp.status}`);
      return null;
    }
    const j = await resp.json();
    if (!j.access_token) return null;
    const exp = Math.floor(Date.now() / 1000) + (Number(j.expires_in) || 3600);
    this.ctx.storage.sql.exec(
      "UPDATE tokens SET access = ?, exp = ?, refresh = COALESCE(?, refresh) WHERE id = 1",
      j.access_token,
      exp,
      j.refresh_token || null
    );
    console.log(`token renovado (novo token de renovação: ${j.refresh_token ? "sim" : "não"})`);
    return j.access_token;
  }
}
