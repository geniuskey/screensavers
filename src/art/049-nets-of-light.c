/*
 * 049 Nets of Light — port of gallery/src/artworks/049-nets-of-light.
 * Renderer: rays pass (MRT float) → ray-bundle mesh into a light map →
 * baked stone bed (MRT) → view pass. Surface spectrum and wind on the CPU.
 */
#include "../core/ss.h"

#include <string.h>

#define COMPONENTS 64
#define TILE 6.4
#define LENGTH_SIGMA 0.5
#define LENGTH_CUT 2.2
#define G_ACC 9.80665
#define SURFACE_TENSION 0.0728
#define DENSITY 998.2
#define SUN_RADIUS 0.004654
#define VEER_PERIOD 1373.0
#define CALM 0.4
#define SUN_AZIMUTH (135.0 * M_PI / 180.0)
#define SKY 0.2
#define LATTICE 0.125
#define BED_STEP 128
#define EXPOSURE 0.95

static const double WAVELENGTHS[3] = {0.61, 0.55, 0.465};
static const double ABSORPTION[3] = {0.2644, 0.0565, 0.0101};
static const double WIND_PERIODS[5] = {163, 71, 31, 229, 97};

static const char *RAYS =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform vec4 uWave[64];   // kx, ky, amplitude, phase\n"
    "uniform vec2 uOrigin;                // position of texel (0,0), metres from the centre of the view\n"
    "uniform vec2 uCell;\n"
    "uniform vec3 uSun;                   // direction of travel\n"
    "uniform vec3 uIndex;\n"
    "uniform float uDepth;\n"
    "uniform vec2 uShift;\n"
    "uniform float uFlat;\n"
    "layout(location = 0) out vec4 oRed;\n"
    "layout(location = 1) out vec4 oGreen;\n"
    "layout(location = 2) out vec4 oBlue;\n"
    "layout(location = 3) out vec4 oSlope;\n"
    "\n"
    "void main() {\n"
    "  vec2 x = uOrigin + (gl_FragCoord.xy - 0.5) * uCell;\n"
    "  float eta = 0.0;\n"
    "  vec2 g = vec2(0.0);\n"
    "  for (int i = 0; i < 64; i++) {\n"
    "    vec4 w = uWave[i];\n"
    "    float ph = dot(w.xy, x) + w.w;\n"
    "    eta += w.z * cos(ph);\n"
    "    g -= w.z * sin(ph) * w.xy;\n"
    "  }\n"
    "  float len = sqrt(1.0 + dot(g, g));\n"
    "  vec3 nrm = vec3(-g, 1.0) / len;\n"
    "  float cosi = max(-dot(uSun, nrm), 0.0);\n"
    "  float sin2 = 1.0 - cosi * cosi;\n"
    "  vec2 d[3];\n"
    "  for (int c = 0; c < 3; c++) {\n"
    "    float r = 1.0 / uIndex[c];\n"
    "    float cost = sqrt(1.0 - r * r * sin2);\n"
    "    vec3 t = r * uSun + (r * cosi - cost) * nrm;\n"
    "    d[c] = t.xy * ((uDepth + eta) / max(-t.z, 1e-3)) - uShift;\n"
    "  }\n"
    "  // Fresnel, unpolarised, at the middle wavelength.\n"
    "  float n = uIndex.y;\n"
    "  float cost = sqrt(1.0 - sin2 / (n * n));\n"
    "  float rs = (cosi - n * cost) / (cosi + n * cost);\n"
    "  float rp = (n * cosi - cost) / (n * cosi + cost);\n"
    "  float flux = cosi * len * (1.0 - 0.5 * (rs * rs + rp * rp)) / uFlat;\n"
    "  oRed = vec4(d[0], flux, eta);\n"
    "  oGreen = vec4(d[1], flux, eta);\n"
    "  oBlue = vec4(d[2], flux, eta);\n"
    "  oSlope = vec4(g, eta, 1.0);\n"
    "}\n";

static const char *MESH_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform sampler2D uHit;\n"
    "uniform ivec2 uCells;\n"
    "uniform vec2 uCell;\n"
    "uniform vec2 uOrigin;      // of ray (0,0), plus the flat shift\n"
    "uniform vec2 uInvHalf;     // 1 / half the size of the map, metres\n"
    "uniform float uMinArea;\n"
    "flat out float vGain;\n"
    "const ivec2 QA[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(1, 0), ivec2(1, 1), ivec2(0, 1));\n"
    "const ivec2 QB[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(1, 1), ivec2(0, 0), ivec2(1, 1), ivec2(0, 1));\n"
    "void main() {\n"
    "  int cell = gl_VertexID / 6;\n"
    "  int k = gl_VertexID - cell * 6;\n"
    "  int t0 = (k / 3) * 3;\n"
    "  ivec2 c = ivec2(cell % uCells.x, cell / uCells.x);\n"
    "  bool alt = ((c.x + c.y) & 1) == 1;\n"
    "  ivec2 ia = c + (alt ? QB[t0] : QA[t0]);\n"
    "  ivec2 ib = c + (alt ? QB[t0 + 1] : QA[t0 + 1]);\n"
    "  ivec2 ic = c + (alt ? QB[t0 + 2] : QA[t0 + 2]);\n"
    "  vec4 a = texelFetch(uHit, ia, 0);\n"
    "  vec4 b = texelFetch(uHit, ib, 0);\n"
    "  vec4 d = texelFetch(uHit, ic, 0);\n"
    "  vec2 pa = vec2(ia) * uCell + a.xy;\n"
    "  vec2 pb = vec2(ib) * uCell + b.xy;\n"
    "  vec2 pc = vec2(ic) * uCell + d.xy;\n"
    "  vec2 e1 = pb - pa;\n"
    "  vec2 e2 = pc - pa;\n"
    "  float bed = 0.5 * abs(e1.x * e2.y - e1.y * e2.x);\n"
    "  vGain = (a.z + b.z + d.z) * (1.0 / 3.0) * (0.5 * uCell.x * uCell.y) / max(bed, uMinArea);\n"
    "  int own = k - t0;\n"
    "  vec2 p = own == 0 ? pa : (own == 1 ? pb : pc);\n"
    "  gl_Position = vec4((uOrigin + p) * uInvHalf, 0.0, 1.0);\n"
    "}\n";

static const char *MESH_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "flat in float vGain;\n"
    "out vec4 o;\n"
    "void main() { o = vec4(vGain); }\n";

static const char *BED =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform ivec2 uBase;       // lattice cell of texel (0,0)\n"
    "uniform vec2 uFrac;        // and where in that cell\n"
    "uniform float uScale;      // lattice units per texel\n"
    "uniform uint uSeed;\n"
    "uniform vec3 uLight;       // toward the sun, under water\n"
    "uniform vec3 uPalette[8];\n"
    "uniform vec3 uSand;\n"
    "uniform vec4 uDensity;     // share of cells that hold a stone, per size\n"
    "uniform float uRelief;\n"
    "layout(location = 0) out vec4 oSun;\n"
    "layout(location = 1) out vec4 oSky;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "float f01(uint h) { return float(h >> 8) * (1.0 / 16777216.0); }\n"
    "\n"
    "uint cellHash(ivec2 c, uint salt) { return pcg(uint(c.x) + pcg(uint(c.y) + pcg(salt ^ uSeed))); }\n"
    "\n"
    "// Value noise with 2^level cells per lattice unit.\n"
    "float vnoise(vec2 p, int level, uint salt) {\n"
    "  vec2 q = p * float(1 << level);\n"
    "  vec2 fl = floor(q);\n"
    "  vec2 f = q - fl;\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  ivec2 c = uBase * (1 << level) + ivec2(fl);\n"
    "  float a = f01(cellHash(c, salt));\n"
    "  float b = f01(cellHash(c + ivec2(1, 0), salt));\n"
    "  float d = f01(cellHash(c + ivec2(0, 1), salt));\n"
    "  float e = f01(cellHash(c + ivec2(1, 1), salt));\n"
    "  return mix(mix(a, b, f.x), mix(d, e, f.x), f.y);\n"
    "}\n"
    "\n"
    "struct Stone { float z; float edge; uint id; float size; };\n"
    "\n"
    "void stones(vec2 p, int level, float density, float wobble, inout Stone best) {\n"
    "  float s = float(1 << level);\n"
    "  vec2 q = p * s;\n"
    "  vec2 fl = floor(q);\n"
    "  vec2 f = q - fl;\n"
    "  ivec2 base = uBase * (1 << level) + ivec2(fl);\n"
    "  uint salt = 101u + uint(level);\n"
    "  for (int dy = -1; dy <= 1; dy++) {\n"
    "    for (int dx = -1; dx <= 1; dx++) {\n"
    "      uint h = cellHash(base + ivec2(dx, dy), salt);\n"
    "      if (f01(h) >= density) continue;\n"
    "      uint h1 = pcg(h); uint h2 = pcg(h1); uint h3 = pcg(h2); uint h4 = pcg(h3); uint h5 = pcg(h4);\n"
    "      vec2 ctr = vec2(float(dx), float(dy)) + vec2(f01(h1), f01(h2));\n"
    "      float r = mix(0.3, 0.56, f01(h3));\n"
    "      float ang = 6.2831853 * f01(h4);\n"
    "      float asp = mix(0.6, 1.0, f01(h5));\n"
    "      vec2 d = f - ctr;\n"
    "      float ca = cos(ang); float sa = sin(ang);\n"
    "      d = vec2(ca * d.x + sa * d.y, (-sa * d.x + ca * d.y) / asp);\n"
    "      float qq = length(d) / r * (1.0 + wobble);\n"
    "      if (qq >= 1.0) continue;\n"
    "      // A water-worn pebble: flat on top, steep at the rim.\n"
    "      float dome = pow(1.0 - qq * qq * qq, 0.7);\n"
    "      float z = (r * asp / s) * (0.25 + 0.5 * f01(pcg(h5))) * dome + 0.004 / s;\n"
    "      if (z > best.z) { best.z = z; best.edge = 1.0 - qq; best.id = h5; best.size = r / s; }\n"
    "    }\n"
    "  }\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 p = uFrac + gl_FragCoord.xy * uScale;\n"
    "  Stone best = Stone(0.0, 0.0, 0u, 0.0);\n"
    "  float w0 = 0.3 * (vnoise(p, 1, 7u) - 0.5) + 0.04 * (vnoise(p, 3, 8u) - 0.5);\n"
    "  float w1 = 0.3 * (vnoise(p, 2, 9u) - 0.5) + 0.04 * (vnoise(p, 4, 10u) - 0.5);\n"
    "  float w2 = 0.3 * (vnoise(p, 3, 11u) - 0.5) + 0.04 * (vnoise(p, 5, 12u) - 0.5);\n"
    "  float w3 = 0.3 * (vnoise(p, 4, 13u) - 0.5);\n"
    "  stones(p, 0, uDensity.x, w0, best);\n"
    "  stones(p, 1, uDensity.y, w1, best);\n"
    "  stones(p, 2, uDensity.z, w2, best);\n"
    "  stones(p, 3, uDensity.w, w3, best);\n"
    "\n"
    "  float fine = vnoise(p, 7, 21u);\n"
    "  float grit = vnoise(p, 6, 22u);\n"
    "  float cloud = vnoise(p, 1, 23u);\n"
    "  float patch2 = vnoise(p, 3, 24u);\n"
    "  vec3 albedo;\n"
    "  float ao;\n"
    "  float z = best.z;\n"
    "  if (best.id == 0u) {\n"
    "    // Sand and grit between the stones.\n"
    "    albedo = uSand * (0.72 + 0.3 * grit + 0.26 * fine) * (0.86 + 0.28 * cloud);\n"
    "    z = 0.006 * grit + 0.003 * fine + 0.012 * patch2;\n"
    "    ao = 0.62;\n"
    "  } else {\n"
    "    float t = f01(best.id) * 8.0;\n"
    "    int i0 = int(t) & 7;\n"
    "    int i1 = (i0 + 1 + int(f01(pcg(best.id ^ 77u)) * 6.0)) & 7;\n"
    "    float blend = 0.35 * f01(pcg(best.id ^ 911u));\n"
    "    albedo = mix(uPalette[i0], uPalette[i1], blend);\n"
    "    albedo *= 0.74 + 0.36 * f01(pcg(best.id ^ 4242u));\n"
    "    // Mottle and speckle.\n"
    "    float m = vnoise(p + 3.1 * f01(best.id), 3, best.id) - 0.5;\n"
    "    float m2 = vnoise(p, 5, best.id ^ 5u) - 0.5;\n"
    "    albedo *= 1.0 + 0.22 * m + 0.12 * m2 + 0.1 * (fine - 0.5);\n"
    "    float speck = step(0.86, vnoise(p, 8, 31u)) * step(0.5, f01(pcg(best.id ^ 3u)));\n"
    "    albedo *= 1.0 - 0.22 * speck;\n"
    "    z += 0.0015 * (grit - 0.5);\n"
    "    ao = mix(0.38, 1.0, smoothstep(0.0, 0.2, best.edge));\n"
    "  }\n"
    "  // A slow unevenness over the whole bed: silt, algae, older and newer stone.\n"
    "  albedo *= 0.92 + 0.16 * cloud;\n"
    "\n"
    "  vec2 slope = vec2(dFdx(z), dFdy(z)) / uScale;\n"
    "  slope *= min(1.0, 1.1 / max(length(slope), 1e-4));\n"
    "  vec3 nrm = normalize(vec3(-slope * uRelief, 1.0));\n"
    "  float sun = clamp(dot(nrm, uLight) / uLight.z, 0.0, 1.9);\n"
    "  float sky = ao * (0.75 + 0.25 * nrm.z);\n"
    "  oSun = vec4(sqrt(clamp(albedo * sun * 0.5, 0.0, 1.0)), 1.0);\n"
    "  oSky = vec4(sqrt(clamp(albedo * sky, 0.0, 1.0)), 1.0);\n"
    "}\n";

static const char *VIEW =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform sampler2D uSlope;\n"
    "uniform sampler2D uLight;\n"
    "uniform sampler2D uBedSun;\n"
    "uniform sampler2D uBedSky;\n"
    "uniform vec2 uRes;\n"
    "uniform vec2 uView;         // metres across the canvas\n"
    "uniform vec2 uGridOrigin;   // metres\n"
    "uniform vec2 uGridInv;      // 1 / (cell · grid size)\n"
    "uniform vec2 uGridHalfTexel;\n"
    "uniform vec2 uMapInv;       // 1 / size of the light map, metres\n"
    "uniform vec2 uBlurA;        // the sun's disc on the bed, in map uv\n"
    "uniform vec2 uBlurB;\n"
    "uniform float uPpm;\n"
    "uniform vec2 uBedOffset;\n"
    "uniform vec2 uBedInv;\n"
    "uniform float uDepth;\n"
    "uniform float uIndex;\n"
    "uniform vec3 uAbsorb;       // per metre\n"
    "uniform float uPathIn;\n"
    "uniform vec3 uSunColour;\n"
    "uniform vec3 uSkyColour;\n"
    "uniform float uExposure;\n"
    "uniform float uLit;         // 0 when the light map is unavailable\n"
    "uniform float uFrame;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "float f01(uint h) { return float(h >> 8) * (1.0 / 16777216.0); }\n"
    "\n"
    "const vec2 DISC[12] = vec2[12](vec2(0.20412, 0.00000), vec2(-0.26070, 0.23882), vec2(0.03990, -0.45469), vec2(0.32859, 0.42859), vec2(-0.60301, -0.10666), vec2(0.57123, -0.36337), vec2(-0.19106, 0.71075), vec2(-0.36438, -0.70159), vec2(0.79056, 0.28871), vec2(-0.82244, 0.33949), vec2(0.39647, -0.84724), vec2(0.29298, 0.93407));\n"
    "\n"
    "vec3 shoulder(vec3 c) {\n"
    "  // Straight to 0.62, then a shoulder that reaches white as the light goes on rising.\n"
    "  const float k = 0.62;\n"
    "  vec3 over = max(c - k, 0.0);\n"
    "  return min(c, k) + (1.0 - k) * (1.0 - exp(-over / (1.0 - k)));\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 xs = (vUv - 0.5) * uView;\n"
    "  vec3 s = texture(uSlope, (xs - uGridOrigin) * uGridInv + uGridHalfTexel).xyz * uLit;\n"
    "  // The line of sight is refracted too: the bed is seen displaced.\n"
    "  vec3 nrm = normalize(vec3(-s.xy, 1.0));\n"
    "  float r = 1.0 / uIndex;\n"
    "  float cosi = nrm.z;\n"
    "  vec3 t = vec3(0.0, 0.0, -r) + (r * cosi - sqrt(1.0 - r * r * (1.0 - cosi * cosi))) * nrm;\n"
    "  float path = (uDepth + s.z) / -t.z;\n"
    "  vec2 xf = xs + t.xy * path;\n"
    "\n"
    "  vec2 muv = xf * uMapInv + 0.5;\n"
    "  vec3 E = vec3(0.0);\n"
    "  for (int i = 0; i < 12; i++) E += texture(uLight, muv + DISC[i].x * uBlurA + DISC[i].y * uBlurB).rgb;\n"
    "  E = mix(vec3(1.0), E * (1.0 / 12.0), uLit);\n"
    "\n"
    "  vec2 buv = (xf * uPpm + uBedOffset) * uBedInv;\n"
    "  vec3 sun = texture(uBedSun, buv).rgb; sun *= sun * 2.0;\n"
    "  vec3 sky = texture(uBedSky, buv).rgb; sky *= sky;\n"
    "\n"
    "  vec3 col = sun * E * uSunColour + sky * uSkyColour;\n"
    "  col *= exp(-uAbsorb * (uPathIn + path));\n"
    "  col = shoulder(col * uExposure);\n"
    "\n"
    "  vec2 v = vUv - 0.5;\n"
    "  col *= 1.0 - 0.16 * dot(v, v);\n"
    "  col = pow(col, vec3(1.0 / 2.2));\n"
    "  uint h = pcg(uint(gl_FragCoord.x) + pcg(uint(gl_FragCoord.y) + pcg(uint(uFrame))));\n"
    "  col += (f01(h) - 0.5) / 255.0;\n"
    "  o = vec4(col, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"depth", P_NUM, 0.3},     {"ripple", P_NUM, 16},    {"wind", P_NUM, 0.15},
    {"gust", P_NUM, 0.8},      {"spread", P_NUM, 0.7},   {"turn", P_NUM, 1},
    {"speed", P_NUM, 0.7},     {"sun", P_NUM, 58},       {"tint", P_NUM, 1.5},
    {"exposure", P_NUM, 1},    {"bed", P_STR, 0, "limestone"},
    {"stones", P_NUM, 1},      {"span", P_NUM, 1.4},     {"drift", P_NUM, 2},
};

static const RefDef REFS[] = {
    {181801, ""},
    {7, "bed=river ripple=8 depth=0.2 span=0.9"},
    {181801, "sun=30 spread=0.1 depth=0.5"},
    {99, "bed=sand ripple=24 wind=0.2 depth=0.45 tint=4"},
    {181801, "wind=0.05 gust=0 tint=1"},
    {5150, "depth=0.6 ripple=12 wind=0.12 tint=4 span=1.8"},
};

typedef struct {
  const char *id;
  float palette[24];
  float sand[3];
  float density[4];
  float relief;
} Bed;

static const Bed BEDS[3] = {
    {"limestone",
     {0.8f, 0.76f, 0.67f, 0.76f, 0.7f, 0.57f, 0.7f, 0.63f, 0.5f, 0.66f, 0.62f, 0.55f,
      0.84f, 0.81f, 0.75f, 0.5f, 0.45f, 0.37f, 0.7f, 0.56f, 0.38f, 0.4f, 0.4f, 0.4f},
     {0.5f, 0.44f, 0.33f}, {0.5f, 0.72f, 0.86f, 1.0f}, 0.65f},
    {"river",
     {0.7f, 0.67f, 0.6f, 0.5f, 0.46f, 0.4f, 0.36f, 0.37f, 0.4f, 0.62f, 0.47f, 0.32f,
      0.27f, 0.27f, 0.3f, 0.6f, 0.58f, 0.54f, 0.5f, 0.33f, 0.24f, 0.78f, 0.76f, 0.71f},
     {0.46f, 0.41f, 0.32f}, {0.55f, 0.75f, 0.88f, 1.0f}, 0.7f},
    {"sand",
     {0.76f, 0.72f, 0.62f, 0.66f, 0.6f, 0.48f, 0.58f, 0.55f, 0.5f, 0.8f, 0.78f, 0.73f,
      0.5f, 0.45f, 0.38f, 0.7f, 0.62f, 0.47f, 0.42f, 0.42f, 0.43f, 0.72f, 0.68f, 0.6f},
     {0.74f, 0.67f, 0.52f}, {0.0f, 0.05f, 0.14f, 0.3f}, 0.6f},
};

static const Bed *get_bed(const char *id) {
  for (int i = 0; i < 3; i++)
    if (strcmp(BEDS[i].id, id) == 0) return &BEDS[i];
  return &BEDS[0];
}

/* ─────────────────────────────── caustics.ts ─────────────────────────────── */

static double water_index(double um) {
  static const double A[4] = {5.684027565e-1, 1.726177391e-1, 2.086189578e-2, 1.130748688e-1};
  static const double B[4] = {5.101829712e-3, 1.821153936e-2, 2.620722293e-2, 1.069792721e1};
  double l2 = um * um, s = 1;
  for (int i = 0; i < 4; i++) s += (A[i] * l2) / (l2 - B[i]);
  return sqrt(s);
}

static double omega_of(double k, double depth) {
  return sqrt((G_ACC * k + (SURFACE_TENSION / DENSITY) * k * k * k) * tanh(k * depth));
}

static void sun_direction(double elevation, double azimuth, double out[3]) {
  double c = cos(elevation);
  out[0] = -c * cos(azimuth);
  out[1] = -c * sin(azimuth);
  out[2] = -sin(elevation);
}

static int refract3(const double d[3], const double nrm[3], double n, double out[3]) {
  double r = 1 / n;
  double cosi = -(d[0] * nrm[0] + d[1] * nrm[1] + d[2] * nrm[2]);
  double c2 = 1 - r * r * (1 - cosi * cosi);
  if (c2 < 0) return 0;
  double f = r * cosi - sqrt(c2);
  for (int i = 0; i < 3; i++) out[i] = r * d[i] + f * nrm[i];
  return 1;
}

static double fresnel_t(double cosi, double n) {
  if (cosi <= 0) return 0;
  double cost = sqrt(1 - (1 - cosi * cosi) / (n * n));
  double rs = (cosi - n * cost) / (cosi + n * cost);
  double rp = (n * cosi - cost) / (n * cosi + cost);
  return 1 - 0.5 * (rs * rs + rp * rp);
}

static void floor_hit(double x, double y, double eta, double ex, double ey, const double sun[3], double n,
                      double depth, double out[3]) {
  double len = sqrt(ex * ex + ey * ey + 1);
  double nrm[3] = {-ex / len, -ey / len, 1 / len};
  double cosi = -(sun[0] * nrm[0] + sun[1] * nrm[1] + sun[2] * nrm[2]);
  double t[3] = {0, 0, -1};
  if (cosi <= 0 || !refract3(sun, nrm, n, t)) {
    out[0] = x; out[1] = y; out[2] = 0;
    return;
  }
  double s = (depth + eta) / -t[2];
  out[0] = x + t[0] * s;
  out[1] = y + t[1] * s;
  out[2] = cosi * len * fresnel_t(cosi, n);
}

static double flat_flux(const double sun[3], double n) { return -sun[2] * fresnel_t(-sun[2], n); }

static double js_round(double x) { return floor(x + 0.5); }

typedef struct {
  double kx[COMPONENTS], ky[COMPONENTS], k[COMPONENTS], heading[COMPONENTS];
  double omega[COMPONENTS], phase0[COMPONENTS], rank[COMPONENTS];
} Spectrum;

static void build_spectrum(Spectrum *sp, uint32_t seed, double ripple, double depth) {
  Rng base;
  rng_init(&base, seed);
  Rng rng = rng_fork_str(&base, "waves");
  double unit = SS_TAU / TILE;
  for (int i = 0; i < COMPONENTS; i++) {
    double g = rng_gaussian(&rng);
    if (g < -LENGTH_CUT) g = -LENGTH_CUT;
    if (g > LENGTH_CUT) g = LENGTH_CUT;
    double heading = (SS_TAU * (i + rng_next(&rng))) / COMPONENTS;
    double phase = rng_range(&rng, 0, SS_TAU);
    double k = SS_TAU / (ripple * exp(LENGTH_SIGMA * g));
    double m = js_round((k * cos(heading)) / unit);
    double n = js_round((k * sin(heading)) / unit);
    if (m == 0 && n == 0) m = 1;
    sp->kx[i] = m * unit;
    sp->ky[i] = n * unit;
    sp->k[i] = hypot(sp->kx[i], sp->ky[i]);
    sp->heading[i] = atan2(sp->ky[i], sp->kx[i]);
    sp->omega[i] = omega_of(sp->k[i], depth);
    sp->phase0[i] = phase;
    sp->rank[i] = 0.5 - g / (2 * LENGTH_CUT);
  }
}

typedef struct {
  double periods[5], phases[5], heading0, veer;
} WindSchedule;

static void build_wind(WindSchedule *w, uint32_t seed) {
  Rng base;
  rng_init(&base, seed);
  Rng rng = rng_fork_str(&base, "wind");
  for (int j = 0; j < 5; j++) w->periods[j] = WIND_PERIODS[j] * rng_range(&rng, 0.94, 1.06);
  for (int j = 0; j < 5; j++) w->phases[j] = rng_range(&rng, 0, SS_TAU);
  w->heading0 = rng_range(&rng, 0, SS_TAU);
  w->veer = rng_next(&rng) < 0.5 ? -1 : 1;
}

static void wind_at(const WindSchedule *w, double t, double gust, double turn, double *strength,
                    double *direction) {
  double s[5];
  for (int j = 0; j < 5; j++) s[j] = sin((SS_TAU * t) / w->periods[j] + w->phases[j]);
  double m = 0.5 * s[0] + 0.3 * s[1] + 0.2 * s[2];
  double lull = 0.5 - 0.5 * m;
  *strength = 1 - gust * (1 - CALM) * lull;
  *direction = w->heading0 + turn * (1.3 * s[3] + 0.8 * s[4] + (w->veer * SS_TAU * t) / VEER_PERIOD);
}

static double spread_exponent(double spread) {
  double s = spread < 0 ? 0 : spread > 1 ? 1 : spread;
  return (8 * (1 - s) * (1 - s)) / (s + 0.05);
}

static void amplitudes(const Spectrum *sp, double strength, double direction, double slope, double spread,
                       double *out) {
  double p = spread_exponent(spread), total = 0;
  for (int i = 0; i < COMPONENTS; i++) {
    double c = 0.5 + 0.5 * cos(sp->heading[i] - direction);
    double e = pow(c, p) * pow(strength, 2 * sp->rank[i]);
    out[i] = e;
    total += e;
  }
  double rms = slope * strength;
  for (int i = 0; i < COMPONENTS; i++) {
    double variance = total > 0 ? (rms * rms * out[i]) / total : 0;
    out[i] = sqrt(2 * variance) / sp->k[i];
  }
}

/* ─────────────────────────────── the artwork ─────────────────────────────── */

typedef struct {
  double viewW, viewH, ppm, mapX, mapY;
  int mapW, mapH;
  double cell;
  int gridW, gridH;
  double originX, originY, shiftX, shiftY;
  int bedW, bedH;
  double bedRes;
  int reach;
} Layout;

typedef struct {
  const ArtCtx *ctx;
  GLuint rays, mesh, bed, view, vao;
  GLuint rayTex[4], rayFbo, lightTex, lightFbo, bedTex[2], bedFbo;
  int allocated, gridW, gridH, mapW, mapH, bedW, bedH;
  int bedBaked;
  double bedOx, bedOy, bedTpm;
  int maxTexture;
  double indices[3];
  Spectrum spec;
  WindSchedule wind;
  double amp[COMPONENTS];
  float waves[COMPONENTS * 4];
  double driftHeading, driftPhase[2];
  uint32_t bedSeed;
  double clock;
} State;

static double num(State *s, const char *k) { return P_num(&s->ctx->params, k); }

static void sun_vec(State *s, double out[3]) { sun_direction(num(s, "sun") * M_PI / 180, SUN_AZIMUTH, out); }

static void centre(State *s, double t, double *cx, double *cy) {
  double v = num(s, "drift") / 1000;
  double along = v * t;
  double weave = 0.06 * fmin(1, v * 400) * sin(t / 47 + s->driftPhase[0]);
  double c = cos(s->driftHeading), sn = sin(s->driftHeading);
  *cx = along * c - weave * sn;
  *cy = along * sn + weave * c;
}

static Layout layout(State *s) {
  const ArtCtx *c = s->ctx;
  Layout l;
  double W = c->w, H = c->h, aspect = W / H;
  double depth = num(s, "depth");
  double span = num(s, "span");
  double area = span * span * (9.0 / 16.0);
  l.viewW = sqrt(area * aspect);
  l.viewH = sqrt(area / aspect);
  l.ppm = W / l.viewW;
  double reachM = 0.02 + 0.12 * depth;
  l.mapX = l.viewW / 2 + reachM;
  l.mapY = l.viewH / 2 + reachM;
  double cap = c->quality == Q_HIGH ? 2048 : c->quality == Q_MEDIUM ? 1536 : 1024;
  double mapScale = fmin(l.ppm, cap / (2 * fmax(l.mapX, l.mapY)));
  l.mapW = (int)fmax(16, ceil(2 * l.mapX * mapScale));
  l.mapH = (int)fmax(16, ceil(2 * l.mapY * mapScale));
  double sun[3], hit[3];
  sun_vec(s, sun);
  floor_hit(0, 0, 0, 0, 0, sun, s->indices[1], depth, hit);
  l.shiftX = hit[0];
  l.shiftY = hit[1];
  double margin = 0.02 + 0.25 * depth;
  double halfX = l.mapX + margin, halfY = l.mapY + margin;
  double budget = c->quality == Q_HIGH ? 190000 : c->quality == Q_MEDIUM ? 120000 : 64000;
  l.cell = sqrt((4 * halfX * halfY) / budget);
  l.gridW = (int)ceil((2 * halfX) / l.cell) + 1;
  l.gridH = (int)ceil((2 * halfY) / l.cell) + 1;
  l.reach = (int)ceil(reachM * l.ppm) + 2;
  l.bedRes = fmin(1, (double)(s->maxTexture - BED_STEP - 2) / (fmax(W, H) + 2 * l.reach));
  l.originX = -halfX - l.shiftX;
  l.originY = -halfY - l.shiftY;
  l.bedW = (int)ceil((W + 2 * l.reach) * l.bedRes) + BED_STEP + 1;
  l.bedH = (int)ceil((H + 2 * l.reach) * l.bedRes) + BED_STEP + 1;
  return l;
}

static void release(State *s) {
  if (!s->allocated) return;
  glDeleteTextures(4, s->rayTex);
  glDeleteTextures(2, s->bedTex);
  glDeleteTextures(1, &s->lightTex);
  glDeleteFramebuffers(1, &s->rayFbo);
  glDeleteFramebuffers(1, &s->lightFbo);
  glDeleteFramebuffers(1, &s->bedFbo);
  s->allocated = 0;
  s->bedBaked = 0;
}

static GLuint attach(const GLuint *tex, int n) {
  static const GLenum BUFS[4] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2,
                                 GL_COLOR_ATTACHMENT3};
  GLuint fbo;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  for (int i = 0; i < n; i++)
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, tex[i], 0);
  glDrawBuffers(n, BUFS);
  GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  if (st != GL_FRAMEBUFFER_COMPLETE) ss_log("049: framebuffer incomplete 0x%x", st);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  return fbo;
}

static void allocate(State *s, const Layout *l) {
  if (s->allocated && l->gridW == s->gridW && l->gridH == s->gridH && l->mapW == s->mapW &&
      l->mapH == s->mapH && l->bedW == s->bedW && l->bedH == s->bedH)
    return;
  release(s);
  s->allocated = 1;
  s->gridW = l->gridW; s->gridH = l->gridH;
  s->mapW = l->mapW; s->mapH = l->mapH;
  s->bedW = l->bedW; s->bedH = l->bedH;
  for (int i = 0; i < 4; i++) {
    int exact = i < 3;
    s->rayTex[i] = ss_texture(l->gridW, l->gridH, exact ? GL_RGBA32F : GL_RGBA16F, GL_RGBA,
                              exact ? GL_FLOAT : GL_HALF_FLOAT, i < 3 ? GL_NEAREST : GL_LINEAR,
                              GL_CLAMP_TO_EDGE, NULL);
  }
  s->rayFbo = attach(s->rayTex, 4);
  s->lightTex = ss_texture(l->mapW, l->mapH, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR,
                           GL_CLAMP_TO_EDGE, NULL);
  s->lightFbo = attach(&s->lightTex, 1);
  for (int i = 0; i < 2; i++)
    s->bedTex[i] = ss_texture(l->bedW, l->bedH, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR,
                              GL_CLAMP_TO_EDGE, NULL);
  s->bedFbo = attach(s->bedTex, 2);
  glBindTexture(GL_TEXTURE_2D, 0);
}

#define UL(prog, name) glGetUniformLocation(prog, name)

static void bake_bed(State *s, const Layout *l, double cx, double cy, double *bx_out, double *by_out) {
  const ArtCtx *c = s->ctx;
  double W = c->w, H = c->h;
  double res = l->bedRes;
  double tpm = l->ppm * res;
  double cpx = cx * tpm, cpy = cy * tpm;
  double ox = floor((cpx - (W / 2 + l->reach) * res) / BED_STEP) * BED_STEP;
  double oy = floor((cpy - (H / 2 + l->reach) * res) / BED_STEP) * BED_STEP;
  if (!s->bedBaked || ox != s->bedOx || oy != s->bedOy || tpm != s->bedTpm) {
    s->bedBaked = 1;
    s->bedOx = ox; s->bedOy = oy; s->bedTpm = tpm;
    const Bed *bed = get_bed(P_str(&c->params, "bed"));
    double unit = LATTICE * num(s, "stones");
    double lx = ox / (tpm * unit), ly = oy / (tpm * unit);
    double bx = floor(lx), by = floor(ly);
    double wx = fmod(fmod(bx, 1048576) + 1048576, 1048576);
    double wy = fmod(fmod(by, 1048576) + 1048576, 1048576);
    double sun[3], up[3] = {0, 0, 1}, light[3] = {0, 0, 1};
    sun_vec(s, sun);
    refract3(sun, up, s->indices[1], light);
    GLuint p = s->bed;
    glBindFramebuffer(GL_FRAMEBUFFER, s->bedFbo);
    glViewport(0, 0, l->bedW, l->bedH);
    glDisable(GL_BLEND);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(p);
    glUniform2i(UL(p, "uBase"), (int)wx, (int)wy);
    glUniform2f(UL(p, "uFrac"), (float)(lx - bx), (float)(ly - by));
    glUniform1f(UL(p, "uScale"), (float)(1 / (tpm * unit)));
    glUniform1ui(UL(p, "uSeed"), s->bedSeed);
    glUniform3f(UL(p, "uLight"), (float)-light[0], (float)-light[1], (float)-light[2]);
    glUniform3fv(UL(p, "uPalette[0]"), 8, bed->palette);
    glUniform3f(UL(p, "uSand"), bed->sand[0], bed->sand[1], bed->sand[2]);
    glUniform4f(UL(p, "uDensity"), bed->density[0], bed->density[1], bed->density[2], bed->density[3]);
    glUniform1f(UL(p, "uRelief"), bed->relief);
    glBindVertexArray(s->vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }
  *bx_out = cpx - ox;
  *by_out = cpy - oy;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  memset(s, 0, sizeof *s);
  s->ctx = ctx;
  for (int i = 0; i < 3; i++) s->indices[i] = water_index(WAVELENGTHS[i]);
  GLint mt = 4096;
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &mt);
  s->maxTexture = mt;
  s->rays = ss_program(SS_FULLSCREEN_VERTEX, RAYS);
  s->mesh = ss_program(MESH_VERTEX, MESH_FRAGMENT);
  s->bed = ss_program(SS_FULLSCREEN_VERTEX, BED);
  s->view = ss_program(SS_FULLSCREEN_VERTEX, VIEW);
  glGenVertexArrays(1, &s->vao);

  /* reset() */
  Rng base;
  rng_init(&base, ctx->seed);
  Rng rng = rng_fork_str(&base, "view");
  s->driftHeading = rng_range(&rng, 0, SS_TAU);
  s->driftPhase[0] = rng_range(&rng, 0, SS_TAU);
  s->driftPhase[1] = rng_range(&rng, 0, SS_TAU);
  s->bedSeed = ss_hash32(ctx->seed ^ 0x5bd1e995u);
  build_wind(&s->wind, ctx->seed);
  build_spectrum(&s->spec, ctx->seed, P_num(&ctx->params, "ripple") / 100, P_num(&ctx->params, "depth"));
  s->clock = 0;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  s->clock += f->dt * num(s, "speed");
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  int W = c->w, H = c->h;
  Layout l = layout(s);
  allocate(s, &l);

  double t = s->clock + f->alpha * f->dt * num(s, "speed");
  double depth = num(s, "depth");
  double sun[3];
  sun_vec(s, sun);
  double cx, cy, bedX, bedY;
  centre(s, t, &cx, &cy);
  bake_bed(s, &l, cx, cy, &bedX, &bedY);
  glBindVertexArray(s->vao);
  glDisable(GL_BLEND);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

  /* The surface now. */
  double strength, direction;
  wind_at(&s->wind, t, num(s, "gust"), num(s, "turn"), &strength, &direction);
  amplitudes(&s->spec, strength, direction, num(s, "wind"), num(s, "spread"), s->amp);
  float *w = s->waves;
  for (int i = 0; i < COMPONENTS; i++) {
    w[4 * i] = (float)s->spec.kx[i];
    w[4 * i + 1] = (float)s->spec.ky[i];
    w[4 * i + 2] = (float)s->amp[i];
    double p = fmod(s->spec.kx[i] * cx + s->spec.ky[i] * cy - s->spec.omega[i] * t + s->spec.phase0[i], SS_TAU);
    if (p < 0) p += SS_TAU;
    w[4 * i + 3] = (float)p;
  }

  /* 1. One ray per texel. */
  GLuint p = s->rays;
  glBindFramebuffer(GL_FRAMEBUFFER, s->rayFbo);
  glViewport(0, 0, l.gridW, l.gridH);
  glUseProgram(p);
  glUniform4fv(UL(p, "uWave[0]"), COMPONENTS, w);
  glUniform2f(UL(p, "uOrigin"), (float)l.originX, (float)l.originY);
  glUniform2f(UL(p, "uCell"), (float)l.cell, (float)l.cell);
  glUniform3f(UL(p, "uSun"), (float)sun[0], (float)sun[1], (float)sun[2]);
  glUniform3f(UL(p, "uIndex"), (float)s->indices[0], (float)s->indices[1], (float)s->indices[2]);
  glUniform1f(UL(p, "uDepth"), (float)depth);
  glUniform2f(UL(p, "uShift"), (float)l.shiftX, (float)l.shiftY);
  glUniform1f(UL(p, "uFlat"), (float)flat_flux(sun, s->indices[1]));
  glDrawArrays(GL_TRIANGLES, 0, 3);

  /* 2. The bundles of rays, laid on the bed and added up. */
  glBindFramebuffer(GL_FRAMEBUFFER, s->lightFbo);
  glViewport(0, 0, l.mapW, l.mapH);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);
  p = s->mesh;
  glUseProgram(p);
  double texel = (2 * l.mapX) / l.mapW;
  glUniform2i(UL(p, "uCells"), l.gridW - 1, l.gridH - 1);
  glUniform2f(UL(p, "uCell"), (float)l.cell, (float)l.cell);
  glUniform2f(UL(p, "uOrigin"), (float)(l.originX + l.shiftX), (float)(l.originY + l.shiftY));
  glUniform2f(UL(p, "uInvHalf"), (float)(1 / l.mapX), (float)(1 / l.mapY));
  glUniform1f(UL(p, "uMinArea"), (float)(0.12 * texel * texel));
  glUniform1i(UL(p, "uHit"), 0);
  glActiveTexture(GL_TEXTURE0);
  int vertices = 6 * (l.gridW - 1) * (l.gridH - 1);
  for (int ch = 0; ch < 3; ch++) {
    glColorMask(ch == 0, ch == 1, ch == 2, GL_FALSE);
    glBindTexture(GL_TEXTURE_2D, s->rayTex[ch]);
    glDrawArrays(GL_TRIANGLES, 0, vertices);
  }
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glDisable(GL_BLEND);

  /* 3. The view. */
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, W, H);
  p = s->view;
  glUseProgram(p);
  GLuint texs[4] = {s->rayTex[3], s->lightTex, s->bedTex[0], s->bedTex[1]};
  const char *names[4] = {"uSlope", "uLight", "uBedSun", "uBedSky"};
  for (int i = 0; i < 4; i++) {
    glActiveTexture(GL_TEXTURE0 + i);
    glBindTexture(GL_TEXTURE_2D, texs[i]);
    glUniform1i(UL(p, names[i]), i);
  }
  /* sunBlur */
  double n1 = s->indices[1];
  double cosi = -sun[2];
  double cost = sqrt(1 - (1 - cosi * cosi) / (n1 * n1));
  double path = depth / cost;
  double across = (path * SUN_RADIUS) / n1;
  double along = (path * SUN_RADIUS * cosi) / (n1 * cost * cost);
  double texelM = (2 * l.mapX) / l.mapW;
  along = fmax(along, 0.8 * texelM);
  across = fmax(across, 0.8 * texelM);
  double hx = cos(SUN_AZIMUTH), hy = sin(SUN_AZIMUTH);
  glUniform2f(UL(p, "uRes"), (float)W, (float)H);
  glUniform2f(UL(p, "uView"), (float)l.viewW, (float)l.viewH);
  glUniform2f(UL(p, "uGridOrigin"), (float)l.originX, (float)l.originY);
  glUniform2f(UL(p, "uGridInv"), (float)(1 / (l.cell * l.gridW)), (float)(1 / (l.cell * l.gridH)));
  glUniform2f(UL(p, "uGridHalfTexel"), (float)(0.5 / l.gridW), (float)(0.5 / l.gridH));
  glUniform2f(UL(p, "uMapInv"), (float)(0.5 / l.mapX), (float)(0.5 / l.mapY));
  glUniform2f(UL(p, "uBlurA"), (float)((along * hx * 0.5) / l.mapX), (float)((along * hy * 0.5) / l.mapY));
  glUniform2f(UL(p, "uBlurB"), (float)((-across * hy * 0.5) / l.mapX), (float)((across * hx * 0.5) / l.mapY));
  glUniform1f(UL(p, "uPpm"), (float)(l.ppm * l.bedRes));
  glUniform2f(UL(p, "uBedOffset"), (float)bedX, (float)bedY);
  glUniform2f(UL(p, "uBedInv"), (float)(1.0 / l.bedW), (float)(1.0 / l.bedH));
  glUniform1f(UL(p, "uDepth"), (float)depth);
  glUniform1f(UL(p, "uIndex"), (float)n1);
  double tint = num(s, "tint");
  glUniform3f(UL(p, "uAbsorb"), (float)(ABSORPTION[0] * tint), (float)(ABSORPTION[1] * tint),
              (float)(ABSORPTION[2] * tint));
  glUniform1f(UL(p, "uPathIn"), (float)path);
  glUniform3f(UL(p, "uSunColour"), 1.0f, 0.965f, 0.9f);
  glUniform3f(UL(p, "uSkyColour"), (float)(0.78 * SKY), (float)(0.92 * SKY), (float)(1.0 * SKY));
  double through = exp(-ABSORPTION[1] * tint * (path + depth));
  glUniform1f(UL(p, "uExposure"), (float)((EXPOSURE * num(s, "exposure")) / through));
  glUniform1f(UL(p, "uLit"), 1.0f);
  glUniform1f(UL(p, "uFrame"), (float)(f->frame % 251));
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  for (int i = 3; i >= 0; i--) {
    glActiveTexture(GL_TEXTURE0 + i);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
}

/* Layout is recomputed from ctx->w/h and quality every frame; textures follow. */
static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  release(s);
  glDeleteProgram(s->rays);
  glDeleteProgram(s->mesh);
  glDeleteProgram(s->bed);
  glDeleteProgram(s->view);
  glDeleteVertexArrays(1, &s->vao);
}

const ArtDesc ART = {
    .id = "049",
    .slug = "nets-of-light",
    .title = "Nets of Light",
    .title_ko = "빛의 그물",
    .statement =
        "Nobody has seen light cross a stream. What can be seen is the bed, and on the bed an account of "
        "the surface written in brightness. The water’s face is the only thing that moves here; the sun is "
        "still and the stones are still. But the face is a lens that is never the same twice, and every "
        "change in its curvature is entered below at once: where the surface bulges the rays crowd "
        "together, where it hollows they part, and where a bundle of rays closes to nothing there is a "
        "line of light with a sharp side and a soft side. The lines join into meshes because crests do. "
        "Wind comes and the meshes tighten and multiply; it drops and they open out and fade until the "
        "stones show almost as they are. The net is not on the water and not in it. It is what the stone "
        "keeps of a light that only passed through.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
