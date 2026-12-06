#!/usr/bin/env node
/**
 * Build the download site's data and images (site/) from the GALLERY
 * repository and the latest GitHub release.
 *
 *   node tools/site.mjs                    everything below, in order
 *   node tools/site.mjs data               works metadata + release assets -> build/site/works.json
 *   node tools/site.mjs renders            16:9 frames from the real screensavers (needs `make snap`)
 *   node tools/site.mjs images             site/img/works/*.webp, site/img/screens/*.webp, site/img/og.jpg
 *   node tools/site.mjs cards              site/img/cards/*.jpg, one 1200 × 630 share card per work
 *   node tools/site.mjs html               the catalogue and its JSON in site/index.html, one page
 *                                          per work (site/<id>-<slug>/index.html) and site/sitemap.xml
 *
 *   --gallery <dir>   GALLERY checkout (default ../gallery)
 *
 * Metadata is loaded through the gallery's own Vite so its TypeScript stays
 * the single source of truth. Images are encoded in Chrome (Playwright from
 * the gallery's node_modules), because macOS has no WebP encoder on the CLI.
 */
import { execFileSync, spawn } from 'node:child_process';
import { existsSync } from 'node:fs';
import { mkdir, readFile, readdir, rm, writeFile, unlink } from 'node:fs/promises';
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
const steps = argv.filter((a) => ['data', 'renders', 'images', 'cards', 'html'].includes(a));
const run = (step) => steps.length === 0 || steps.includes(step);

const BUILD = path.join(root, 'build/site');
const SITE = path.join(root, 'site');
const REPO = 'geniuskey/screensavers';
const RENDER_W = 1600;
const RENDER_H = 900;
const SETTLE_FRAMES = 45; // the gallery's thumbnails are taken 45 frames after `frame`
const ORIGIN = 'https://pages.euiyun.com/screensavers/';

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

/* ─────────────────────────────── cards ────────────────────────────── */
// Share cards for the work pages: the screen render, cropped to 1200 × 630, as JPEG
// (not every link-preview crawler reads WebP).
if (run('cards')) {
  const pw = await galleryImport('playwright-core');
  const chromium = pw.chromium ?? pw.default.chromium;
  const browser = await chromium.launch({ channel: 'chrome', headless: true });
  const page = await browser.newPage();
  await mkdir(path.join(SITE, 'img/cards'), { recursive: true });
  let total = 0;
  for (const w of data.works) {
    const b64 = (await readFile(path.join(SITE, 'img/screens', `${w.id}.webp`))).toString('base64');
    const out = await page.evaluate(async (b64) => {
      const img = new Image();
      img.src = `data:image/webp;base64,${b64}`;
      await img.decode();
      const canvas = document.createElement('canvas');
      canvas.width = 1200;
      canvas.height = 630;
      const ctx = canvas.getContext('2d');
      ctx.imageSmoothingQuality = 'high';
      const s = Math.max(1200 / img.width, 630 / img.height);
      ctx.drawImage(img, (1200 - img.width * s) / 2, (630 - img.height * s) / 2, img.width * s, img.height * s);
      return canvas.toDataURL('image/jpeg', 0.82).split(',')[1];
    }, b64);
    const buf = Buffer.from(out, 'base64');
    await writeFile(path.join(SITE, 'img/cards', `${w.id}.jpg`), buf);
    total += buf.length;
  }
  await browser.close();
  console.log(`cards: ${data.works.length} share cards, ${(total / 1024 / 1024).toFixed(1)} MB`);
}

/* ──────────────────────────────── html ────────────────────────────── */
if (run('html')) {
  const esc = (s) =>
    String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]);
  const kb = (n) => `${Math.round(n / 1000)} KB`;
  const ROMAN = ['I', 'II', 'III', 'IV', 'V', 'VI', 'VII', 'VIII'];
  const pageDir = (w) => `${w.id}-${w.slug}`;

  const chapters = data.collections
    .map((c, i) => {
      const works = data.works.filter((w) => w.collection === c.id);
      const first = works[0].id;
      const last = works.at(-1).id;
      const cards = works
        .map(
          (w) => `
        <li class="work reveal">
          <a class="work-link" href="${pageDir(w)}/" data-work="${w.id}" aria-label="${esc(w.id)} ${esc(w.title.en)} · ${esc(w.title.ko)}">
            <span class="work-img"><img src="img/works/${w.id}.webp" width="640" height="800" alt="${esc(w.id)} ${esc(w.title.ko)} · ${esc(w.title.en)}" loading="lazy" decoding="async"></span>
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

  /* One page per work, so each can be found and shared on its own. */
  const version = data.version.replace(/^v/, '');
  const footer = html.match(/<footer class="foot">[\s\S]*?<\/footer>/)[0];
  const langScript = html.match(/<script>\s*\(function \(\) \{\s*var d = document\.documentElement[\s\S]*?<\/script>/)[0];
  const both = (o, tag = 'span') => `<${tag} lang="ko">${esc(o.ko)}</${tag}><${tag} lang="en">${esc(o.en)}</${tag}>`;
  const clip = (s, n) => (s.length <= n ? s : `${s.slice(0, n - 1).replace(/\s+\S*$/, '')}…`);
  const roomNo = new Map(data.collections.map((c, i) => [c.id, ROMAN[i]]));
  const collectionOf = new Map(data.collections.map((c) => [c.id, c]));

  const page = (w, i) => {
    const prev = data.works[(i - 1 + data.works.length) % data.works.length];
    const next = data.works[(i + 1) % data.works.length];
    const c = collectionOf.get(w.collection);
    const url = `${ORIGIN}${pageDir(w)}/`;
    const card = `${ORIGIN}img/cards/${w.id}.jpg`;
    const titles = {
      ko: `${w.title.ko} ${w.title.en} — Windows 화면 보호기 · GALLERY Screensavers`,
      en: `${w.title.en} — Windows screensaver · GALLERY Screensavers`,
    };
    const desc = {
      ko: clip(`${w.tagline.ko} ${w.description.ko}`, 150),
      en: clip(`${w.tagline.en} ${w.description.en}`, 160),
    };
    const ld = {
      '@context': 'https://schema.org',
      '@graph': [
        {
          '@type': 'SoftwareApplication',
          name: `GALLERY ${w.id} · ${w.title.en}`,
          alternateName: w.title.ko,
          description: w.description.en,
          url,
          image: card,
          screenshot: `${ORIGIN}img/screens/${w.id}.webp`,
          applicationCategory: 'MultimediaApplication',
          applicationSubCategory: 'Screensaver',
          operatingSystem: 'Windows',
          softwareVersion: version,
          datePublished: data.published,
          fileSize: `${Math.round(w.size / 1000)} KB`,
          downloadUrl: w.url,
          isAccessibleForFree: true,
          offers: { '@type': 'Offer', price: '0', priceCurrency: 'USD' },
          creator: { '@type': 'Person', name: 'EUIYUN' },
          publisher: { '@type': 'Organization', name: 'Euiyun Lab', url: 'https://euiyun.com' },
          isPartOf: { '@type': 'SoftwareApplication', name: 'GALLERY Screensavers', url: ORIGIN },
        },
        {
          '@type': 'BreadcrumbList',
          itemListElement: [
            { '@type': 'ListItem', position: 1, name: 'GALLERY Screensavers', item: ORIGIN },
            { '@type': 'ListItem', position: 2, name: `${w.id} ${w.title.en}`, item: url },
          ],
        },
      ],
    };
    const titlesJson = JSON.stringify(titles).replace(/</g, '\\u003c');
    return `<!DOCTYPE html>
<html lang="ko" data-lang="ko">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
  <title>${esc(titles.ko)}</title>
  <meta name="description" content="${esc(desc.ko)}">
  <link rel="canonical" href="${url}">
  <meta name="theme-color" content="#0a0a0b">
  <meta name="color-scheme" content="dark">
  <meta property="og:type" content="website">
  <meta property="og:site_name" content="GALLERY Screensavers">
  <meta property="og:title" content="${esc(titles.ko)}">
  <meta property="og:description" content="${esc(desc.ko)}">
  <meta property="og:url" content="${url}">
  <meta property="og:image" content="${card}">
  <meta property="og:image:width" content="1200">
  <meta property="og:image:height" content="630">
  <meta property="og:image:alt" content="${esc(`${w.title.ko} · ${w.title.en}`)}">
  <meta property="og:locale" content="ko_KR">
  <meta property="og:locale:alternate" content="en_US">
  <meta name="twitter:card" content="summary_large_image">
  <link rel="icon" href="../favicon.svg" type="image/svg+xml">
  <link rel="preload" as="image" href="../img/screens/${w.id}.webp" fetchpriority="high">
  <link rel="preconnect" href="https://fonts.googleapis.com">
  <link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
  <link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Cormorant+Garamond:ital,wght@0,300;0,400;0,500;1,300;1,400&family=IBM+Plex+Mono:wght@400&family=Inter:wght@300;400;500&family=Noto+Serif+KR:wght@300;400&display=swap">
  <link rel="stylesheet" href="../assets/site.css">
  ${langScript}
  <script type="application/ld+json">${JSON.stringify(ld).replace(/</g, '\\u003c')}</script>
</head>
<body class="piece-page">
  <header class="top is-scrolled">
    <div class="top-inner">
      <a class="brand" href="../" aria-label="GALLERY Screensavers">
        <span class="brand-mark">GALLERY</span>
        <span class="brand-sub">Screensavers</span>
      </a>
      <div class="top-actions">
        <div class="lang" role="group" aria-label="Language">
          <button type="button" data-set-lang="ko" aria-pressed="true">KO</button>
          <span aria-hidden="true">/</span>
          <button type="button" data-set-lang="en" aria-pressed="false">EN</button>
        </div>
        <a class="btn btn-line btn-sm" href="../#collection">
          <span lang="ko">60점 모두 보기</span><span lang="en">All sixty works</span>
        </a>
      </div>
    </div>
  </header>

  <main class="piece">
    <article class="detail-inner">
      <figure class="detail-screen">
        <div class="detail-glass"><img src="../img/screens/${w.id}.webp" width="1600" height="900" alt="${esc(`${w.title.ko} · ${w.title.en} — ${w.variations[0].ko} · ${w.variations[0].en}`)}" fetchpriority="high"></div>
      </figure>
      <div class="detail-body">
        <p class="label detail-room"><span class="numeral">${w.id}</span> · <a class="link" href="../#room-${c.id}"><span lang="ko">${roomNo.get(c.id)} · ${esc(c.title.ko)}</span><span lang="en">Room ${roomNo.get(c.id)} · ${esc(c.title.en)}</span></a></p>
        <h1 class="display detail-title">${both(w.title)}</h1>
        <p class="detail-alt"><span lang="ko">${esc(w.title.en)}</span><span lang="en">${esc(w.title.ko)}</span></p>
        <p class="detail-tagline">${both(w.tagline)}</p>
        <p class="detail-desc">${both(w.description)}</p>
        <div class="detail-vars">
          <h2 class="label"><span lang="ko">변주 ${w.variations.length}</span><span lang="en">Variations · ${w.variations.length}</span></h2>
          <ol>${w.variations.map((v) => `<li>${both(v)}</li>`).join('')}</ol>
        </div>
        <div class="detail-actions">
          <a class="btn btn-solid" href="${esc(w.url)}" download>
            <svg class="ico" viewBox="0 0 12 12" aria-hidden="true"><path d="M6 1.5v8M2.5 6 6 9.5 9.5 6M2 11h8"/></svg>
            <span class="btn-text"><span lang="ko">이 작품 받기</span><span lang="en">Download this work</span></span>
            <span class="btn-meta numeral">.scr · ${kb(w.size)}</span>
          </a>
          <a class="btn btn-ghost" href="https://gallery.euiyun.com/ko/art/${w.id}" data-gallery>
            <span class="btn-text"><span lang="ko">갤러리에서 보기</span><span lang="en">View in GALLERY</span></span>
            <svg class="ico" viewBox="0 0 12 12" aria-hidden="true"><path d="M3.5 8.5 8.5 3.5M4 3.5h4.5V8"/></svg>
          </a>
        </div>
        <p class="detail-file numeral">${esc(w.file)} · ${w.size.toLocaleString('en-US')} bytes · v${version}</p>
        <p class="detail-howto"><span lang="ko">파일을 우클릭하고 <b>설치</b>를 누르면 화면 보호기 목록에 <i>GALLERY ${w.id} · ${esc(w.title.en)}</i>로 나타난다. Windows 64비트, OpenGL 3.3 이상. <a class="link" href="../#install">설치 안내</a></span><span lang="en">Right-click the file and choose <b>Install</b>; it appears in the list as <i>GALLERY ${w.id} · ${esc(w.title.en)}</i>. 64-bit Windows, OpenGL 3.3 or later. <a class="link" href="../#install">Installation</a></span></p>
      </div>
      <nav class="detail-nav" aria-label="Works">
        <a href="../${pageDir(prev)}/" rel="prev" aria-label="${esc(`${prev.id} ${prev.title.en}`)}"><svg viewBox="0 0 14 14" aria-hidden="true"><path d="M9 2 4 7l5 5"/></svg></a>
        <span class="numeral">${w.id} / ${data.works.at(-1).id}</span>
        <a href="../${pageDir(next)}/" rel="next" aria-label="${esc(`${next.id} ${next.title.en}`)}"><svg viewBox="0 0 14 14" aria-hidden="true"><path d="m5 2 5 5-5 5"/></svg></a>
      </nav>
    </article>
  </main>

  ${footer}
  <script type="application/json" id="page-titles">${titlesJson}</script>
  <script src="../assets/piece.js" defer></script>
</body>
</html>
`;
  };

  // Drop pages of works that are no longer in the catalogue.
  const keep = new Set(data.works.map(pageDir));
  for (const d of await readdir(SITE)) {
    if (/^\d{3}-[a-z0-9-]+$/.test(d) && !keep.has(d)) await rm(path.join(SITE, d), { recursive: true });
  }
  for (const [i, w] of data.works.entries()) {
    await mkdir(path.join(SITE, pageDir(w)), { recursive: true });
    await writeFile(path.join(SITE, pageDir(w), 'index.html'), page(w, i));
  }

  const urls = [ORIGIN, ...data.works.map((w) => `${ORIGIN}${pageDir(w)}/`)];
  await writeFile(
    path.join(SITE, 'sitemap.xml'),
    `<?xml version="1.0" encoding="UTF-8"?>
<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">
${urls.map((u) => `  <url><loc>${u}</loc><lastmod>${data.published}</lastmod></url>`).join('\n')}
</urlset>
`,
  );
  console.log(`html: ${data.works.length} work pages, sitemap.xml (${urls.length} URLs)`);
}
