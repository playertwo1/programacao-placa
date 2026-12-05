// Ponte Habblaud -> placa (produto Programação).
//
// Abre o escritório do Habblaud (servidor local, padrão http://127.0.0.1:4747) num Chromium headless de
// 480x480, centraliza a câmera na sala mais relevante, lê os pixels do canvas do mundo (sem a interface por
// cima) e serve o quadro para a placa em RGB565 little-endian comprimido com deflate cru (a ROM do ESP32-S3
// descomprime com tinfl). A placa só baixa quando o quadro muda (ETag / If-None-Match).
//
// Rotas (todas exigem "Authorization: Bearer <chave>" e cliente em IPv4 privado):
//   GET /api/placa/quadro  -> 200 (deflate cru de 480*480*2 bytes; X-Largura, X-Altura, ETag) ou 304
//   GET /api/placa/estado  -> JSON curto: sala, agentes, quem precisa de você
//
// Uso: node ponte.mjs [--porta 23450] [--habblaud http://127.0.0.1:4747] [--zoom 1.5] [--nova-chave]
// A chave fica em ~/.habblaud-placa.json; --nova-chave gera outra e mostra uma vez.

import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { randomBytes, createHash, timingSafeEqual } from 'node:crypto';
import { readFileSync, writeFileSync, existsSync } from 'node:fs';
import { homedir, networkInterfaces } from 'node:os';
import { join } from 'node:path';
import { deflateRawSync } from 'node:zlib';

const args = process.argv.slice(2);
const opt = (n, d) => { const i = args.indexOf(`--${n}`); return i >= 0 ? args[i + 1] : d; };
const PORTA = Number(opt('porta', process.env.HABBLAUD_PLACA_PORTA ?? 23450));
const HABBLAUD = opt('habblaud', process.env.HABBLAUD_URL ?? 'http://127.0.0.1:4747');
const ZOOM = Number(opt('zoom', 1.5));
const LADO = 480;
const INTERVALO_MS = 250;           // captura no máximo 4 quadros/s
const OCIOSO_MS = 60_000;           // sem placa pedindo há 1 min: para de capturar
const HABBLAUD_DIR = process.env.HABBLAUD_DIR ?? join(homedir(), 'projetos', 'habblaud');

// ---------- chave ----------
const ARQ_CHAVE = join(homedir(), '.habblaud-placa.json');
function carregarChave() {
  if (!args.includes('--nova-chave') && existsSync(ARQ_CHAVE)) {
    try { return JSON.parse(readFileSync(ARQ_CHAVE, 'utf8')).chave; } catch { /* gera outra */ }
  }
  const chave = randomBytes(24).toString('base64url');
  writeFileSync(ARQ_CHAVE, JSON.stringify({ chave }, null, 2), { mode: 0o600 });
  console.log(`[ponte] chave nova gravada em ${ARQ_CHAVE}`);
  return chave;
}
const CHAVE = carregarChave();
const CHAVE_HASH = createHash('sha256').update(CHAVE).digest();

function autorizado(req) {
  const m = /^Bearer (.+)$/.exec(req.headers.authorization ?? '');
  if (!m) return false;
  return timingSafeEqual(createHash('sha256').update(m[1]).digest(), CHAVE_HASH);
}

function ipPrivado(ip) {
  const v4 = ip.replace(/^::ffff:/, '');
  const p = v4.split('.').map(Number);
  if (p.length !== 4 || p.some((n) => !(n >= 0 && n <= 255))) return false;
  return p[0] === 10 || p[0] === 127 || (p[0] === 192 && p[1] === 168) || (p[0] === 172 && p[1] >= 16 && p[1] <= 31);
}

// ---------- captura ----------
const require = createRequire(join(HABBLAUD_DIR, 'package.json'));
const { chromium } = require('playwright-core');

let quadro = null;          // { corpo: Buffer, etag: string }
let estado = { sala: null, agentes: [], precisaDeVoce: [], em: 0 };
let ultimoPedido = 0;
let salaAtual = null;

const PRIORIDADE = { waiting: 3, working: 2, shell: 2, idle: 1 };

function escolherSala(st) {
  const porSala = new Map();
  for (const c of st.chars ?? []) {
    if (!c.room || c.leaving) continue;
    const p = PRIORIDADE[c.status] ?? 0;
    porSala.set(c.room, Math.max(porSala.get(c.room) ?? 0, p));
  }
  const salas = (st.rooms ?? []).filter((r) => r.phase === 'ready');
  if (!salas.length) return null;
  let melhor = null, melhorP = -1;
  for (const r of salas) {
    const p = porSala.get(r.id) ?? 0;
    if (p > melhorP) { melhor = r; melhorP = p; }
  }
  // Fica na sala atual enquanto ela empatar com a melhor (evita pular entre salas).
  const atual = salas.find((r) => r.id === salaAtual);
  if (atual && (porSala.get(atual.id) ?? 0) >= melhorP) return atual;
  return melhor;
}

async function abrir() {
  const browser = await chromium.launch({ headless: true });
  const page = await browser.newPage({ viewport: { width: LADO, height: LADO }, deviceScaleFactor: 1, locale: 'pt-BR' });
  await page.addInitScript(() => localStorage.setItem('habblaud:locale', 'pt-BR'));
  page.on('pageerror', (e) => console.log('[ponte] erro na página:', e.message));
  await page.goto(`${HABBLAUD}/`, { waitUntil: 'load', timeout: 60_000 });
  await page.waitForFunction(() => window.habblaud?.world?.debug, null, { timeout: 60_000 });
  return { browser, page };
}

async function capturar(page) {
  const st = await page.evaluate(() => window.habblaud.world.debug.state());
  const sala = escolherSala(st);
  if (sala && sala.id !== salaAtual) {
    salaAtual = sala.id;
    console.log(`[ponte] sala: ${sala.name}`);
  }
  if (sala) await page.evaluate(([id, z]) => window.habblaud.world.debug.lookAtRoom(id, z), [sala.id, ZOOM]);
  const b64 = await page.evaluate((lado) => {
    const src = document.querySelector('canvas#world');
    const tmp = (window.__placaCanvas ??= Object.assign(document.createElement('canvas'), { width: lado, height: lado }));
    const ctx = tmp.getContext('2d', { willReadFrequently: true });
    ctx.imageSmoothingEnabled = false;
    ctx.fillStyle = '#000';
    ctx.fillRect(0, 0, lado, lado);
    ctx.drawImage(src, 0, 0, lado, lado);
    const px = ctx.getImageData(0, 0, lado, lado).data;
    const out = new Uint8Array(lado * lado * 2);
    for (let i = 0, o = 0; i < px.length; i += 4, o += 2) {
      const v = ((px[i] & 0xf8) << 8) | ((px[i + 1] & 0xfc) << 3) | (px[i + 2] >> 3);
      out[o] = v & 0xff;
      out[o + 1] = v >> 8;
    }
    let s = '';
    for (let i = 0; i < out.length; i += 0x8000) s += String.fromCharCode.apply(null, out.subarray(i, i + 0x8000));
    return btoa(s);
  }, LADO);
  const cru = Buffer.from(b64, 'base64');
  const etag = '"' + createHash('sha1').update(cru).digest('hex').slice(0, 16) + '"';
  if (!quadro || quadro.etag !== etag) quadro = { corpo: deflateRawSync(cru, { level: 6 }), etag };

  const naSala = (st.chars ?? []).filter((c) => sala && c.room === sala.id && !c.leaving);
  estado = {
    sala: sala?.name ?? null,
    agentes: naSala.map((c) => ({ nome: c.name, status: c.status })),
    precisaDeVoce: (st.chars ?? []).filter((c) => c.status === 'waiting').map((c) => c.name),
    em: Date.now(),
  };
}

async function laco() {
  for (;;) {
    let sessao;
    try {
      sessao = await abrir();
      console.log(`[ponte] escritório aberto (${HABBLAUD})`);
      for (;;) {
        const t0 = Date.now();
        if (t0 - ultimoPedido < OCIOSO_MS || !quadro) await capturar(sessao.page);
        await new Promise((r) => setTimeout(r, Math.max(30, INTERVALO_MS - (Date.now() - t0))));
      }
    } catch (e) {
      console.log('[ponte] falhou, reabrindo em 5 s:', e.message);
      try { await sessao?.browser.close(); } catch { /* já fechado */ }
      await new Promise((r) => setTimeout(r, 5000));
    }
  }
}

// ---------- HTTP ----------
const servidor = createServer((req, res) => {
  const ip = req.socket.remoteAddress ?? '';
  if (!ipPrivado(ip)) { res.writeHead(403).end(); return; }
  if (!autorizado(req)) { res.writeHead(401).end(); return; }
  ultimoPedido = Date.now();
  const url = new URL(req.url, 'http://placa');
  if (req.method === 'GET' && url.pathname === '/api/placa/quadro') {
    if (!quadro) { res.writeHead(503, { 'Retry-After': '1' }).end(); return; }
    if (req.headers['if-none-match'] === quadro.etag) { res.writeHead(304, { ETag: quadro.etag }).end(); return; }
    res.writeHead(200, {
      'Content-Type': 'application/octet-stream',
      'Content-Length': quadro.corpo.length,
      ETag: quadro.etag,
      'X-Largura': LADO,
      'X-Altura': LADO,
      'X-Formato': 'rgb565le-deflate',
    }).end(quadro.corpo);
    return;
  }
  if (req.method === 'GET' && url.pathname === '/api/placa/estado') {
    const corpo = JSON.stringify(estado);
    res.writeHead(200, { 'Content-Type': 'application/json', 'Content-Length': Buffer.byteLength(corpo) }).end(corpo);
    return;
  }
  res.writeHead(404).end();
});
servidor.keepAliveTimeout = 15_000;

const ips = Object.values(networkInterfaces()).flat().filter((i) => i && i.family === 'IPv4' && !i.internal && ipPrivado(i.address)).map((i) => i.address);
servidor.listen(PORTA, '0.0.0.0', () => {
  console.log(`[ponte] ouvindo na porta ${PORTA}: ${ips.map((ip) => `http://${ip}:${PORTA}`).join(', ')}`);
  if (args.includes('--mostrar-chave')) console.log(`[ponte] chave: ${CHAVE}`);
});
laco();
