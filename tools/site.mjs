#!/usr/bin/env node
/**
 * Build the download site's data and images (site/) from the GALLERY
 * repository and the latest GitHub release.
 *
 *   node tools/site.mjs                    everything below, in order
 *   node tools/site.mjs data               works metadata + release assets -> build/site/works.json
 *   node tools/site.mjs renders            16:9 frames from the real screensavers (needs `make snap`)
 *   node tools/site.mjs images             site/img/works/*.webp, site/img/screens/*.webp, site/img/og.jpg
 *   node tools/site.mjs html               write the catalogue and its JSON into site/index.html
 *
 *   --gallery <dir>   GALLERY checkout (default ../gallery)
 *
 * Metadata is loaded through the gallery's own Vite so its TypeScript stays
 * the single source of truth. Images are encoded in Chrome (Playwright from
 * the gallery's node_modules), because macOS has no WebP encoder on the CLI.
 */
import { execFileSync, spawn } from 'node:child_process';
import { existsSync } from 'node:fs';
import { mkdir, readFile, readdir, writeFile, unlink } from 'node:fs/promises';
import { createRequire } from 'node:module';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const argv = process.argv.slice(2);
const flag = (name, fallback) => {
  const i = argv.indexOf(name);
  return i >= 0 && argv[i + 1] ? argv[i + 1] : fallback;
};
const gallery = path.resolve(root, flag('--gallery', '../gallery'));
const steps = argv.filter((a) => ['data', 'renders', 'images', 'html'].includes(a));
const run = (step) => steps.length === 0 || steps.includes(step);

const BUILD = path.join(root, 'build/site');
const SITE = path.join(root, 'site');
const REPO = 'geniuskey/screensavers';
const RENDER_W = 1600;
const RENDER_H = 900;
const SETTLE_FRAMES = 45; // the gallery's thumbnails are taken 45 frames after `frame`

const galleryRequire = createRequire(path.join(gallery, 'package.json'));
const galleryImport = (name) => import(pathToFileURL(galleryRequire.resolve(name)).href);

await mkdir(BUILD, { recursive: true });

/* ─────────────────────────────── data ─────────────────────────────── */
if (run('data')) {
  const vite = await galleryImport('vite');
  const server = await vite.createServer({
    root: gallery,
    configFile: path.join(gallery, 'vite.config.ts'),
    server: { middlewareMode: true },
    logLevel: 'error',
  });
  const { artworks } = await server.ssrLoadModule('/src/artworks/registry.ts');
  const { getCollection } = await server.ssrLoadModule('/src/collections/index.ts');
  await server.close();

  const release = JSON.parse(
    execFileSync('gh', ['release', 'view', '--repo', REPO, '--json', 'tagName,publishedAt,assets'], {
      encoding: 'utf8',
    }),
  );
  const assets = new Map(release.assets.map((a) => [a.name.match(/^GALLERY-(\d{3})-/)?.[1] ?? a.name, a]));
  const zip = release.assets.find((a) => a.name.endsWith('.zip'));
  const url = (name) => `https://github.com/${REPO}/releases/download/${release.tagName}/${name}`;

  const srcFiles = await readdir(path.join(root, 'src/art'));
  const collections = new Map();
  const works = artworks.map(({ meta }) => {
    const asset = assets.get(meta.id);
    if (!asset) throw new Error(`no release asset for ${meta.id}`);
    const src = srcFiles.find((f) => f.startsWith(`${meta.id}-`));
    if (!src) throw new Error(`no src/art file for ${meta.id}`);
    if (!collections.has(meta.collection)) {
      const c = getCollection(meta.collection);
      collections.set(meta.collection, { id: c.id, slug: c.slug, title: c.title, theme: c.theme });
    }
    const ref = meta.references[0];
    return {
      id: meta.id,
      slug: meta.slug,
      art: src.replace(/\.c$/, ''),
      title: meta.title,
      tagline: meta.tagline,
      description: meta.description,
      collection: meta.collection,
      variations: meta.references.map((r) => r.name),
      file: asset.name,
      size: asset.size,
      url: url(asset.name),
      renderSeconds: ((ref.frame ?? 0) + SETTLE_FRAMES) / 60,
    };
  });

  const data = {
    version: release.tagName,
    published: release.publishedAt.slice(0, 10),
    zip: { file: zip.name, size: zip.size, url: url(zip.name) },
    collections: [...collections.values()],
    works,
  };
  await writeFile(path.join(BUILD, 'works.json'), JSON.stringify(data, null, 2));
  console.log(`data: ${works.length} works, ${data.collections.length} collections, ${data.version}`);
}

const data = JSON.parse(await readFile(path.join(BUILD, 'works.json'), 'utf8'));

/* ────────────────────────────── renders ───────────────────────────── */
if (run('renders')) {
  const dir = path.join(BUILD, 'renders');
  await mkdir(dir, { recursive: true });
  const todo = data.works.filter((w) => !existsSync(path.join(dir, `${w.id}.png`)));
  const one = (w) =>
    new Promise((resolve) => {
      const bin = path.join(root, 'build/mac', w.art);
      const prefix = path.join(dir, w.id);
      const t = Number(w.renderSeconds.toFixed(3));
      const started = Date.now();
      const child = spawn(bin, [prefix, String(RENDER_W), String(RENDER_H), '0', String(t)], { stdio: 'ignore' });
      child.on('exit', async (code) => {
        const ppm = `${prefix}-${t}s.ppm`;
        if (code !== 0 || !existsSync(ppm)) {
          console.error(`  FAILED ${w.id} (exit ${code})`);
          return resolve();
        }
        execFileSync('sips', ['-s', 'format', 'png', ppm, '--out', `${prefix}.png`], { stdio: 'ignore' });
        await unlink(ppm);
        console.log(`  ${w.id} ${w.art}  t=${t}s  ${((Date.now() - started) / 1000).toFixed(1)}s`);
        resolve();
      });
    });
  const queue = [...todo];
  const workers = Array.from({ length: Math.min(4, os.cpus().length) }, async () => {
    while (queue.length) await one(queue.shift());
  });
  await Promise.all(workers);
  console.log(`renders: ${todo.length} rendered`);
}

/* ─────────────────────────────── images ───────────────────────────── */
if (run('images')) {
  const pw = await galleryImport('playwright-core');
  const chromium = pw.chromium ?? pw.default.chromium;
  const browser = await chromium.launch({ channel: 'chrome', headless: true });
  const page = await browser.newPage();
  await page.setContent('<canvas></canvas>');

  // Resize and encode in the page: draw the source onto a canvas, read it back.
  const encode = async (file, width, height, type, quality) => {
    const bytes = await readFile(file);
    const mime = file.endsWith('.webp') ? 'image/webp' : file.endsWith('.jpg') ? 'image/jpeg' : 'image/png';
    const out = await page.evaluate(
      async ([b64, mime, width, height, type, quality]) => {
        const img = new Image();
        img.src = `data:${mime};base64,${b64}`;
        await img.decode();
        const canvas = document.createElement('canvas');
        canvas.width = width;
        canvas.height = height;
        const ctx = canvas.getContext('2d');
        ctx.imageSmoothingQuality = 'high';
        // cover-fit
        const s = Math.max(width / img.width, height / img.height);
        const w = img.width * s;
        const h = img.height * s;
        ctx.drawImage(img, (width - w) / 2, (height - h) / 2, w, h);
        return canvas.toDataURL(type, quality).split(',')[1];
      },
      [bytes.toString('base64'), mime, width, height, type, quality],
    );
    return Buffer.from(out, 'base64');
  };

  await mkdir(path.join(SITE, 'img/works'), { recursive: true });
  await mkdir(path.join(SITE, 'img/screens'), { recursive: true });
  let total = 0;
  for (const w of data.works) {
    const thumb = path.join(gallery, 'src/artworks', `${w.id}-${w.slug}`, 'thumbnail.webp');
    const a = await encode(thumb, 640, 800, 'image/webp', 0.84);
    await writeFile(path.join(SITE, 'img/works', `${w.id}.webp`), a);
    const render = path.join(BUILD, 'renders', `${w.id}.png`);
    let b = { length: 0 };
    if (existsSync(render)) {
      b = await encode(render, RENDER_W, RENDER_H, 'image/webp', 0.86);
      await writeFile(path.join(SITE, 'img/screens', `${w.id}.webp`), b);
    } else console.error(`  missing render ${w.id}`);
    total += a.length + b.length;
    console.log(`  ${w.id}  thumb ${(a.length / 1024).toFixed(0)} kB  screen ${(b.length / 1024).toFixed(0)} kB`);
  }

  // Share card: 1200 × 630, drawn from the hero work's screen render.
  const og = await browser.newPage({ viewport: { width: 1200, height: 630 }, deviceScaleFactor: 1 });
  const bg = (await readFile(path.join(SITE, 'img/screens/005.webp'))).toString('base64');
  await og.setContent(`<!DOCTYPE html><html><head>
    <link href="https://fonts.googleapis.com/css2?family=Cormorant+Garamond:ital,wght@0,300;1,300&family=Inter:wght@400;500&display=block" rel="stylesheet">
    <style>
      html,body{margin:0;width:1200px;height:630px;background:#0a0a0b;color:#ebe8e1;overflow:hidden}
      .bg{position:absolute;inset:0;background:url(data:image/webp;base64,${bg}) center/cover;opacity:.55}
      .shade{position:absolute;inset:0;background:radial-gradient(ellipse 60% 70% at 50% 50%,rgba(10,10,11,.82),rgba(10,10,11,.2) 70%,rgba(10,10,11,.6))}
      .c{position:absolute;inset:0;display:flex;flex-direction:column;align-items:center;justify-content:center;text-align:center}
      .mark{font:500 15px Inter;letter-spacing:.5em;margin-right:-.5em}
      .rule{width:56px;height:1px;background:#c8b48a;margin:30px 0 26px}
      h1{margin:0;font:300 104px/0.95 'Cormorant Garamond';letter-spacing:-.01em}
      h1 i{font-style:italic}
      p{margin:30px 0 0;font:400 13px Inter;letter-spacing:.32em;text-transform:uppercase;color:#a09c93}
      .frame{position:absolute;inset:22px;border:1px solid rgba(235,232,225,.14)}
    </style></head><body>
    <div class="bg"></div><div class="shade"></div><div class="frame"></div>
    <div class="c"><div class="mark">GALLERY</div><div class="rule"></div>
    <h1><i>Screensavers</i></h1><p>Sixty works &nbsp;·&nbsp; Native for Windows</p></div>
    </body></html>`);
  await og.evaluate(() => document.fonts.ready);
  await og.waitForTimeout(400);
  await og.screenshot({ path: path.join(SITE, 'img/og.jpg'), type: 'jpeg', quality: 88 });
  await browser.close();
  console.log(`images: ${(total / 1024 / 1024).toFixed(1)} MB + og.jpg`);
}

/* ──────────────────────────────── html ────────────────────────────── */
if (run('html')) {
  const esc = (s) =>
    String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]);
  const kb = (n) => `${Math.round(n / 1000)} KB`;
  const ROMAN = ['I', 'II', 'III', 'IV', 'V', 'VI', 'VII', 'VIII'];

  const chapters = data.collections
    .map((c, i) => {
      const works = data.works.filter((w) => w.collection === c.id);
      const first = works[0].id;
      const last = works.at(-1).id;
      const cards = works
        .map(
          (w) => `
        <li class="work reveal">
          <a class="work-link" href="#${w.id}" data-work="${w.id}" aria-label="${esc(w.id)} ${esc(w.title.en)} · ${esc(w.title.ko)}">
            <span class="work-img"><img src="img/works/${w.id}.webp" width="640" height="800" alt="" loading="lazy" decoding="async"></span>
            <span class="work-cap">
              <span class="work-no numeral">${w.id}</span>
              <span class="work-title"><span lang="ko">${esc(w.title.ko)}</span><span lang="en">${esc(w.title.en)}</span></span>
              <span class="work-alt"><span lang="ko">${esc(w.title.en)}</span><span lang="en">${esc(w.title.ko)}</span></span>
            </span>
          </a>
          <a class="work-dl" href="${esc(w.url)}" download aria-label="Download ${esc(w.file)}" title="${esc(w.file)}">
            <span class="numeral">.scr · ${kb(w.size)}</span><svg viewBox="0 0 12 12" aria-hidden="true"><path d="M6 1.5v8M2.5 6 6 9.5 9.5 6M2 11h8"/></svg>
          </a>
        </li>`,
        )
        .join('');
      return `
      <section class="chapter" id="room-${c.id}" aria-labelledby="room-${c.id}-title">
        <header class="chapter-head reveal">
          <span class="chapter-no">${ROMAN[i]}</span>
          <div>
            <h3 class="chapter-title display" id="room-${c.id}-title"><span lang="ko">${esc(c.title.ko)}</span><span lang="en">${esc(c.title.en)}</span></h3>
            <p class="chapter-theme"><span lang="ko">${esc(c.theme.ko)}</span><span lang="en">${esc(c.theme.en)}</span></p>
          </div>
          <span class="chapter-range numeral">${first} — ${last}</span>
        </header>
        <ol class="works">${cards}
        </ol>
      </section>`;
    })
    .join('\n');

  const json = JSON.stringify({
    version: data.version,
    published: data.published,
    zip: data.zip,
    collections: data.collections,
    works: data.works.map(({ renderSeconds, art, ...w }) => w),
  }).replace(/</g, '\\u003c');

  const file = path.join(SITE, 'index.html');
  let html = await readFile(file, 'utf8');
  const swap = (name, body) => {
    const re = new RegExp(`(<!-- ${name}:start -->)[\\s\\S]*?(<!-- ${name}:end -->)`);
    if (!re.test(html)) throw new Error(`marker ${name} not found in site/index.html`);
    html = html.replace(re, `$1${body}\n      $2`);
  };
  swap('catalogue', chapters);
  swap('data', `\n    <script type="application/json" id="works-data">${json}</script>`);
  // Release facts that appear in the static copy.
  html = html
    .replace(/data-version>[^<]*</g, `data-version>${data.version.replace(/^v/, '')}<`)
    .replace(/data-zip-size>[^<]*</g, `data-zip-size>${(data.zip.size / 1e6).toFixed(1)} MB<`)
    .replace(/data-published>[^<]*</g, `data-published>${data.published}<`)
    .replace(/href="[^"]*" data-zip/g, `href="${data.zip.url}" data-zip`)
    .replace(/"softwareVersion": "[^"]*"/, `"softwareVersion": "${data.version.replace(/^v/, '')}"`);
  await writeFile(file, html);
  console.log(`html: site/index.html (${(html.length / 1024).toFixed(0)} kB)`);
}
