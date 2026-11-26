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

export default {
  async fetch(request, env) {
    if (!authorized(request, env)) return json(401, { erro: "chave inválida" });
    const url = new URL(request.url);
    if (url.pathname === "/v1/ping" && request.method === "GET") return json(200, { ok: true });
    return json(404, { erro: "rota desconhecida" });
  },
};
