#!/usr/bin/env node
/**
 * Keep the ports in step with GALLERY, which is the source of truth for every
 * work's shaders, parameters and references.
 *
 *   node tools/gallery-sync.mjs           write src/art/gen/<id>-<slug>.h for every work
 *   node tools/gallery-sync.mjs --check   write nothing; exit 1 if any header is stale,
 *                                         or a port's version differs from the gallery's
 *   node tools/gallery-sync.mjs 005 042   only these works
 *   --gallery <dir>                       GALLERY checkout (default ../gallery)
 *
 * Each generated header holds, as the gallery has them:
 *   - every top-level GLSL string of the work's modules (artwork.ts and its
 *     helpers), under its TypeScript name, with `${...}` already resolved
 *   - PARAMS[] (meta.params: keys, types, defaults)
 *   - REFS[]   (meta.references: seed + overrides, in the gallery's order)
 *   - GALLERY_VERSION (meta.version); --check compares it with the port's
 *     `#define PORTED_FROM "x.y.z"`, the gallery version the C code follows
 *
 * A port includes its header instead of pasting. Shaders the port does not
 * use cost nothing; a name the port uses that the gallery no longer has is a
 * compile error, which is the point.
 *
 * The strings are evaluated by loading the gallery's own modules through its
 * Vite with a transform that exports their top-level constants, so the text
 * is exactly what the browser compiles.
 */
import { readFile, readdir, writeFile, mkdir } from 'node:fs/promises';
import { createRequire } from 'node:module';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const argv = process.argv.slice(2);
const flag = (name, fallback) => {
  const i = argv.indexOf(name);
  return i >= 0 && argv[i + 1] ? argv[i + 1] : fallback;
};
const gallery = path.resolve(root, flag('--gallery', '../gallery'));
const check = argv.includes('--check');
const only = argv.filter((a) => /^\d{3}$/.test(a));
const GEN = path.join(root, 'src/art/gen');

const galleryRequire = createRequire(path.join(gallery, 'package.json'));
const vite = await import(pathToFileURL(galleryRequire.resolve('vite')).href);

const EXPORT = '__ssConstants';
const ART_DIR = path.join(gallery, 'src/artworks') + path.sep;

/** Names of top-level `const` declarations whose initializer may be a string. */
function stringConstants(code, file) {
  const { program } = vite.parseSync(file, code);
  const stringy = (e) =>
    e &&
    (e.type === 'TemplateLiteral' ||
      (e.type === 'Literal' && typeof e.value === 'string') ||
      (e.type === 'BinaryExpression' && e.operator === '+') ||
      e.type === 'CallExpression' ||
      e.type === 'TSAsExpression' ||
      e.type === 'ParenthesizedExpression');
  const names = [];
  for (let st of program.body) {
    if (st.type === 'ExportNamedDeclaration' && st.declaration) st = st.declaration;
    if (st.type !== 'VariableDeclaration' || st.kind !== 'const') continue;
    for (const d of st.declarations) if (d.id.type === 'Identifier' && stringy(d.init)) names.push(d.id.name);
  }
  return names;
}

const server = await vite.createServer({
  root: gallery,
  configFile: path.join(gallery, 'vite.config.ts'),
  server: { middlewareMode: true },
  logLevel: 'error',
  plugins: [
    {
      name: 'export-string-constants',
      enforce: 'pre',
      transform(code, id) {
        const file = id.split('?')[0];
        if (!file.startsWith(ART_DIR) || !file.endsWith('.ts')) return null;
        const names = stringConstants(code, file);
        return { code: `${code}\nexport const ${EXPORT} = { ${names.join(', ')} };\n`, map: null };
      },
    },
  ],
});

const { artworks } = await server.ssrLoadModule('/src/artworks/registry.ts');
const GLSL = /\b(void\s+main|uniform\s|precision\s+(high|medium|low)p|#version|gl_FragColor|gl_Position)\b/;

/* ── C output ── */
function cString(s, indent = '    ') {
  // ASCII only: the screensaver strips anything else from shader sources anyway.
  const ascii = s.replace(/[^\x00-\x7f]/g, '');
  const lines = ascii.split('\n');
  const out = lines.map((line, i) => {
    const body = line.replace(/\\/g, '\\\\').replace(/"/g, '\\"').replace(/\t/g, '\\t').replace(/\?\?/g, '?\\?');
    return `${indent}"${body}${i < lines.length - 1 ? '\\n' : ''}"`;
  });
  return out.join('\n');
}

function refString(params) {
  return Object.entries(params ?? {})
    .map(([k, v]) => {
      const s = String(v);
      if (/[\s,=]/.test(s)) throw new Error(`reference value "${s}" for ${k} cannot be written as key=value`);
      return `${k}=${s}`;
    })
    .join(' ');
}

function paramDef(p) {
  const v = p.default;
  if (typeof v === 'boolean') return `{"${p.key}", P_BOOL, ${v ? 1 : 0}}`;
  if (typeof v === 'number') return `{"${p.key}", P_NUM, ${String(v)}}`;
  if (typeof v === 'string') return `{"${p.key}", P_STR, 0, "${v.replace(/"/g, '\\"')}"}`;
  throw new Error(`param ${p.key}: unsupported default ${JSON.stringify(v)}`);
}

async function header(meta, dir) {
  const files = (await readdir(dir)).filter((f) => f.endsWith('.ts') && f !== 'meta.ts').sort((a, b) =>
    a === 'artwork.ts' ? -1 : b === 'artwork.ts' ? 1 : a.localeCompare(b),
  );
  const shaders = [];
  const seen = new Map();
  for (const f of files) {
    const mod = await server.ssrLoadModule(path.join(dir, f));
    for (const [name, value] of Object.entries(mod[EXPORT] ?? {})) {
      if (typeof value !== 'string' || !GLSL.test(value)) continue;
      const prior = seen.get(name);
      if (prior !== undefined) {
        if (prior === value) continue;
        throw new Error(`${meta.id}: two different shaders named ${name} (${f})`);
      }
      seen.set(name, value);
      shaders.push({ name, value, file: f });
    }
  }

  const slug = `${meta.id}-${meta.slug}`;
  const guard = `SS_GEN_${meta.id}_H`;
  const parts = [
    `/* Generated by tools/gallery-sync.mjs from gallery/src/artworks/${slug}. Do not edit. */`,
    `#ifndef ${guard}`,
    `#define ${guard}`,
    '',
    `#define GALLERY_VERSION "${meta.version}"`,
    '',
  ];
  for (const s of shaders) {
    parts.push(`/* ${s.file} */`, `static const char ${s.name}[] =`, `${cString(s.value)};`, '');
  }
  parts.push('static const ParamDef PARAMS[] = {');
  for (const p of meta.params) parts.push(`    ${paramDef(p)},`);
  parts.push('};', '', 'static const RefDef REFS[] = {');
  for (const r of meta.references) parts.push(`    {${r.seed}, "${refString(r.params)}"}, /* ${r.id} */`);
  parts.push('};', '');
  // Keep unused shaders from warning in ports that do not need them.
  if (shaders.length) {
    parts.push(
      `static inline void ss_gen_${meta.id}_unused(void) { (void)${shaders.map((s) => s.name).join('; (void)')}; }`,
      '',
    );
  }
  parts.push(`#endif`, '');
  return { text: parts.join('\n'), shaders: shaders.length };
}

/* ── run ── */
await mkdir(GEN, { recursive: true });
const ports = await readdir(path.join(root, 'src/art'));
let stale = 0;
let written = 0;
for (const { meta } of artworks) {
  if (only.length && !only.includes(meta.id)) continue;
  const slug = `${meta.id}-${meta.slug}`;
  const port = ports.find((f) => f.startsWith(`${meta.id}-`) && f.endsWith('.c'));
  if (!port) {
    console.log(`  ${meta.id}  no port yet`);
    continue;
  }
  const { text, shaders } = await header(meta, path.join(gallery, 'src/artworks', slug));
  const out = path.join(GEN, port.replace(/\.c$/, '.h'));
  let old = null;
  try {
    old = await readFile(out, 'utf8');
  } catch {}
  const src = await readFile(path.join(root, 'src/art', port), 'utf8');
  const ported = /^#define PORTED_FROM "([^"]+)"/m.exec(src)?.[1];
  const notes = [];
  if (!src.includes(`#include "gen/${port.replace(/\.c$/, '.h')}"`)) notes.push('port does not include its header');
  if (!ported) notes.push('port has no PORTED_FROM');
  else if (ported !== meta.version) notes.push(`port follows v${ported}, gallery is v${meta.version}: update the port, then PORTED_FROM`);
  if (old !== text) notes.push(old === null ? 'header missing' : 'header stale');
  if (check) {
    if (notes.length) stale++;
  } else if (old !== text) {
    await writeFile(out, text);
    written++;
  }
  console.log(`  ${meta.id}  ${shaders} shader${shaders === 1 ? '' : 's'}${notes.length ? '  — ' + notes.join('; ') : ''}`);
}
await server.close();
if (check) {
  console.log(stale ? `${stale} work(s) out of step with the gallery` : 'all ports in step with the gallery');
  process.exit(stale ? 1 : 0);
}
console.log(`${written} header(s) written`);
