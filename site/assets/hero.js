/* Hero: 005 Interference, live.
 *
 * The fragment shader is the gallery's, as pasted verbatim into
 * src/art/005-interference.c (plus one uFade multiply at the end); the RNG (sfc32 via ss_hash32), the OKLab
 * palette ramp and the source motion follow src/core/ss.c and the port line
 * for line, so each variation is the picture the screensaver draws.
 * Variations change the way the screensaver does: through black.
 */
(function () {
  'use strict';

  var canvas = document.querySelector('[data-hero]');
  if (!canvas) return;
  var gl = canvas.getContext('webgl2', { antialias: false, alpha: false, preserveDrawingBuffer: false, powerPreference: 'high-performance' });
  if (!gl) return; // the CSS background (a screensaver frame of 005) stays

  var FRAGMENT = [
    '#version 300 es',
    'precision highp float;',
    'precision highp int;',
    'uniform vec2 uResolution;',
    'uniform int uCount;',
    'uniform vec2 uPos[12];',
    'uniform float uK[12];',
    'uniform float uPhase[12];',
    'uniform float uFalloff;',
    'uniform float uGain;',
    'uniform int uMode;',
    'uniform float uBands;',
    'uniform int uSamples;',
    'uniform float uDark;',
    'uniform float uFrame;',
    'uniform vec3 uBackground;',
    'uniform sampler2D uLut;',
    'uniform float uFade;',
    'out vec4 o;',
    'float hash(vec2 p) {',
    '  vec3 q = fract(vec3(p.xyx) * 0.1031);',
    '  q += dot(q, q.yzx + 33.33);',
    '  return fract((q.x + q.y) * q.z);',
    '}',
    'float sampleField(vec2 p) {',
    '  vec2 s = vec2(0.0);',
    '  vec2 slope = vec2(0.0);',
    '  float total = 0.0;',
    '  float product = 1.0;',
    '  for (int i = 0; i < 12; i++) {',
    '    if (i >= uCount) break;',
    '    vec2 d = p - uPos[i];',
    '    float r = length(d);',
    '    float amplitude = 1.0 + uFalloff * (inversesqrt(1.0 + 6.0 * r) - 1.0);',
    '    float theta = uK[i] * r + uPhase[i];',
    '    vec2 phasor = vec2(cos(theta), sin(theta));',
    '    s += amplitude * phasor;',
    '    slope -= amplitude * phasor.y * uK[i] * d / max(r, 1e-4);',
    '    total += amplitude;',
    '    float edge = 0.25 * uK[i] * (2.0 / uResolution.y) + 0.02;',
    '    product *= smoothstep(-edge, edge, cos(theta));',
    '  }',
    '  float n = max(total, 1e-4);',
    '  if (uMode == 0) {',
    '    float u = clamp(1.6 * uGain * s.x / n, -1.0, 1.0);',
    '    return smoothstep(0.0, 1.0, 0.5 + 0.5 * u);',
    '  }',
    '  if (uMode == 1) {',
    '    float v = dot(s, s) / (n * n);',
    '    return clamp(pow(v, 0.8) * uGain, 0.0, 1.0);',
    '  }',
    '  if (uMode == 2) {',
    '    float h = uBands * s.x / n;',
    '    float perPixel = uBands * length(slope) / n * (2.0 / uResolution.y);',
    '    float distance = abs(fract(h + 0.5) - 0.5) / max(perPixel, 1e-5);',
    '    float line = 1.0 - smoothstep(0.35, 1.35, distance);',
    '    float glow = 0.3 + 0.7 * clamp(length(s) / n * 1.2, 0.0, 1.0);',
    '    return clamp(line * glow * uGain, 0.0, 1.0);',
    '  }',
    '  return clamp(pow(product, 1.0 / float(max(1, uCount / 2))) * uGain, 0.0, 1.0);',
    '}',
    'void main() {',
    '  float v = 0.0;',
    '  int n = uSamples;',
    '  float inv = 1.0 / float(n);',
    '  for (int j = 0; j < 3; j++) {',
    '    if (j >= n) break;',
    '    for (int i = 0; i < 3; i++) {',
    '      if (i >= n) break;',
    '      vec2 offset = (vec2(float(i), float(j)) + 0.5) * inv - 0.5;',
    '      offset = vec2(offset.x + 0.25 * offset.y, offset.y - 0.25 * offset.x);',
    '      vec2 p = (gl_FragCoord.xy + offset - 0.5 * uResolution) * (2.0 / uResolution.y);',
    '      v += sampleField(p);',
    '    }',
    '  }',
    '  v *= inv * inv;',
    '  vec3 ink = texture(uLut, vec2(mix(0.02, 0.98, v), 0.5)).rgb;',
    '  vec3 c = mix(uBackground, ink, smoothstep(0.0, 0.22, v));',
    '  vec2 d = gl_FragCoord.xy / uResolution - 0.5;',
    '  c *= 1.0 - mix(0.08, 0.3, uDark) * smoothstep(0.2, 0.95, dot(d, d) * 2.0);',
    '  c += (hash(gl_FragCoord.xy + mod(uFrame, 61.0) * 17.0) - 0.5) / 255.0;',
    // The screensaver's present pass fades to black between variations.
    '  o = vec4(c * uFade, 1.0);',
    '}'
  ].join('\n');

  var VERTEX = '#version 300 es\nin vec2 aPos;\nvoid main() { gl_Position = vec4(aPos, 0.0, 1.0); }';

  var PALETTES = {
    silver: { bg: '#070708', stops: ['#4a4c50', '#9a9ca1', '#dcdde0', '#ffffff'], dark: 1 },
    gilt: { bg: '#0a0805', stops: ['#5c3b12', '#b07a2c', '#ecc671', '#fff5d6'], dark: 1 }
  };

  var DEFAULTS = {
    sources: 5, arrangement: 'ring', spread: 3, wavelength: 0.12, detune: 0, phase: 0,
    falloff: 0.25, render: 'lines', bands: 4, amplitude: 1, palette: 'silver', flow: 0.1, drift: 0.5
  };

  // References of 005, in the screensaver's order (REFS[] in the port).
  var VARIATIONS = [
    { seed: 427018, frame: 700, name: { ko: '기요셰', en: 'Guilloché' }, params: {} },
    { seed: 180301, frame: 600, name: { ko: '준결정', en: 'Quasicrystal' },
      params: { sources: 7, wavelength: 0.1, render: 'intensity', bands: 3, palette: 'gilt', flow: 0.25 } },
    { seed: 555555, frame: 500, name: { ko: '다섯, 은빛으로', en: 'Five, in Silver' },
      params: { wavelength: 0.085, render: 'intensity', bands: 3, flow: 0.25 } }
  ];

  /* ── ss_hash32 / sfc32 (src/core/ss.c) ── */
  function hash32(x) {
    x >>>= 0;
    x = Math.imul(x ^ (x >>> 16), 0x85ebca6b) >>> 0;
    x = Math.imul(x ^ (x >>> 13), 0xc2b2ae35) >>> 0;
    return (x ^ (x >>> 16)) >>> 0;
  }

  function createRng(seed) {
    var a = hash32((seed ^ 0x9e3779b9) >>> 0);
    var b = hash32((a ^ 0x243f6a88) >>> 0);
    var c = hash32((b ^ 0xb7e15162) >>> 0);
    var d = 1;
    function next() {
      var t = (a + b + d) >>> 0;
      d = (d + 1) >>> 0;
      a = (b ^ (b >>> 9)) >>> 0;
      b = (c + (c << 3)) >>> 0;
      c = ((c << 21) | (c >>> 11)) >>> 0;
      c = (c + t) >>> 0;
      return t / 4294967296;
    }
    for (var i = 0; i < 12; i++) next();
    return next;
  }

  /* ── OKLab ramp (ss_sample_ramp) ── */
  function hex(h) {
    var n = parseInt(h.slice(1), 16);
    return [((n >> 16) & 255) / 255, ((n >> 8) & 255) / 255, (n & 255) / 255];
  }
  function toLinear(c) { return c <= 0.04045 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4); }
  function toSrgb(c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * Math.pow(c, 1 / 2.4) - 0.055; }
  function clamp01(x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
  function toOklab(rgb) {
    var r = toLinear(rgb[0]), g = toLinear(rgb[1]), b = toLinear(rgb[2]);
    var l = Math.cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    var m = Math.cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    var s = Math.cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    return [
      0.2104542553 * l + 0.793617785 * m - 0.0040720468 * s,
      1.9779984951 * l - 2.428592205 * m + 0.4505937099 * s,
      0.0259040371 * l + 0.7827717662 * m - 0.808675766 * s
    ];
  }
  function fromOklab(L) {
    var l = L[0] + 0.3963377774 * L[1] + 0.2158037573 * L[2];
    var m = L[0] - 0.1055613458 * L[1] - 0.0638541728 * L[2];
    var s = L[0] - 0.0894841775 * L[1] - 1.291485548 * L[2];
    l = l * l * l; m = m * m * m; s = s * s * s;
    return [
      clamp01(toSrgb(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s)),
      clamp01(toSrgb(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s)),
      clamp01(toSrgb(-0.0041960863 * l - 0.7034186147 * m + 1.707614701 * s))
    ];
  }
  function rampData(stops) {
    var out = new Uint8Array(256 * 4);
    var n = stops.length;
    for (var i = 0; i < 256; i++) {
      var x = (i / 255) * (n - 1);
      var k = Math.min(Math.floor(x), n - 2);
      var f = x - k;
      var a = toOklab(hex(stops[k])), b = toOklab(hex(stops[k + 1]));
      var c = fromOklab([a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f, a[2] + (b[2] - a[2]) * f]);
      out[i * 4] = Math.floor(c[0] * 255 + 0.5);
      out[i * 4 + 1] = Math.floor(c[1] * 255 + 0.5);
      out[i * 4 + 2] = Math.floor(c[2] * 255 + 0.5);
      out[i * 4 + 3] = 255;
    }
    return out;
  }

  /* ── GL setup ── */
  function shader(type, src) {
    var s = gl.createShader(type);
    gl.shaderSource(s, src);
    gl.compileShader(s);
    if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(s));
    return s;
  }
  var prog;
  try {
    prog = gl.createProgram();
    gl.attachShader(prog, shader(gl.VERTEX_SHADER, VERTEX));
    gl.attachShader(prog, shader(gl.FRAGMENT_SHADER, FRAGMENT));
    gl.bindAttribLocation(prog, 0, 'aPos');
    gl.linkProgram(prog);
    if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(prog));
  } catch (e) {
    return;
  }
  gl.useProgram(prog);
  var vao = gl.createVertexArray();
  gl.bindVertexArray(vao);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);
  gl.enableVertexAttribArray(0);
  gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);

  var U = {};
  ['uResolution', 'uCount', 'uPos[0]', 'uK[0]', 'uPhase[0]', 'uFalloff', 'uGain', 'uMode', 'uBands',
    'uSamples', 'uDark', 'uFrame', 'uBackground', 'uLut', 'uFade'].forEach(function (n) {
    U[n] = gl.getUniformLocation(prog, n);
  });

  var luts = {};
  function lut(name) {
    if (luts[name]) return luts[name];
    var t = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, t);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, 256, 1, 0, gl.RGBA, gl.UNSIGNED_BYTE, rampData(PALETTES[name].stops));
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    return (luts[name] = t);
  }

  /* ── one variation ── */
  var TAU = Math.PI * 2;
  var MODES = ['field', 'intensity', 'lines', 'moire'];

  function prepare(v) {
    var p = {};
    for (var k in DEFAULTS) p[k] = k in v.params ? v.params[k] : DEFAULTS[k];
    var next = createRng(v.seed);
    var seeds = [];
    for (var i = 0; i < 12; i++) {
      var a = next(), b = next(), c = next(), d = next();
      seeds.push({ a: a, b: b, c: c, d: d, tone: -1 + 2 * next() });
    }
    var pal = PALETTES[p.palette];
    return {
      v: v, p: p, seeds: seeds, lut: lut(p.palette), bg: hex(pal.bg), dark: pal.dark,
      mode: MODES.indexOf(p.render), count: Math.max(1, Math.min(12, Math.floor(p.sources + 0.5))),
      pos: new Float32Array(24), k: new Float32Array(12), phase: new Float32Array(12)
    };
  }

  function sourcesAt(s, t) {
    var p = s.p, n = s.count;
    var k0 = TAU / p.wavelength;
    var tilt = s.seeds[0].a * TAU;
    for (var i = 0; i < n; i++) {
      var sd = s.seeds[i], x, y;
      if (p.arrangement === 'ring') {
        var turn = tilt + p.drift * 0.035 * t;
        var radius = p.spread * (1 + 0.12 * p.drift * Math.sin(0.11 * t + s.seeds[1].b * TAU));
        var angle = turn + (i / n) * TAU;
        x = radius * Math.cos(angle);
        y = radius * Math.sin(angle);
      } else if (p.arrangement === 'line') {
        var turn2 = tilt + p.drift * 0.02 * t;
        var u = n > 1 ? (i / (n - 1) - 0.5) * 2 * p.spread : 0;
        x = u * Math.cos(turn2);
        y = u * Math.sin(turn2);
      } else {
        x = (sd.a * 2 - 1) * p.spread * 1.4 + p.drift * 0.45 * p.spread * Math.sin((0.05 + 0.09 * sd.c) * t + sd.c * TAU);
        y = (sd.b * 2 - 1) * p.spread + p.drift * 0.45 * p.spread * Math.sin((0.05 + 0.09 * sd.d) * t + sd.d * TAU);
      }
      s.pos[i * 2] = x;
      s.pos[i * 2 + 1] = y;
      var kk = k0 / (1 + p.detune * sd.tone);
      s.k[i] = kk;
      var omega = TAU * p.flow * (kk / k0);
      var ph = (i * p.phase * Math.PI) / 180 - omega * t;
      s.phase[i] = ((ph % TAU) + TAU) % TAU;
    }
  }

  /* ── sizing and adaptive quality ── */
  var reduce = window.matchMedia('(prefers-reduced-motion: reduce)').matches;
  var scale = Math.min(window.devicePixelRatio || 1, 2);
  var samples = scale >= 1.5 ? 1 : 2;
  function resize() {
    var w = Math.max(1, Math.round(canvas.clientWidth * scale));
    var h = Math.max(1, Math.round(canvas.clientHeight * scale));
    if (canvas.width !== w || canvas.height !== h) {
      canvas.width = w;
      canvas.height = h;
    }
  }

  function draw(s, t, frame, fade) {
    resize();
    sourcesAt(s, t);
    gl.viewport(0, 0, canvas.width, canvas.height);
    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, s.lut);
    gl.uniform2f(U.uResolution, canvas.width, canvas.height);
    gl.uniform1i(U.uCount, s.count);
    gl.uniform2fv(U['uPos[0]'], s.pos);
    gl.uniform1fv(U['uK[0]'], s.k);
    gl.uniform1fv(U['uPhase[0]'], s.phase);
    gl.uniform1f(U.uFalloff, s.p.falloff);
    gl.uniform1f(U.uGain, s.p.amplitude);
    gl.uniform1i(U.uMode, s.mode);
    gl.uniform1f(U.uBands, s.p.bands);
    gl.uniform1i(U.uSamples, samples);
    gl.uniform1f(U.uDark, s.dark);
    gl.uniform1f(U.uFrame, frame);
    gl.uniform3fv(U.uBackground, s.bg);
    gl.uniform1i(U.uLut, 0);
    gl.uniform1f(U.uFade, fade);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
  }

  /* ── wall label ── */
  var label = document.querySelector('[data-hero-var]');
  function setLabel(v) {
    if (!label) return;
    label.style.opacity = '0';
    setTimeout(function () {
      label.innerHTML = '<span lang="ko">' + v.name.ko + '</span><span lang="en">' + v.name.en + '</span>';
      label.style.opacity = '1';
    }, 500);
  }

  /* ── run ── */
  var HOLD = 32; // seconds a variation stays
  var FADE = 1.6; // seconds into black, and out again
  var index = 0;
  var state = prepare(VARIATIONS[0]);
  var age = 0; // seconds into the current variation; only advances while drawn
  var frame = 0;
  var visible = true;
  var raf = 0;
  var slow = 0;
  var last = 0;

  function tick(now) {
    raf = 0;
    if (!visible || document.hidden) return;
    var dt = last ? now - last : 16;
    last = now;
    age += Math.min(dt, 50) / 1000;
    if (age > HOLD) {
      index = (index + 1) % VARIATIONS.length;
      state = prepare(VARIATIONS[index]);
      age = 0;
      setLabel(state.v);
    }
    var fade = Math.max(0, Math.min(1, age / FADE, (HOLD - age) / FADE));
    fade = fade * fade * (3 - 2 * fade);
    draw(state, state.v.frame / 60 + age, frame++, fade);

    // Step resolution down if the GPU cannot keep up, as the screensaver's auto quality does.
    if (dt > 26) slow++;
    else slow = Math.max(0, slow - 1);
    if (slow > 45 && scale > 0.6) {
      scale *= 0.8;
      samples = 1;
      slow = 0;
    }
    raf = requestAnimationFrame(tick);
  }

  function start() {
    if (!raf && visible && !document.hidden) {
      last = 0;
      raf = requestAnimationFrame(tick);
    }
  }

  if (reduce) {
    draw(state, state.v.frame / 60, 0, 1);
    canvas.classList.add('is-on');
    window.addEventListener('resize', function () { draw(state, state.v.frame / 60, 0, 1); });
    return;
  }

  // The first variation starts fully lit; the canvas itself fades in over the still frame.
  age = FADE;
  new IntersectionObserver(function (entries) {
    visible = entries[0].isIntersecting;
    if (visible) start();
  }).observe(canvas);
  document.addEventListener('visibilitychange', start);
  canvas.classList.add('is-on');
  start();
})();
