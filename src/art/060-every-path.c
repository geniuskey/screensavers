/*
 * 060 Every Path — port of gallery/src/artworks/060-every-path (v1.0.0).
 * Renderer: a progressive path tracer in a fragment shader (one pass per frame, a running mean
 * in 32-bit float targets, three-way ping-pong), the still life built on the CPU (stilllife.ts),
 * and a present pass that cross-fades the previous exposure and applies the tone curve.
 */
#include "../core/ss.h"

#include <string.h>

#define MAX_PIECES 7
#define MAX_PRIMS 24
#define MAX_MATERIALS (3 + MAX_PIECES)
#define MAX_DEPTH 8
#define OPEN_FRAMES 300
#define FADE_FRAMES 240
/* Passes a render may add while it is only rebuilding after a change of size. */
#define GENTLE 4
/* More completed steps than the live runner can take between two renders: a seek (snapshot). */
#define SEEK_STEPS 8
#define EP_TAU 6.283185307179586

static const char *TRACE_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "\n"
    "const int MAX_PRIMS = 24;\n"
    "const float INF = 1e20;\n"
    "const float TMIN = 0.00001;\n"
    "const float EPS = 0.0002;\n"
    "const float PI = 3.141592653589793;\n"
    "\n"
    "uniform sampler2D uMean;      // mean of the passes so far\n"
    "uniform float uPasses;        // how many that is\n"
    "uniform uint uPass;\n"
    "uniform uint uSeed;\n"
    "uniform vec2 uSize;\n"
    "\n"
    "uniform vec4 uPrimA[MAX_PRIMS];   // x, y, z, kind\n"
    "uniform vec4 uPrimB[MAX_PRIMS];   // r0, r1, h, material\n"
    "uniform vec4 uPrimC[MAX_PRIMS];   // c0 ... c3\n"
    "uniform ivec2 uCount;             // opaque solids, all solids\n"
    "uniform vec3 uAlbedo[10];\n"
    "uniform vec3 uRoomMin;\n"
    "uniform vec3 uRoomMax;\n"
    "uniform vec4 uWindow;             // y0, y1, z0, z1\n"
    "uniform vec4 uLamp;               // cy, cz, hy, hz\n"
    "uniform float uLampX;\n"
    "uniform vec3 uLe;\n"
    "uniform float uIor;\n"
    "uniform vec3 uSigma;\n"
    "uniform vec3 uCamPos;\n"
    "uniform vec3 uCamU;\n"
    "uniform vec3 uCamV;\n"
    "uniform vec3 uCamW;\n"
    "uniform int uMaxDepth;\n"
    "uniform int uNee;\n"
    "uniform float uFurnace;\n"
    "\n"
    "out vec4 o;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "uint gState;\n"
    "float rnd() {\n"
    "  gState = gState * 747796405u + 2891336453u;\n"
    "  uint w = ((gState >> ((gState >> 28u) + 4u)) ^ gState) * 277803737u;\n"
    "  return float(((w >> 22u) ^ w) >> 8u) * (1.0 / 16777216.0);\n"
    "}\n"
    "\n"
    "bool slab(float po, float pd, float lo, float hi, inout float t0, inout float t1) {\n"
    "  if (abs(pd) < 1e-9) return po >= lo && po <= hi;\n"
    "  float a = (lo - po) / pd;\n"
    "  float b = (hi - po) / pd;\n"
    "  t0 = max(t0, min(a, b));\n"
    "  t1 = min(t1, max(a, b));\n"
    "  return true;\n"
    "}\n"
    "\n"
    "bool ellipsoid(vec3 po, vec3 d, float r0, float r1, out float t0, out float t1) {\n"
    "  vec3 s = vec3(1.0 / r0, 1.0 / r1, 1.0 / r0);\n"
    "  vec3 p = po * s;\n"
    "  vec3 q = d * s;\n"
    "  float a = dot(q, q);\n"
    "  float b = dot(p, q);\n"
    "  float c = dot(p, p) - 1.0;\n"
    "  float disc = b * b - a * c;\n"
    "  t0 = INF; t1 = -INF;\n"
    "  if (disc <= 0.0) return false;\n"
    "  float sq = sqrt(disc);\n"
    "  t0 = (-b - sq) / a;\n"
    "  t1 = (-b + sq) / a;\n"
    "  return true;\n"
    "}\n"
    "\n"
    "bool frustum(vec3 po, vec3 d, float r0, float r1, float h, out float t0, out float t1) {\n"
    "  t0 = -INF; t1 = INF;\n"
    "  if (!slab(po.y, d.y, 0.0, h, t0, t1)) return false;\n"
    "  float k = (r1 - r0) / h;\n"
    "  float R = r0 + k * po.y;\n"
    "  float a = d.x * d.x + d.z * d.z - k * k * d.y * d.y;\n"
    "  float b = po.x * d.x + po.z * d.z - k * R * d.y;\n"
    "  float c = po.x * po.x + po.z * po.z - R * R;\n"
    "  if (abs(a) < 1e-9) {\n"
    "    if (abs(b) < 1e-12) {\n"
    "      if (c > 0.0) return false;\n"
    "    } else {\n"
    "      float tl = -c / (2.0 * b);\n"
    "      if (b > 0.0) t1 = min(t1, tl); else t0 = max(t0, tl);\n"
    "    }\n"
    "  } else {\n"
    "    float disc = b * b - a * c;\n"
    "    if (disc < 0.0) {\n"
    "      if (a > 0.0) return false;\n"
    "    } else {\n"
    "      float sq = sqrt(disc);\n"
    "      float q0 = (-b - sq) / a;\n"
    "      float q1 = (-b + sq) / a;\n"
    "      if (a > 0.0) {\n"
    "        t0 = max(t0, q0);\n"
    "        t1 = min(t1, q1);\n"
    "      } else {\n"
    "        float lo = min(q0, q1);\n"
    "        float hi = max(q0, q1);\n"
    "        float end = min(t1, lo);\n"
    "        if (t0 < end) t1 = end; else t0 = max(t0, hi);\n"
    "      }\n"
    "    }\n"
    "  }\n"
    "  return t0 < t1;\n"
    "}\n"
    "\n"
    "bool box(vec3 po, vec3 d, vec4 B, vec4 C, out float t0, out float t1) {\n"
    "  float lx = C.x * po.x + C.y * po.z;\n"
    "  float lz = -C.y * po.x + C.x * po.z;\n"
    "  float ex = C.x * d.x + C.y * d.z;\n"
    "  float ez = -C.y * d.x + C.x * d.z;\n"
    "  t0 = -INF; t1 = INF;\n"
    "  if (!slab(lx, ex, -B.x, B.x, t0, t1)) return false;\n"
    "  if (!slab(po.y, d.y, 0.0, B.z, t0, t1)) return false;\n"
    "  if (!slab(lz, ez, -B.y, B.y, t0, t1)) return false;\n"
    "  return t0 < t1;\n"
    "}\n"
    "\n"
    "bool interval(int i, vec3 ro, vec3 d, out float t0, out float t1) {\n"
    "  vec4 A = uPrimA[i];\n"
    "  vec4 B = uPrimB[i];\n"
    "  vec3 po = ro - A.xyz;\n"
    "  int kind = int(A.w);\n"
    "  if (kind == 0) return ellipsoid(po, d, B.x, B.y, t0, t1);\n"
    "  if (kind == 2) return box(po, d, B, uPrimC[i], t0, t1);\n"
    "  return frustum(po, d, B.x, B.y, B.z, t0, t1);\n"
    "}\n"
    "\n"
    "// First meeting of a ray from outside with an opaque solid. part: 1 for the hollow of a bowl.\n"
    "float enter(int i, vec3 ro, vec3 d, out int part) {\n"
    "  part = 0;\n"
    "  float a0, a1;\n"
    "  if (!interval(i, ro, d, a0, a1)) return INF;\n"
    "  vec4 A = uPrimA[i];\n"
    "  if (int(A.w) != 3) return a0 > TMIN ? a0 : INF;\n"
    "  vec4 B = uPrimB[i];\n"
    "  vec4 C = uPrimC[i];\n"
    "  float b0, b1;\n"
    "  bool inner = frustum(ro - A.xyz - vec3(0.0, C.z, 0.0), d, C.x, C.y, B.z - C.z + C.w, b0, b1);\n"
    "  float t = INF;\n"
    "  if (a0 > TMIN && !(inner && b0 < a0 && a0 < b1)) t = a0;\n"
    "  if (inner && b1 > TMIN && b1 > a0 && b1 < a1 && b1 < t) { t = b1; part = 1; }\n"
    "  return t;\n"
    "}\n"
    "\n"
    "vec3 frustumNormal(vec3 l, float r0, float r1, float h) {\n"
    "  float k = (r1 - r0) / h;\n"
    "  float rr = length(l.xz);\n"
    "  float side = abs(rr - (r0 + k * l.y));\n"
    "  float bottom = abs(l.y);\n"
    "  float top = abs(l.y - h);\n"
    "  if (bottom < side && bottom <= top) return vec3(0.0, -1.0, 0.0);\n"
    "  if (top < side) return vec3(0.0, 1.0, 0.0);\n"
    "  float inv = 1.0 / max(rr, 1e-12);\n"
    "  float len = inversesqrt(1.0 + k * k);\n"
    "  return vec3(l.x * inv * len, -k * len, l.z * inv * len);\n"
    "}\n"
    "\n"
    "vec3 normalAt(int i, int part, vec3 p) {\n"
    "  vec4 A = uPrimA[i];\n"
    "  vec4 B = uPrimB[i];\n"
    "  vec4 C = uPrimC[i];\n"
    "  vec3 l = p - A.xyz;\n"
    "  int kind = int(A.w);\n"
    "  if (kind == 0) {\n"
    "    return normalize(l * vec3(1.0 / (B.x * B.x), 1.0 / (B.y * B.y), 1.0 / (B.x * B.x)));\n"
    "  }\n"
    "  if (kind == 2) {\n"
    "    float bx = C.x * l.x + C.y * l.z;\n"
    "    float bz = -C.y * l.x + C.x * l.z;\n"
    "    float ex = abs(abs(bx) - B.x);\n"
    "    float ez = abs(abs(bz) - B.y);\n"
    "    float eb = abs(l.y);\n"
    "    float et = abs(l.y - B.z);\n"
    "    vec3 n = vec3(0.0);\n"
    "    if (ex <= ez && ex <= eb && ex <= et) n.x = bx > 0.0 ? 1.0 : -1.0;\n"
    "    else if (ez <= eb && ez <= et) n.z = bz > 0.0 ? 1.0 : -1.0;\n"
    "    else n.y = et < eb ? 1.0 : -1.0;\n"
    "    return vec3(C.x * n.x - C.y * n.z, n.y, C.y * n.x + C.x * n.z);\n"
    "  }\n"
    "  if (part == 1) return -frustumNormal(l - vec3(0.0, C.z, 0.0), C.x, C.y, B.z - C.z + C.w);\n"
    "  return frustumNormal(l, B.x, B.y, B.z);\n"
    "}\n"
    "\n"
    "// What a ray meets. kind: 0 nothing, 1 matte, 2 the lamp, 3 glass.\n"
    "int hKind;\n"
    "float hT;\n"
    "vec3 hN;\n"
    "int hMat;\n"
    "\n"
    "void trace(vec3 ro, vec3 d, bool inside) {\n"
    "  float t0, t1;\n"
    "  if (inside) {\n"
    "    float t = 0.0;\n"
    "    int last = -1;\n"
    "    for (int round = 0; round < 3; round++) {\n"
    "      bool moved = false;\n"
    "      for (int i = uCount.x; i < uCount.y; i++) {\n"
    "        if (i == last) continue;\n"
    "        if (interval(i, ro, d, t0, t1) && t0 < t + TMIN && t1 > t + TMIN) {\n"
    "          t = t1;\n"
    "          last = i;\n"
    "          moved = true;\n"
    "        }\n"
    "      }\n"
    "      if (!moved) break;\n"
    "    }\n"
    "    if (last < 0) { hKind = 0; return; }\n"
    "    hKind = 3;\n"
    "    hT = t;\n"
    "    hN = normalAt(last, 0, ro + t * d);\n"
    "    return;\n"
    "  }\n"
    "\n"
    "  float best = INF;\n"
    "  int index = -1;\n"
    "  int part = 0;\n"
    "  int pt;\n"
    "  for (int i = 0; i < uCount.x; i++) {\n"
    "    float t = enter(i, ro, d, pt);\n"
    "    if (t < best) { best = t; index = i; part = pt; }\n"
    "  }\n"
    "  for (int i = uCount.x; i < uCount.y; i++) {\n"
    "    if (interval(i, ro, d, t0, t1) && t0 > TMIN && t0 < best) { best = t0; index = i; part = 0; }\n"
    "  }\n"
    "  if (index >= 0) {\n"
    "    hKind = index < uCount.x ? 1 : 3;\n"
    "    hT = best;\n"
    "    hN = normalAt(index, part, ro + best * d);\n"
    "    hMat = int(uPrimB[index].w);\n"
    "    return;\n"
    "  }\n"
    "\n"
    "  float tx = d.x > 0.0 ? (uRoomMax.x - ro.x) / d.x : d.x < 0.0 ? (uRoomMin.x - ro.x) / d.x : INF;\n"
    "  float ty = d.y > 0.0 ? (uRoomMax.y - ro.y) / d.y : d.y < 0.0 ? (uRoomMin.y - ro.y) / d.y : INF;\n"
    "  float tz = d.z > 0.0 ? (uRoomMax.z - ro.z) / d.z : d.z < 0.0 ? (uRoomMin.z - ro.z) / d.z : INF;\n"
    "  hKind = 1;\n"
    "  hMat = 0;\n"
    "  if (tx <= ty && tx <= tz) {\n"
    "    hT = tx;\n"
    "    hN = vec3(d.x > 0.0 ? -1.0 : 1.0, 0.0, 0.0);\n"
    "    if (d.x < 0.0) {\n"
    "      float y = ro.y + tx * d.y;\n"
    "      float z = ro.z + tx * d.z;\n"
    "      if (y > uWindow.x && y < uWindow.y && z > uWindow.z && z < uWindow.w) {\n"
    "        float tl = (uLampX - ro.x) / d.x;\n"
    "        float ly = ro.y + tl * d.y - uLamp.x;\n"
    "        float lz = ro.z + tl * d.z - uLamp.y;\n"
    "        if (abs(ly) < uLamp.z && abs(lz) < uLamp.w) { hKind = 2; hT = tl; }\n"
    "        else hKind = 0;\n"
    "      }\n"
    "    }\n"
    "  } else if (ty <= tz) {\n"
    "    hT = ty;\n"
    "    hN = vec3(0.0, d.y > 0.0 ? -1.0 : 1.0, 0.0);\n"
    "    if (d.y < 0.0) hMat = 1;\n"
    "  } else {\n"
    "    hT = tz;\n"
    "    hN = vec3(0.0, 0.0, d.z > 0.0 ? -1.0 : 1.0);\n"
    "  }\n"
    "}\n"
    "\n"
    "bool lampVisible(vec3 ro, vec3 d) {\n"
    "  float tw = (uRoomMin.x - ro.x) / d.x;\n"
    "  float y = ro.y + tw * d.y;\n"
    "  float z = ro.z + tw * d.z;\n"
    "  if (!(y > uWindow.x && y < uWindow.y && z > uWindow.z && z < uWindow.w)) return false;\n"
    "  int pt;\n"
    "  float t0, t1;\n"
    "  for (int i = 0; i < uCount.x; i++) {\n"
    "    if (enter(i, ro, d, pt) < tw) return false;\n"
    "  }\n"
    "  for (int i = uCount.x; i < uCount.y; i++) {\n"
    "    if (interval(i, ro, d, t0, t1) && t0 > TMIN && t0 < tw) return false;\n"
    "  }\n"
    "  return true;\n"
    "}\n"
    "\n"
    "vec3 cosineSample(vec3 n, float u1, float u2) {\n"
    "  float sg = n.z >= 0.0 ? 1.0 : -1.0;\n"
    "  float a = -1.0 / (sg + n.z);\n"
    "  float b = n.x * n.y * a;\n"
    "  float r = sqrt(u1);\n"
    "  float phi = 2.0 * PI * u2;\n"
    "  float x = r * cos(phi);\n"
    "  float y = r * sin(phi);\n"
    "  float z = sqrt(max(0.0, 1.0 - u1));\n"
    "  return vec3(\n"
    "    x * (1.0 + sg * n.x * n.x * a) + y * b + z * n.x,\n"
    "    x * (sg * b) + y * (sg + n.y * n.y * a) + z * n.y,\n"
    "    x * (-sg * n.x) + y * (-n.y) + z * n.z);\n"
    "}\n"
    "\n"
    "float fresnel(float cosi, float eta) {\n"
    "  float sin2t = eta * eta * (1.0 - cosi * cosi);\n"
    "  if (sin2t >= 1.0) return 1.0;\n"
    "  float cost = sqrt(1.0 - sin2t);\n"
    "  float rs = (eta * cosi - cost) / (eta * cosi + cost);\n"
    "  float rp = (eta * cost - cosi) / (eta * cost + cosi);\n"
    "  return 0.5 * (rs * rs + rp * rp);\n"
    "}\n"
    "\n"
    "float powerHeuristic(float a, float b) {\n"
    "  float a2 = a * a;\n"
    "  return a2 / (a2 + b * b);\n"
    "}\n"
    "\n"
    "vec3 radiance(vec3 ro, vec3 d) {\n"
    "  float area = 4.0 * uLamp.z * uLamp.w;\n"
    "  vec3 L = vec3(0.0);\n"
    "  vec3 T = vec3(1.0);\n"
    "  bool specular = true;\n"
    "  bool inside = false;\n"
    "  int depth = 0;\n"
    "  float pdfPrev = 0.0;\n"
    "\n"
    "  for (int event = 0; event < 20; event++) {\n"
    "    trace(ro, d, inside);\n"
    "    if (hKind == 0) break;\n"
    "    float t = hT;\n"
    "\n"
    "    if (hKind == 2) {\n"
    "      float w = 1.0;\n"
    "      if (uNee == 1 && !specular) {\n"
    "        float pl = (t * t) / (area * -d.x);\n"
    "        w = powerHeuristic(pdfPrev, pl);\n"
    "      }\n"
    "      L += T * uLe * w;\n"
    "      break;\n"
    "    }\n"
    "\n"
    "    vec3 p = ro + t * d;\n"
    "    vec3 n = hN;\n"
    "\n"
    "    if (hKind == 3) {\n"
    "      if (inside) {\n"
    "        T *= exp(-uSigma * t);\n"
    "        n = -n;\n"
    "      }\n"
    "      float eta = inside ? uIor : 1.0 / uIor;\n"
    "      float cosi = -dot(d, n);\n"
    "      float fr = fresnel(cosi, eta);\n"
    "      if (rnd() < fr) {\n"
    "        d = d + 2.0 * cosi * n;\n"
    "        ro = p + EPS * n;\n"
    "      } else {\n"
    "        float k = eta * cosi - sqrt(max(0.0, 1.0 - eta * eta * (1.0 - cosi * cosi)));\n"
    "        d = eta * d + k * n;\n"
    "        ro = p - EPS * n;\n"
    "        inside = !inside;\n"
    "      }\n"
    "      d = normalize(d);\n"
    "      specular = true;\n"
    "      continue;\n"
    "    }\n"
    "\n"
    "    vec3 albedo = uAlbedo[hMat];\n"
    "    L += T * uFurnace;\n"
    "    if (depth >= uMaxDepth) break;\n"
    "    ro = p + EPS * n;\n"
    "\n"
    "    if (uNee == 1) {\n"
    "      float u1 = rnd();\n"
    "      float u2 = rnd();\n"
    "      vec3 wl = vec3(uLampX, uLamp.x + (2.0 * u1 - 1.0) * uLamp.z, uLamp.y + (2.0 * u2 - 1.0) * uLamp.w) - ro;\n"
    "      float d2 = dot(wl, wl);\n"
    "      wl *= inversesqrt(d2);\n"
    "      float cosS = dot(n, wl);\n"
    "      float cosL = -wl.x;\n"
    "      if (cosS > 0.0 && cosL > 0.0 && lampVisible(ro, wl)) {\n"
    "        float pl = d2 / (area * cosL);\n"
    "        float pb = cosS / PI;\n"
    "        L += T * albedo * uLe * (powerHeuristic(pl, pb) * cosS / (PI * pl));\n"
    "      }\n"
    "    }\n"
    "\n"
    "    T *= albedo;\n"
    "    depth++;\n"
    "    if (depth >= 2) {\n"
    "      float q = max(T.r, max(T.g, T.b));\n"
    "      float u = rnd();\n"
    "      if (q < 1.0) {\n"
    "        if (u >= q) break;\n"
    "        T /= q;\n"
    "      }\n"
    "    }\n"
    "    float v1 = rnd();\n"
    "    float v2 = rnd();\n"
    "    d = cosineSample(n, v1, v2);\n"
    "    pdfPrev = dot(n, d) / PI;\n"
    "    specular = false;\n"
    "  }\n"
    "  return L;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  ivec2 px = ivec2(gl_FragCoord.xy);\n"
    "  gState = pcg(uint(px.x) + pcg(uint(px.y) + pcg(uPass + pcg(uSeed))));\n"
    "  float jx = rnd();\n"
    "  float jy = rnd();\n"
    "  vec2 uv = (vec2(px) + vec2(jx, jy)) / uSize * 2.0 - 1.0;\n"
    "  vec3 d = normalize(uCamW + uv.x * uCamU + uv.y * uCamV);\n"
    "  vec3 sample_ = radiance(uCamPos, d);\n"
    "  // A sample that is not a finite number counts as black rather than spoiling the mean for good.\n"
    "  if (!(sample_.r >= 0.0 && sample_.r < 1e6 && sample_.g >= 0.0 && sample_.g < 1e6 && sample_.b >= 0.0 && sample_.b < 1e6)) sample_ = vec3(0.0);\n"
    "  vec3 mean = uPasses > 0.0 ? texelFetch(uMean, px, 0).rgb : vec3(0.0);\n"
    "  o = vec4(mean + (sample_ - mean) / (uPasses + 1.0), 1.0);\n"
    "}\n";

static const char *PRESENT_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "\n"
    "uniform sampler2D uNow;\n"
    "uniform sampler2D uBefore;\n"
    "uniform vec2 uSize;          // of the two textures\n"
    "uniform vec2 uResolution;    // of the drawing buffer\n"
    "uniform float uFade;         // weight of uNow\n"
    "uniform vec2 uSoft;          // radius of the softening, in texels: now, before\n"
    "uniform vec4 uDrift;         // offset (xy) and scale of the slow drift of the frame\n"
    "uniform float uExposure;\n"
    "out vec4 o;\n"
    "\n"
    "vec3 fetch(sampler2D tex, ivec2 c) {\n"
    "  return texelFetch(tex, clamp(c, ivec2(0), ivec2(uSize) - 1), 0).rgb;\n"
    "}\n"
    "vec3 bilinear(sampler2D tex, vec2 p) {\n"
    "  vec2 q = p - 0.5;\n"
    "  vec2 i = floor(q);\n"
    "  vec2 w = q - i;\n"
    "  ivec2 c = ivec2(i);\n"
    "  return mix(mix(fetch(tex, c), fetch(tex, c + ivec2(1, 0)), w.x),\n"
    "             mix(fetch(tex, c + ivec2(0, 1)), fetch(tex, c + ivec2(1, 1)), w.x), w.y);\n"
    "}\n"
    "// While an exposure is young its grains are spread over their neighbours.\n"
    "vec3 read(sampler2D tex, vec2 p, float soft) {\n"
    "  vec3 c = bilinear(tex, p);\n"
    "  if (soft <= 0.0) return c;\n"
    "  vec3 s = c * 2.0;\n"
    "  s += bilinear(tex, p + soft * vec2(1.0, 0.35));\n"
    "  s += bilinear(tex, p + soft * vec2(-0.35, 1.0));\n"
    "  s += bilinear(tex, p + soft * vec2(-1.0, -0.35));\n"
    "  s += bilinear(tex, p + soft * vec2(0.35, -1.0));\n"
    "  s += bilinear(tex, p + 1.9 * soft * vec2(0.7, 0.7));\n"
    "  s += bilinear(tex, p + 1.9 * soft * vec2(-0.7, 0.7));\n"
    "  s += bilinear(tex, p + 1.9 * soft * vec2(-0.7, -0.7));\n"
    "  s += bilinear(tex, p + 1.9 * soft * vec2(0.7, -0.7));\n"
    "  return s / 10.0;\n"
    "}\n"
    "float hash(vec2 p) {\n"
    "  vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    "  q += dot(q, q.yzx + 33.33);\n"
    "  return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "vec3 curve(vec3 x) {\n"
    "  // A shoulder that leaves the middle of the scale almost straight and reaches white at 6.\n"
    "  vec3 y = x * (1.0 + x / 36.0) / (1.0 + x);\n"
    "  // sRGB\n"
    "  return mix(12.92 * y, 1.055 * pow(max(y, vec3(1e-6)), vec3(1.0 / 2.4)) - 0.055, step(0.0031308, y));\n"
    "}\n"
    "void main() {\n"
    "  vec2 uv = gl_FragCoord.xy / uResolution;\n"
    "  uv = (uv - 0.5) * uDrift.z + 0.5 + uDrift.xy;\n"
    "  vec2 p = uv * uSize;\n"
    "  vec3 c = read(uNow, p, uSoft.x);\n"
    "  if (uFade < 1.0) c = mix(read(uBefore, p, uSoft.y), c, uFade);\n"
    "  c = curve(max(c, 0.0) * uExposure);\n"
    "  c += (hash(gl_FragCoord.xy + 7.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"estimator", P_STR, 0, "lamp"}, {"bounces", P_NUM, 8},     {"samples", P_NUM, 2048},
    {"dwell", P_NUM, 50},            {"hours", P_NUM, 3},       {"window", P_NUM, 1.4},
    {"albedo", P_NUM, 0.76},         {"pieces", P_NUM, 5},      {"glass", P_BOOL, 1},
    {"ior", P_NUM, 1.5},             {"tone", P_STR, 0, "chalk"}, {"exposure", P_NUM, 1},
    {"filter", P_NUM, 0.6},
};

static const RefDef REFS[] = {
    {271828, ""},
    {271828, "bounces=1"},
    {271828, "estimator=paths"},
    {137036, "window=3 tone=ochre"},
    {173205, "pieces=7 tone=slate"},
    {602214, "tone=rose filter=0"},
};

/* ───────────────────────────── random numbers ────────────────────────────── */

static uint32_t ep_pcg(uint32_t v) {
  uint32_t s = v * 747796405u + 2891336453u;
  uint32_t w = ((s >> ((s >> 28) + 4)) ^ s) * 277803737u;
  return (w >> 22) ^ w;
}

typedef struct { uint32_t s; } PRng;

static double prng_next(PRng *r) {
  uint32_t s = r->s * 747796405u + 2891336453u;
  r->s = s;
  uint32_t w = ((s >> ((s >> 28) + 4)) ^ s) * 277803737u;
  return (double)(((w >> 22) ^ w) >> 8) / 16777216.0;
}

static double pu(PRng *r, double a, double b) { return a + (b - a) * prng_next(r); }

/* ──────────────────────────────── the scene ──────────────────────────────── */

enum { K_ELLIPSOID = 0, K_FRUSTUM = 1, K_BOX = 2, K_BOWL = 3 };

typedef struct {
  int kind;
  double x, y, z, r0, r1, h;
  int mat;
  double c0, c1, c2, c3;
} Prim;

typedef struct {
  Prim prims[MAX_PRIMS + 4];
  int nprims, opaque;
  double albedo[MAX_MATERIALS + 4][3];
  int nalbedo;
  double light_x, light_cy, light_cz, light_hy, light_hz;
  double le[3];
  double ior;
  double sigma[3];
  double cam_pos[3], cam_u[3], cam_v[3], cam_w[3];
} Scene;

static const double ROOM_MIN[3] = {-2, -0.9, -0.55};
static const double ROOM_MAX[3] = {2, 4, 4.3};
#define TABLE_FRONT 0.5
static const double WINDOW_R[4] = {0.5, 2.0, 0.2, 1.8};
#define LAMP_HY 0.75
#define LAMP_HZ 0.8
#define LAMP_RADIANCE 64.0
#define LIFT 0.002
#define CAMERA_Z 3.4
#define VIEW_HEIGHT 1.0
#define VIEW_MIN_WIDTH 1.5
#define VIEW_MAX_WIDTH 2.6

typedef struct {
  const char *id;
  double wall[3], table[3], floor_[3];
  double things[8][3];
  double glass[3];
} Tone;

static const Tone TONES[] = {
    {"chalk", {1, 0.95, 0.87}, {0.62, 0.5, 0.36}, {0.34, 0.28, 0.22},
     {{0.87, 0.85, 0.8}, {0.84, 0.77, 0.63}, {0.62, 0.62, 0.6}, {0.53, 0.59, 0.64},
      {0.76, 0.53, 0.45}, {0.8, 0.65, 0.38}, {0.42, 0.35, 0.29}, {0.8, 0.8, 0.74}},
     {2.2, 0.6, 1.1}},
    {"ochre", {1, 0.93, 0.8}, {0.58, 0.4, 0.25}, {0.28, 0.2, 0.14},
     {{0.88, 0.83, 0.72}, {0.82, 0.66, 0.36}, {0.7, 0.44, 0.27}, {0.55, 0.5, 0.4},
      {0.9, 0.88, 0.82}, {0.46, 0.3, 0.2}, {0.76, 0.7, 0.55}, {0.62, 0.55, 0.3}},
     {1.0, 0.9, 2.4}},
    {"slate", {0.94, 0.965, 1}, {0.52, 0.55, 0.57}, {0.25, 0.26, 0.28},
     {{0.88, 0.89, 0.88}, {0.5, 0.57, 0.66}, {0.66, 0.68, 0.68}, {0.74, 0.45, 0.38},
      {0.82, 0.8, 0.72}, {0.36, 0.4, 0.46}, {0.7, 0.75, 0.78}, {0.58, 0.6, 0.52}},
     {2.4, 1.0, 0.5}},
    {"rose", {1, 0.935, 0.9}, {0.68, 0.52, 0.48}, {0.3, 0.23, 0.22},
     {{0.9, 0.86, 0.82}, {0.82, 0.6, 0.56}, {0.66, 0.6, 0.62}, {0.58, 0.6, 0.48},
      {0.86, 0.76, 0.66}, {0.5, 0.36, 0.36}, {0.74, 0.68, 0.7}, {0.8, 0.52, 0.42}},
     {1.4, 0.8, 1.0}},
};

enum { PK_BOTTLE, PK_FLASK, PK_JAR, PK_TIN, PK_BOWL, PK_CUP, PK_URN, PK_FUNNEL, PK_COUNT };

typedef struct {
  int kind;
  Prim prims[3];
  int nprims;
  double radius, height, x, z;
} Piece;

static Prim mk_prim(int kind, double y, double r0, double r1, double h, double c0, double c1, double c2,
                    double c3) {
  Prim p;
  p.kind = kind;
  p.x = 0;
  p.y = y;
  p.z = 0;
  p.r0 = r0;
  p.r1 = r1;
  p.h = h;
  p.mat = 0;
  p.c0 = c0;
  p.c1 = c1;
  p.c2 = c2;
  p.c3 = c3;
  return p;
}
#define PRIM(kind, y, r0, r1, h) mk_prim(kind, y, r0, r1, h, 1, 0, 0, 0)

static Prim hollow(double r0, double r1, double h, double wall) {
  double k = (r1 - r0) / h;
  double across = wall * sqrt(1 + k * k);
  double floor_ = 1.4 * wall;
  double above = 0.03;
  return mk_prim(K_BOWL, 0, r0, r1, h, fmax(0.004, r0 + k * floor_ - across), r0 + k * (h + above) - across,
                 floor_, above);
}

static void make_piece(Piece *pc, int kind, PRng *rng) {
  pc->kind = kind;
  pc->nprims = 0;
  double radius = 0.1, height = 0.3;
#define ADD(p) (pc->prims[pc->nprims++] = (p))
  if (kind == PK_BOTTLE) {
    radius = pu(rng, 0.075, 0.105);
    double body = pu(rng, 0.2, 0.3);
    double shoulder = pu(rng, 0.05, 0.1);
    double neck = pu(rng, 0.024, 0.034);
    height = body + shoulder + pu(rng, 0.1, 0.2);
    ADD(PRIM(K_FRUSTUM, 0, radius, radius, body));
    ADD(PRIM(K_ELLIPSOID, body, radius, shoulder, 0));
    double top = neck * pu(rng, 1, 1.25);
    ADD(PRIM(K_FRUSTUM, body, neck, top, height - body));
  } else if (kind == PK_FLASK) {
    radius = pu(rng, 0.07, 0.095);
    double body = pu(rng, 0.16, 0.24);
    double cone = pu(rng, 0.1, 0.16);
    double neck = pu(rng, 0.02, 0.03);
    height = body + cone + pu(rng, 0.1, 0.18);
    double base = radius * pu(rng, 0.86, 1);
    ADD(PRIM(K_FRUSTUM, 0, base, radius, body));
    ADD(PRIM(K_FRUSTUM, body, radius, neck, cone));
    ADD(PRIM(K_FRUSTUM, body + cone - 0.01, neck, neck, height - body - cone + 0.01));
  } else if (kind == PK_JAR) {
    radius = pu(rng, 0.085, 0.12);
    double body = pu(rng, 0.15, 0.24);
    double lid = pu(rng, 0.02, 0.045);
    height = body + lid + 0.03;
    ADD(PRIM(K_FRUSTUM, 0, radius, radius, body));
    ADD(PRIM(K_ELLIPSOID, body, radius * 0.97, lid, 0));
    ADD(PRIM(K_ELLIPSOID, body + lid + 0.008, 0.02, 0.02, 0));
  } else if (kind == PK_TIN) {
    double hx = pu(rng, 0.07, 0.1);
    double hz = pu(rng, 0.05, 0.075);
    double yaw = pu(rng, -0.45, 0.45);
    height = pu(rng, 0.16, 0.27);
    radius = hypot(hx, hz);
    ADD(mk_prim(K_BOX, 0, hx, hz, height, cos(yaw), sin(yaw), 0, 0));
    if (prng_next(rng) < 0.6) {
      ADD(PRIM(K_FRUSTUM, height - 0.005, 0.022, 0.022, 0.035));
      height += 0.03;
    }
  } else if (kind == PK_BOWL) {
    double foot = pu(rng, 0.05, 0.065);
    radius = pu(rng, 0.115, 0.15);
    height = pu(rng, 0.075, 0.105);
    ADD(hollow(foot, radius, height, 0.011));
  } else if (kind == PK_CUP) {
    double foot = pu(rng, 0.04, 0.05);
    radius = foot + pu(rng, 0.008, 0.02);
    height = pu(rng, 0.09, 0.12);
    ADD(hollow(foot, radius, height, 0.008));
  } else if (kind == PK_URN) {
    radius = pu(rng, 0.095, 0.12);
    double ry = pu(rng, 0.085, 0.11);
    double centre = 0.02 + ry * 0.92;
    height = centre + ry * 0.75 + 0.07;
    ADD(PRIM(K_FRUSTUM, 0, 0.05, 0.045, 0.03));
    ADD(PRIM(K_ELLIPSOID, centre, radius, ry, 0));
    ADD(PRIM(K_FRUSTUM, centre + ry * 0.75, 0.04, 0.052, 0.07));
  } else {
    radius = pu(rng, 0.06, 0.08);
    double body = pu(rng, 0.12, 0.18);
    double cone = pu(rng, 0.1, 0.16);
    height = body + cone;
    ADD(PRIM(K_FRUSTUM, 0, radius, radius, body));
    ADD(PRIM(K_FRUSTUM, body, radius, 0.014, cone));
  }
#undef ADD
  pc->radius = radius;
  pc->height = height;
  pc->x = 0;
  pc->z = 0;
}

static double ep_mix(double a, double b, double t) { return a + (b - a) * t; }

typedef struct {
  double pieces, ior, albedo, window;
  int glass;
  const char *tone;
} StillLifeParams;

static void build_scene(Scene *sc, uint32_t seed, uint32_t sitting, double hour, double hours, double aspect,
                        const StillLifeParams *params) {
  const Tone *tone = &TONES[0];
  for (int i = 0; i < SS_COUNT(TONES); i++)
    if (strcmp(TONES[i].id, params->tone) == 0) tone = &TONES[i];
  PRng rng = {ep_pcg(ep_pcg(seed) ^ ep_pcg(sitting + 0x51ed27u))};
  double viewW = fmin(VIEW_MAX_WIDTH, fmax(VIEW_MIN_WIDTH, VIEW_HEIGHT * aspect));
  double viewH = viewW / aspect;

  /* Which things. One tall one first; no kind more than twice. */
  int count = (int)fmax(1, fmin(MAX_PIECES, floor(params->pieces + 0.5)));
  int kinds[MAX_PIECES], nk = 0, used[PK_COUNT] = {0};
  if (params->glass) kinds[nk++] = PK_BOTTLE;
  while (nk < count) {
    int kind;
    if (nk == (params->glass ? 1 : 0)) kind = prng_next(&rng) < 0.5 ? PK_BOTTLE : PK_FLASK;
    else kind = (int)floor(prng_next(&rng) * PK_COUNT);
    if (used[kind] >= 2) continue;
    used[kind]++;
    kinds[nk++] = kind;
  }
  Piece pieces[MAX_PIECES];
  for (int i = 0; i < count; i++) make_piece(&pieces[i], kinds[i], &rng);
  Piece *glass = params->glass ? &pieces[0] : NULL;
  if (glass) {
    double r = fmax(0.085, glass->radius);
    glass->radius = r;
    glass->prims[1].r0 = r;
    glass->prims[0].r1 = r;
    glass->prims[0].r0 = r;
    glass->prims[2].r0 = glass->prims[2].r1 = 0.036;
  }

  /* Where. */
  double centreX = pu(&rng, -0.14, 0.14) * viewW * 0.5;
  double spread = fmin(0.62, 0.26 * viewW) * sqrt(count / 5.0);
  int order[MAX_PIECES];
  for (int i = 0; i < count; i++) order[i] = i;
  /* Stable insertion sort with the original comparator. */
  for (int i = 1; i < count; i++) {
    int v = order[i], j = i - 1;
    while (j >= 0) {
      int a = order[j], b = v;
      double cmp = &pieces[a] == glass ? 1 : &pieces[b] == glass ? -1 : pieces[b].height - pieces[a].height;
      if (cmp > 0) {
        order[j + 1] = order[j];
        j--;
      } else {
        break;
      }
    }
    order[j + 1] = v;
  }
  Piece *placed[MAX_PIECES];
  int np = 0;
  for (int oi = 0; oi < count; oi++) {
    Piece *piece = &pieces[order[oi]];
    double prefer = piece == glass ? 0.05 : piece->height > 0.34 ? -0.17 : 0.07;
    double best = INFINITY, bx = centreX, bz = prefer;
    for (int attempt = 0; attempt < 40; attempt++) {
      double x = centreX + (piece == glass ? pu(&rng, 0, 1.25 * spread) : pu(&rng, -spread, spread));
      double z = pu(&rng, -0.36 + piece->radius, 0.3 - piece->radius);
      int free_ = 1;
      double nearest = INFINITY;
      for (int q = 0; q < np; q++) {
        double gap = hypot(x - placed[q]->x, z - placed[q]->z) - piece->radius - placed[q]->radius;
        if (gap < 0.008) free_ = 0;
        if (gap < nearest) nearest = gap;
      }
      if (!free_) continue;
      double dx = (x - centreX) / spread;
      double cost = (piece == glass ? -0.3 * dx : 0.35 * dx * dx) + 9 * (z - prefer) * (z - prefer) +
                    (np ? 2.2 * nearest : 0);
      if (cost < best) {
        best = cost;
        bx = x;
        bz = z;
      }
    }
    if (best == INFINITY) {
      bz = prefer;
      for (int k = 1; k < 400 && best == INFINITY; k++) {
        bx = centreX + (k % 2 ? 1 : -1) * 0.02 * ceil(k / 2.0);
        int ok = 1;
        for (int q = 0; q < np; q++)
          if (!(hypot(bx - placed[q]->x, bz - placed[q]->z) - piece->radius - placed[q]->radius >= 0.008)) ok = 0;
        if (ok) best = 0;
      }
    }
    piece->x = bx;
    piece->z = bz;
    placed[np++] = piece;
  }

  /* Solids and their reflectances. */
  sc->nalbedo = 0;
  for (int c = 0; c < 3; c++) sc->albedo[0][c] = tone->wall[c] * params->albedo;
  for (int c = 0; c < 3; c++) sc->albedo[1][c] = tone->floor_[c];
  for (int c = 0; c < 3; c++) sc->albedo[2][c] = tone->table[c];
  sc->nalbedo = 3;
  sc->nprims = 0;
  sc->prims[sc->nprims++] = mk_prim(K_BOX, ROOM_MIN[1], ROOM_MAX[0], (TABLE_FRONT - ROOM_MIN[2]) / 2,
                                     -ROOM_MIN[1], 1, 0, 0, 0);
  sc->prims[0].z = (ROOM_MIN[2] + TABLE_FRONT) / 2;
  sc->prims[0].mat = 2;
  int colours[8];
  for (int i = 0; i < 8; i++) colours[i] = i;
  for (int i = 7; i > 0; i--) {
    int j = (int)floor(prng_next(&rng) * (i + 1));
    int t = colours[i];
    colours[i] = colours[j];
    colours[j] = t;
  }
  int material = 3;
  for (int i = 0; i < count; i++) {
    Piece *piece = &pieces[i];
    if (piece == glass) continue;
    for (int c = 0; c < 3; c++) sc->albedo[sc->nalbedo][c] = tone->things[colours[(material - 3) % 8]][c];
    sc->nalbedo++;
    for (int q = 0; q < piece->nprims; q++) {
      Prim p = piece->prims[q];
      p.x = piece->x;
      p.y = p.y + LIFT;
      p.z = piece->z;
      p.mat = material;
      sc->prims[sc->nprims++] = p;
    }
    material++;
  }
  sc->opaque = sc->nprims;
  if (glass) {
    for (int q = 0; q < glass->nprims; q++) {
      Prim p = glass->prims[q];
      p.x = glass->x;
      p.y = p.y + LIFT;
      p.z = glass->z;
      p.mat = 0;
      sc->prims[sc->nprims++] = p;
    }
  }

  /* The camera. */
  double camX = pu(&rng, -0.3, 0.3);
  double camY = pu(&rng, 0.5, 0.72);
  double tx = centreX * 0.45 + pu(&rng, -0.04, 0.04);
  double ty = 0.2 + pu(&rng, -0.03, 0.03) + 0.2 * fmax(0, viewH - VIEW_HEIGHT);
  double tz = -0.05;
  double pos[3] = {camX, camY, CAMERA_Z};
  double wx = tx - pos[0], wy = ty - pos[1], wz = tz - pos[2];
  double dist = sqrt(wx * wx + wy * wy + wz * wz);
  wx /= dist;
  wy /= dist;
  wz /= dist;
  double rx = -wz, rz = wx;
  double rl = hypot(rx, rz);
  rx /= rl;
  rz /= rl;
  double ux = -rz * wy, uy = rz * wx - rx * wz, uz = rx * wy;
  double su = viewW / 2 / dist, sv = viewH / 2 / dist;

  /* The lamp. */
  double jitter = pu(&rng, -0.12, 0.12);
  double day = fmin(0.97, fmax(0.03, (hour + 0.5 + jitter) / fmax(1, hours)));
  double wcY = (WINDOW_R[0] + WINDOW_R[1]) / 2, wcZ = (WINDOW_R[2] + WINDOW_R[3]) / 2;
  double aim0 = centreX + ep_mix(-0.55, 0.65, day), aim1 = ep_mix(0.02, 0.5, day), aim2 = -0.1;
  double back = params->window / (aim0 - ROOM_MIN[0]);
  double reach = 2.9;
  double gain = pow((reach + params->window) / (reach + 1.6), 2);
  double warm = pow(day, 1.5);
  sc->le[0] = LAMP_RADIANCE * gain;
  sc->le[1] = LAMP_RADIANCE * gain * ep_mix(0.985, 0.9, warm);
  sc->le[2] = LAMP_RADIANCE * gain * ep_mix(0.96, 0.76, warm);
  sc->light_x = ROOM_MIN[0] - params->window;
  sc->light_cy = wcY + (wcY - aim1) * back;
  sc->light_cz = wcZ + (wcZ - aim2) * back;
  sc->light_hy = LAMP_HY;
  sc->light_hz = LAMP_HZ;
  sc->ior = params->ior;
  for (int c = 0; c < 3; c++) sc->sigma[c] = tone->glass[c];
  for (int c = 0; c < 3; c++) sc->cam_pos[c] = pos[c];
  sc->cam_u[0] = rx * su; sc->cam_u[1] = 0; sc->cam_u[2] = rz * su;
  sc->cam_v[0] = ux * sv; sc->cam_v[1] = uy * sv; sc->cam_v[2] = uz * sv;
  sc->cam_w[0] = wx; sc->cam_w[1] = wy; sc->cam_w[2] = wz;
}

/* ───────────────────────────────── the time ──────────────────────────────── */

typedef struct {
  long epoch, local, passes, before;
} Moment;

static Moment moment_at(long frame, long dwell_frames, long samples) {
  Moment m;
  long g = frame + OPEN_FRAMES;
  m.epoch = g / dwell_frames;
  m.local = g - m.epoch * dwell_frames;
  long full = dwell_frames < samples ? dwell_frames : samples;
  m.passes = m.local + 1 < full ? m.local + 1 : full;
  m.before = full;
  return m;
}

static double fade_weight(double local, long epoch) {
  if (epoch == 0) return 1;
  double t = fmin(1, fmax(0, local / FADE_FRAMES));
  return t * t * (3 - 2 * t);
}

static uint32_t epoch_seed(uint32_t seed, long epoch) {
  return ep_pcg(ep_pcg(seed) + (uint32_t)(epoch + 1) * 0x9e3779b1u);
}

static void trace_size(int pw, int ph, Quality q, int *w, int *h) {
  static const double BUDGET[3] = {260000, 580000, 1000000};
  double scale = fmin(1, sqrt(BUDGET[q] / fmax(1, (double)pw * ph)));
  *w = (int)fmax(8, floor(pw * scale + 0.5));
  *h = (int)fmax(8, floor(ph * scale + 0.5));
}

/* ───────────────────────────────── state ─────────────────────────────────── */

typedef struct {
  long epoch, have;
  int texture;
  int has_scene;
  Scene scene;
  float primA[MAX_PRIMS * 4], primB[MAX_PRIMS * 4], primC[MAX_PRIMS * 4], albedo[MAX_MATERIALS * 3];
} Exposure;

typedef struct {
  const ArtCtx *ctx;
  GLuint trace_prog, present_prog;
  GLuint textures[3], fbos[3];
  int have_targets, width, height;
  Exposure ex[2];
  int now, before; /* indices into ex */
  int scratch;
  long steps, last_rendered;
  int rush;
  GLint ut_mean, ut_passes, ut_pass, ut_seed, ut_size, ut_primA, ut_primB, ut_primC, ut_count, ut_albedo,
      ut_room_min, ut_room_max, ut_window, ut_lamp, ut_lamp_x, ut_le, ut_ior, ut_sigma, ut_cam_pos, ut_cam_u,
      ut_cam_v, ut_cam_w, ut_max_depth, ut_nee, ut_furnace;
  GLint upr_now, upr_before, upr_size, upr_res, upr_fade, upr_soft, upr_drift, upr_exposure;
} State;

static void forget(State *s) {
  s->now = 0;
  s->before = 1;
  s->ex[0].epoch = -1; s->ex[0].have = 0; s->ex[0].texture = 0; s->ex[0].has_scene = 0;
  s->ex[1].epoch = -1; s->ex[1].have = 0; s->ex[1].texture = 1; s->ex[1].has_scene = 0;
  s->scratch = 2;
}

static void release(State *s) {
  if (!s->have_targets) return;
  glDeleteTextures(3, s->textures);
  glDeleteFramebuffers(3, s->fbos);
  s->have_targets = 0;
}

static void allocate(State *s) {
  int w, h;
  trace_size(s->ctx->w, s->ctx->h, s->ctx->quality, &w, &h);
  if (s->have_targets && w == s->width && h == s->height) return;
  release(s);
  s->width = w;
  s->height = h;
  for (int k = 0; k < 3; k++) {
    s->textures[k] = ss_texture(w, h, GL_RGBA32F, GL_RGBA, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);
    s->fbos[k] = ss_fbo(s->textures[k]);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glBindTexture(GL_TEXTURE_2D, 0);
  s->have_targets = 1;
  forget(s);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  s->trace_prog = ss_program(SS_FULLSCREEN_VERTEX, TRACE_FRAGMENT);
  s->present_prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT_FRAGMENT);
#define U(field, prog, name) s->field = glGetUniformLocation(s->prog, name)
  U(ut_mean, trace_prog, "uMean"); U(ut_passes, trace_prog, "uPasses"); U(ut_pass, trace_prog, "uPass");
  U(ut_seed, trace_prog, "uSeed"); U(ut_size, trace_prog, "uSize"); U(ut_primA, trace_prog, "uPrimA[0]");
  U(ut_primB, trace_prog, "uPrimB[0]"); U(ut_primC, trace_prog, "uPrimC[0]"); U(ut_count, trace_prog, "uCount");
  U(ut_albedo, trace_prog, "uAlbedo[0]"); U(ut_room_min, trace_prog, "uRoomMin");
  U(ut_room_max, trace_prog, "uRoomMax"); U(ut_window, trace_prog, "uWindow"); U(ut_lamp, trace_prog, "uLamp");
  U(ut_lamp_x, trace_prog, "uLampX"); U(ut_le, trace_prog, "uLe"); U(ut_ior, trace_prog, "uIor");
  U(ut_sigma, trace_prog, "uSigma"); U(ut_cam_pos, trace_prog, "uCamPos"); U(ut_cam_u, trace_prog, "uCamU");
  U(ut_cam_v, trace_prog, "uCamV"); U(ut_cam_w, trace_prog, "uCamW"); U(ut_max_depth, trace_prog, "uMaxDepth");
  U(ut_nee, trace_prog, "uNee"); U(ut_furnace, trace_prog, "uFurnace");
  U(upr_now, present_prog, "uNow"); U(upr_before, present_prog, "uBefore"); U(upr_size, present_prog, "uSize");
  U(upr_res, present_prog, "uResolution"); U(upr_fade, present_prog, "uFade"); U(upr_soft, present_prog, "uSoft");
  U(upr_drift, present_prog, "uDrift"); U(upr_exposure, present_prog, "uExposure");
#undef U
  /* reset() */
  s->steps = 0;
  s->last_rendered = 0;
  s->rush = 1;
  forget(s);
  allocate(s);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  s->steps++;
}

static long dwell_frames(const State *s) { return (long)floor(P_num(&s->ctx->params, "dwell") * 60 + 0.5); }

static Moment moment(const State *s) {
  return moment_at(s->steps, dwell_frames(s), (long)P_num(&s->ctx->params, "samples"));
}

static void scene_of(State *s, Exposure *e) {
  const Params *p = &s->ctx->params;
  double hours = P_num(p, "hours");
  StillLifeParams sp;
  sp.pieces = P_num(p, "pieces");
  sp.glass = P_bool(p, "glass");
  sp.ior = P_num(p, "ior");
  sp.albedo = P_num(p, "albedo");
  sp.tone = P_str(p, "tone");
  sp.window = P_num(p, "window");
  Scene *sc = &e->scene;
  build_scene(sc, s->ctx->seed, (uint32_t)floor(e->epoch / hours), fmod((double)e->epoch, hours), hours,
              (double)s->width / s->height, &sp);
  memset(e->primA, 0, sizeof e->primA);
  memset(e->primB, 0, sizeof e->primB);
  memset(e->primC, 0, sizeof e->primC);
  memset(e->albedo, 0, sizeof e->albedo);
  int n = sc->nprims < MAX_PRIMS ? sc->nprims : MAX_PRIMS;
  for (int i = 0; i < n; i++) {
    const Prim *q = &sc->prims[i];
    float *a = e->primA + 4 * i, *b = e->primB + 4 * i, *c = e->primC + 4 * i;
    a[0] = (float)q->x; a[1] = (float)q->y; a[2] = (float)q->z; a[3] = (float)q->kind;
    b[0] = (float)q->r0; b[1] = (float)q->r1; b[2] = (float)(q->h != 0 ? q->h : 1); b[3] = (float)q->mat;
    c[0] = (float)q->c0; c[1] = (float)q->c1; c[2] = (float)q->c2; c[3] = (float)q->c3;
  }
  int na = sc->nalbedo < MAX_MATERIALS ? sc->nalbedo : MAX_MATERIALS;
  for (int i = 0; i < na; i++)
    for (int c = 0; c < 3; c++) e->albedo[3 * i + c] = (float)sc->albedo[i][c];
  e->has_scene = 1;
}

static void arrange(State *s, const Moment *m) {
  Exposure *now = &s->ex[s->now];
  if (now->epoch != m->epoch) {
    if (now->epoch == m->epoch - 1) {
      int t = s->now;
      s->now = s->before;
      s->before = t;
      now = &s->ex[s->now];
    }
    now->epoch = m->epoch;
    now->have = 0;
    now->has_scene = 0;
  }
  Exposure *before = &s->ex[s->before];
  if (m->epoch > 0 && m->local < FADE_FRAMES && before->epoch != m->epoch - 1) {
    before->epoch = m->epoch - 1;
    before->have = 0;
    before->has_scene = 0;
  }
}

static void gather(State *s, Exposure *e, long count) {
  if (count <= 0) return;
  const Params *p = &s->ctx->params;
  if (!e->has_scene) scene_of(s, e);
  const Scene *sc = &e->scene;
  glUseProgram(s->trace_prog);
  glBindVertexArray(ss_empty_vao);
  glDisable(GL_BLEND);
  glViewport(0, 0, s->width, s->height);
  glActiveTexture(GL_TEXTURE0);
  glUniform1i(s->ut_mean, 0);
  glUniform2f(s->ut_size, (float)s->width, (float)s->height);
  glUniform1ui(s->ut_seed, epoch_seed(s->ctx->seed, e->epoch));
  glUniform4fv(s->ut_primA, MAX_PRIMS, e->primA);
  glUniform4fv(s->ut_primB, MAX_PRIMS, e->primB);
  glUniform4fv(s->ut_primC, MAX_PRIMS, e->primC);
  glUniform2i(s->ut_count, sc->opaque, sc->nprims < MAX_PRIMS ? sc->nprims : MAX_PRIMS);
  glUniform3fv(s->ut_albedo, MAX_MATERIALS, e->albedo);
  glUniform3f(s->ut_room_min, (float)ROOM_MIN[0], (float)ROOM_MIN[1], (float)ROOM_MIN[2]);
  glUniform3f(s->ut_room_max, (float)ROOM_MAX[0], (float)ROOM_MAX[1], (float)ROOM_MAX[2]);
  glUniform4f(s->ut_window, (float)WINDOW_R[0], (float)WINDOW_R[1], (float)WINDOW_R[2], (float)WINDOW_R[3]);
  glUniform4f(s->ut_lamp, (float)sc->light_cy, (float)sc->light_cz, (float)sc->light_hy, (float)sc->light_hz);
  glUniform1f(s->ut_lamp_x, (float)sc->light_x);
  glUniform3f(s->ut_le, (float)sc->le[0], (float)sc->le[1], (float)sc->le[2]);
  glUniform1f(s->ut_ior, (float)sc->ior);
  glUniform3f(s->ut_sigma, (float)sc->sigma[0], (float)sc->sigma[1], (float)sc->sigma[2]);
  glUniform3f(s->ut_cam_pos, (float)sc->cam_pos[0], (float)sc->cam_pos[1], (float)sc->cam_pos[2]);
  glUniform3f(s->ut_cam_u, (float)sc->cam_u[0], (float)sc->cam_u[1], (float)sc->cam_u[2]);
  glUniform3f(s->ut_cam_v, (float)sc->cam_v[0], (float)sc->cam_v[1], (float)sc->cam_v[2]);
  glUniform3f(s->ut_cam_w, (float)sc->cam_w[0], (float)sc->cam_w[1], (float)sc->cam_w[2]);
  int depth = (int)P_num(p, "bounces");
  glUniform1i(s->ut_max_depth, depth < MAX_DEPTH ? depth : MAX_DEPTH);
  glUniform1i(s->ut_nee, P_is(p, "estimator", "lamp") ? 1 : 0);
  glUniform1f(s->ut_furnace, 0);
  for (long k = 0; k < count; k++) {
    glBindFramebuffer(GL_FRAMEBUFFER, s->fbos[s->scratch]);
    glBindTexture(GL_TEXTURE_2D, s->textures[e->texture]);
    glUniform1f(s->ut_passes, (float)e->have);
    glUniform1ui(s->ut_pass, (GLuint)e->have);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    int t = e->texture;
    e->texture = s->scratch;
    s->scratch = t;
    e->have++;
    if ((k & 31) == 31) glFlush();
  }
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static double soft_of(const State *s, long have) {
  double r = (P_num(&s->ctx->params, "filter") * 2.4) / (1 + have / 40.0);
  return r < 0.06 ? 0 : r;
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  if (!s->have_targets) return;
  Moment m = moment(s);
  arrange(s, &m);
  Exposure *now = &s->ex[s->now], *before = &s->ex[s->before];
  int fading = m.epoch > 0 && m.local < FADE_FRAMES;

  /* A jump of more steps than the live runner can take between frames is a seek (as the gallery's
   * paused/shared-frame case): make up everything at once. Otherwise pace it as the gallery does. */
  int seek = s->steps - s->last_rendered > SEEK_STEPS;
  s->last_rendered = s->steps;
  long owed_before = fading ? (m.before - before->have > 0 ? m.before - before->have : 0) : 0;
  long owed_now = m.passes - now->have > 0 ? m.passes - now->have : 0;
  long owed = owed_before + owed_now;
  long budget = owed;
  if (!seek && owed > 2) {
    if (s->rush) {
      budget = (long)ceil(owed / 6.0);
      if (budget < 2) budget = 2;
    } else {
      budget = GENTLE;
    }
  }
  long first = owed_before < budget ? owed_before : budget;
  gather(s, before, first);
  long rest = budget - first;
  gather(s, now, owed_now < rest ? owed_now : rest);
  if (budget >= owed) s->rush = 0;

  double seconds = f->time + f->alpha * f->dt;
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->present_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->textures[now->texture]);
  glUniform1i(s->upr_now, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->textures[fading ? before->texture : now->texture]);
  glUniform1i(s->upr_before, 1);
  glUniform2f(s->upr_size, (float)s->width, (float)s->height);
  glUniform2f(s->upr_res, (float)c->w, (float)c->h);
  glUniform1f(s->upr_fade,
              fading ? (now->have > 0 ? (float)fade_weight(m.local + f->alpha, m.epoch) : 0.0f) : 1.0f);
  glUniform2f(s->upr_soft, (float)soft_of(s, now->have), (float)soft_of(s, before->have));
  glUniform4f(s->upr_drift, (float)(0.005 * sin((EP_TAU * fmod(seconds, 173)) / 173)),
              (float)(0.005 * sin((EP_TAU * fmod(seconds, 127)) / 127 + 1.3)), 0.985f, 0.0f);
  glUniform1f(s->upr_exposure, (float)P_num(&c->params, "exposure"));
  ss_fullscreen();
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  allocate(s);
}

static void destroy(void *vs) {
  State *s = vs;
  release(s);
  glDeleteProgram(s->trace_prog);
  glDeleteProgram(s->present_prog);
}

const ArtDesc ART = {
    .id = "060",
    .slug = "every-path",
    .title = "Every Path",
    .title_ko = "모든 길",
    .statement =
        "Giorgio Morandi spent fifty years painting the same few bottles on the same table, and what changed "
        "from one canvas to the next was mostly the light. This piece has his table and none of his hand. "
        "Nothing in it is shaded by a rule that says how a bottle should look. Each pixel asks one question, "
        "how much light arrives here from that direction, and answers it the only honest way known: by "
        "following paths backwards from the eye, letting each scatter where chance and the surface send it, "
        "and keeping those that end at the lamp. One path says almost nothing. A thousand begin to agree. The "
        "soft shadow, the warmth the table lends the underside of a white jar, the pale figure the glass "
        "throws on the cloth are not drawn; they are what the sum comes to. When the lamp is moved the sum "
        "has to be taken again, and for a while the room is grain.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
