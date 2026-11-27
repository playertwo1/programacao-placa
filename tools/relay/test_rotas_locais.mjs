import assert from "node:assert/strict";
import { timingSafeEqual } from "node:crypto";
import worker, { HubStore, parseIcsForDate } from "../../relay/src/index.js";

if (typeof globalThis.crypto?.subtle?.timingSafeEqual !== "function") {
  globalThis.crypto.subtle.timingSafeEqual = (a, b) => timingSafeEqual(a, b);
}

const TEST_RELAY_KEY = "chave_teste_local_relay_32chars_01";
const TEST_GCAL_SECRET_URL = "https://calendar.example.invalid/private/segredo-ics-999/basic.ics";
const BASE_URL = "https://relay.local";

function createMockDurableNamespace(envRef) {
  const instances = new Map();
  return {
    idFromName(name) {
      return { name, toString: () => name };
    },
    get(id) {
      const key = typeof id === "string" ? id : id.name;
      if (!instances.has(key)) {
        const store = new Map();
        const state = {
          storage: {
            async get(k) {
              return store.get(k);
            },
            async put(k, v) {
              store.set(k, structuredClone(v));
            },
          },
        };
        instances.set(key, new HubStore(state, envRef));
      }
      const instance = instances.get(key);
      return {
        fetch: (request) => instance.fetch(request),
      };
    },
  };
}

function createTestEnv(extra = {}) {
  const env = {
    RELAY_KEY: TEST_RELAY_KEY,
    ...extra,
  };
  env.HUB_STORE = createMockDurableNamespace(env);
  return env;
}

function saoPauloTodayYyyymmdd() {
  const sp = new Date(Date.now() - 3 * 3600 * 1000);
  const y = sp.getUTCFullYear();
  const m = String(sp.getUTCMonth() + 1).padStart(2, "0");
  const d = String(sp.getUTCDate()).padStart(2, "0");
  return `${y}${m}${d}`;
}

async function callWorker(env, method, path, { auth = TEST_RELAY_KEY, body, contentType } = {}) {
  const headers = new Headers();
  if (auth !== null) headers.set("Authorization", `Bearer ${auth}`);
  if (contentType) headers.set("Content-Type", contentType);
  const req = new Request(`${BASE_URL}${path}`, {
    method,
    headers,
    body,
  });
  return worker.fetch(req, env);
}

const results = [];

// 1) Autenticacao: 401 sem Authorization ou chave errada
{
  const env = createTestEnv();
  const rNoAuth = await callWorker(env, "GET", "/v1/ping", { auth: null });
  assert.equal(rNoAuth.status, 401);

  const rWrong = await callWorker(env, "GET", "/v1/ping", {
    auth: "chave_errada_local_relay_32chars_99",
  });
  assert.equal(rWrong.status, 401);

  const rShort = await callWorker(env, "GET", "/v1/ping", { auth: "curta" });
  assert.equal(rShort.status, 401);
  results.push("1) Auth 401 sem header / chave errada: OK");
}

// 2) Ping 200
{
  const env = createTestEnv();
  const res = await callWorker(env, "GET", "/v1/ping");
  assert.equal(res.status, 200);
  assert.deepEqual(await res.json(), { ok: true });
  results.push("2) GET /v1/ping 200 {ok:true}: OK");
}

// 3) PUT/GET /v1/usage + rejeicao 400 para strings/chaves/tamanho
{
  const env = createTestEnv();
  const validUsage = {
    claudeSessionPct: 42.5,
    claudeSessionResetMin: 120,
    claudeWeekPct: 18,
    claudeWeekResetMin: 4320,
    codexSessionPct: 10,
    codexSessionResetMin: 60,
    codexWeekPct: null,
    codexWeekResetMin: 0,
    claudeStale: false,
    codexStale: true,
    updatedAt: 1764200000,
  };

  const putOk = await callWorker(env, "PUT", "/v1/usage", {
    body: JSON.stringify(validUsage),
    contentType: "application/json",
  });
  assert.equal(putOk.status, 200);

  const getOk = await callWorker(env, "GET", "/v1/usage");
  assert.equal(getOk.status, 200);
  assert.deepEqual(await getOk.json(), validUsage);

  const putStr = await callWorker(env, "PUT", "/v1/usage", {
    body: JSON.stringify({ claudeSessionPct: "token_secreto" }),
    contentType: "application/json",
  });
  assert.equal(putStr.status, 400);

  const putExtraKey = await callWorker(env, "PUT", "/v1/usage", {
    body: JSON.stringify({ accessToken: 123 }),
    contentType: "application/json",
  });
  assert.equal(putExtraKey.status, 400);

  const putOutOfRange = await callWorker(env, "PUT", "/v1/usage", {
    body: JSON.stringify({ claudeSessionPct: 101 }),
    contentType: "application/json",
  });
  assert.equal(putOutOfRange.status, 400);

  const putTooBig = await callWorker(env, "PUT", "/v1/usage", {
    body: JSON.stringify({ claudeSessionPct: 10, pad: "x".repeat(520) }),
    contentType: "application/json",
  });
  assert.equal(putTooBig.status, 400);

  results.push("3) PUT/GET /v1/usage + validacao estrita 400: OK");
}

// 4) PUT/GET /v1/agenda + ICS via GCAL_ICS_URL sem vazar URL secreta
{
  const envManual = createTestEnv();
  const manualAgenda = {
    events: [
      { time: "09:00", title: "Daily" },
      { time: "15:30", title: "Revisao firmware" },
    ],
    updatedAt: Math.floor(Date.now() / 1000),
  };
  const putAgenda = await callWorker(envManual, "PUT", "/v1/agenda", {
    body: JSON.stringify(manualAgenda),
    contentType: "application/json",
  });
  assert.equal(putAgenda.status, 200);

  const getAgenda = await callWorker(envManual, "GET", "/v1/agenda");
  assert.equal(getAgenda.status, 200);
  assert.deepEqual(await getAgenda.json(), manualAgenda);

  const today = saoPauloTodayYyyymmdd();
  const sampleIcs = [
    "BEGIN:VCALENDAR",
    "VERSION:2.0",
    "BEGIN:VEVENT",
    `DTSTART;TZID=America/Sao_Paulo:${today}T140000`,
    "SUMMARY:Dentista",
    "END:VEVENT",
    "BEGIN:VEVENT",
    `DTSTART:${today}T123000Z`,
    "SUMMARY:Reuniao\\, equipe",
    "END:VEVENT",
    "BEGIN:VEVENT",
    "DTSTART;TZID=America/Sao_Paulo:20200101T100000",
    "SUMMARY:Evento antigo",
    "END:VEVENT",
    "END:VCALENDAR",
  ].join("\r\n");

  const origFetch = globalThis.fetch;
  let fetchedUrl = null;
  globalThis.fetch = async (url) => {
    fetchedUrl = String(url);
    return new Response(sampleIcs, { status: 200 });
  };

  try {
    const envIcs = createTestEnv({ GCAL_ICS_URL: TEST_GCAL_SECRET_URL });
    const resIcs = await callWorker(envIcs, "GET", "/v1/agenda");
    assert.equal(resIcs.status, 200);
    assert.equal(fetchedUrl, TEST_GCAL_SECRET_URL);
    const rawBody = await resIcs.text();
    assert.equal(rawBody.includes(TEST_GCAL_SECRET_URL), false);
    assert.equal(rawBody.includes("segredo-ics-999"), false);
    const parsed = JSON.parse(rawBody);
    assert.equal(typeof parsed.updatedAt, "number");
    assert.deepEqual(parsed.events, [
      { time: "09:30", title: "Reuniao, equipe" },
      { time: "14:00", title: "Dentista" },
    ]);

    // Segundo GET dentro de 10 min usa cache sem refazer fetch
    fetchedUrl = null;
    const resCached = await callWorker(envIcs, "GET", "/v1/agenda");
    assert.equal(resCached.status, 200);
    assert.equal(fetchedUrl, null);
  } finally {
    globalThis.fetch = origFetch;
  }

  // Teste direto do helper parseIcsForDate com virada UTC->UTC-3
  const utcRolloverIcs = [
    "BEGIN:VCALENDAR",
    "BEGIN:VEVENT",
    "DTSTART:20261128T013000Z",
    "SUMMARY:Evento noturno",
    "END:VEVENT",
    "END:VCALENDAR",
  ].join("\n");
  assert.deepEqual(parseIcsForDate(utcRolloverIcs, "20261127"), [
    { time: "22:30", title: "Evento noturno" },
  ]);

  results.push("4) PUT/GET /v1/agenda + ICS GCAL_ICS_URL sem vazamento: OK");
}

// 5) /v1/bridge/:room POST -> GET -> GET vazio + 413 >64KB + DELETE + room invalido 400
{
  const env = createTestEnv();
  const room = "sala_teste_1234";

  const badRoom = await callWorker(env, "GET", "/v1/bridge/curta");
  assert.equal(badRoom.status, 400);

  const post1 = await callWorker(env, "POST", `/v1/bridge/${room}`, {
    body: JSON.stringify({ iv: "abc", ct: "cifrado1" }),
    contentType: "application/json",
  });
  assert.equal(post1.status, 200);

  const get1 = await callWorker(env, "GET", `/v1/bridge/${room}`);
  assert.equal(get1.status, 200);
  const g1Json = await get1.json();
  assert.equal(g1Json.messages.length, 1);
  assert.equal(typeof g1Json.messages[0].id, "string");
  assert.equal(typeof g1Json.messages[0].ts, "number");
  assert.equal(g1Json.messages[0].body, JSON.stringify({ iv: "abc", ct: "cifrado1" }));

  const get2 = await callWorker(env, "GET", `/v1/bridge/${room}`);
  assert.equal(get2.status, 200);
  assert.deepEqual(await get2.json(), { messages: [] });

  const tooBig = await callWorker(env, "POST", `/v1/bridge/${room}`, {
    body: "A".repeat(65537),
    contentType: "text/plain",
  });
  assert.equal(tooBig.status, 413);

  const post2 = await callWorker(env, "POST", `/v1/bridge/${room}`, {
    body: "mensagem_para_deletar",
    contentType: "text/plain",
  });
  assert.equal(post2.status, 200);

  const del = await callWorker(env, "DELETE", `/v1/bridge/${room}`);
  assert.equal(del.status, 200);

  const getAfterDel = await callWorker(env, "GET", `/v1/bridge/${room}`);
  assert.equal(getAfterDel.status, 200);
  assert.deepEqual(await getAfterDel.json(), { messages: [] });

  results.push("5) /v1/bridge/:room POST->GET->vazio, 413 >64KB, DELETE, room 400: OK");
}

for (const line of results) console.log(line);
console.log("RELAY_LOCAL_TESTS_OK");
