// Renderiza as animações SVG do Clawd (repositório clawd-on-desk) quadro a quadro, em pixel art de 2 px por
// unidade, e grava PNGs + roteiro.json numa pasta. O empacotar.py transforma isso no C do firmware.
//
// Uso: node gerar.mjs [--clawd ~/projetos/clawd-on-desk] [--saida ./quadros]
// Precisa do Chromium do Playwright (npx playwright install chromium) e de npm install nesta pasta.

import { chromium } from 'playwright-core';
import { readFileSync, writeFileSync, mkdirSync, rmSync } from 'node:fs';
import { homedir } from 'node:os';
import { join } from 'node:path';

const args = process.argv.slice(2);
const opt = (n, d) => { const i = args.indexOf(`--${n}`); return i >= 0 ? args[i + 1] : d; };
const CLAWD = opt('clawd', join(homedir(), 'projetos', 'clawd-on-desk'));
const SAIDA = opt('saida', join(process.cwd(), 'quadros'));
const PX = 2;          // pixels por unidade do viewBox (meia unidade ainda aparece)
const LADO = 45 * PX;  // viewBox do tema: -15 -25 45 45
const FPS = 12;
const CICLO_MAX_MS = 8000;

// nome no firmware -> arquivo do tema Clawd (themes/clawd/theme.json)
export const ANIMACOES = {
  parado: 'clawd-idle-follow.svg',
  olhando: 'clawd-idle-look.svg',
  lendo: 'clawd-idle-reading.svg',
  cochilando: 'clawd-idle-doze.svg',
  dormindo: 'clawd-sleeping.svg',
  digitando: 'clawd-working-typing.svg',
  musica: 'clawd-headphones-groove.svg',
  construindo: 'clawd-working-building.svg',
  aviso: 'clawd-notification.svg',
  feliz: 'clawd-happy.svg',
  toque_esq: 'clawd-react-left.svg',
  toque_dir: 'clawd-react-right.svg',
};

rmSync(SAIDA, { recursive: true, force: true });
mkdirSync(SAIDA, { recursive: true });

const browser = await chromium.launch({ headless: true });
const page = await browser.newPage({ viewport: { width: LADO, height: LADO }, deviceScaleFactor: 1 });
const roteiro = { px: PX, lado: LADO, fps: FPS, animacoes: {} };

for (const [nome, arquivo] of Object.entries(ANIMACOES)) {
  let svg = readFileSync(join(CLAWD, 'assets', 'svg', arquivo), 'utf8');
  svg = svg.replace(/<svg([^>]*?)\swidth="[^"]*"/, '<svg$1').replace(/<svg([^>]*?)\sheight="[^"]*"/, '<svg$1');
  svg = svg.replace('<svg', `<svg width="${LADO}" height="${LADO}"`);
  await page.setContent(`<!doctype html><html><head><style>
    html,body{margin:0;padding:0;background:#000;overflow:hidden}
    svg{display:block} svg *{shape-rendering:crispEdges}
  </style></head><body>${svg}</body></html>`);
  await page.waitForTimeout(100);
  const ciclo = await page.evaluate((max) => {
    let d = 0;
    for (const a of document.getAnimations()) {
      const t = a.effect.getComputedTiming();
      const dur = (Number(t.duration) || 0) + (Number(t.delay) || 0);
      if (Number.isFinite(dur)) d = Math.max(d, dur);
    }
    return Math.min(Math.max(d, 1000), max);
  }, CICLO_MAX_MS);
  const n = Math.round((ciclo / 1000) * FPS);
  mkdirSync(join(SAIDA, nome), { recursive: true });
  for (let i = 0; i < n; i++) {
    const t = (i * 1000) / FPS;
    await page.evaluate((t) => {
      for (const a of document.getAnimations()) { a.pause(); a.currentTime = t; }
    }, t);
    await page.screenshot({ path: join(SAIDA, nome, `${String(i).padStart(3, '0')}.png`), clip: { x: 0, y: 0, width: LADO, height: LADO } });
  }
  roteiro.animacoes[nome] = { arquivo, quadros: n, ciclo_ms: Math.round(ciclo) };
  console.log(`${nome}: ${arquivo} ${n} quadros (${Math.round(ciclo)} ms)`);
}
writeFileSync(join(SAIDA, 'roteiro.json'), JSON.stringify(roteiro, null, 2));
await browser.close();
