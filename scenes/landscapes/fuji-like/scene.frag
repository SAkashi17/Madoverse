#version 410 core
// Fuji-like dawn valley (CC0, procedural; no external data). From ~/madoverse-scenes/fuji-like (made on the
// Ubuntu host, 2026-10-22); here #version 410 (macOS) and the eye as a uniform (Door mode: a viewpoint over the valley).
// One heightfield landscape (terrain, forest canopy, town) seen from a lookout, with a single-scattering
// atmosphere, a cloud layer and valley mist. Rendered as a 360x180 equirectangular image or through the
// importer's perspective camera, with the exact distance of every pixel in the data mode.
// World: metres, +y up; the eye at (0, EYE_Y, 0); azimuth 0 looks along -z and +x is to the right.

out vec4 fragColor;

uniform ivec2 uImageSize;   // the whole image (pixels)
uniform ivec2 uTileOrigin;  // this tile's top-left pixel in the image
uniform int uTileH;         // this tile's height (gl_FragCoord.y counts from its bottom)
uniform int uProjection;    // 0 equirectangular, 1 perspective (SourceCamera: u right, v down)
uniform float uHfovDeg;     // perspective only
uniform vec2 uViewTurnDeg;  // the view's azimuth (+ right; also the centre of an equirectangular image) and elevation (+ up, perspective only), degrees
uniform vec2 uJitter;       // sub-pixel offset of this colour pass (pixels)
uniform int uPass;
uniform int uMode;          // 0 colour; 1 data (range m or -1, element code, z along -z m, 1); 2 ambient irradiance
uniform float uWeight;      // 1 / passes
uniform float uExposure;
uniform vec3 uAmbient;      // sky irradiance on a horizontal surface (from mode 2)
float gJitter = 0.5;        // per sample: dithers the shadow rays

const float PI = 3.14159265359;
const float EYE_Y = 80.0;
uniform vec3 uEye;          // the eye (default (0, EYE_Y, 0): the lookout); madoverse-render-landscape --eye
#define EYE uEye
const float R_EFF = 7.4e6;            // the Earth's radius with standard refraction (7/6)
const float H_TOP = 3150.0;           // nothing of the heightfield rises above this
const vec2 VOLC = vec2(4150.0, -14400.0);
const float VOLC_H = 3300.0;          // summit above the valley floor
const float SUN_AZ = -62.0, SUN_EL = 3.4;
const float SUN_I = 20.0;

// The importer's element codes (docs/madoverse/import-studio.md).
const float E_NONE = 0.0, E_SKY = 1.0, E_RIVER = 4.0, E_TREES = 6.0, E_GRASS = 7.0, E_TOWN = 9.0, E_MOUNTAIN = 10.0;

vec3 sunDir() {
    float a = radians(SUN_AZ), e = radians(SUN_EL);
    return vec3(cos(e) * sin(a), sin(e), -cos(e) * cos(a));
}
float sq(float x) { return x * x; }
float smax(float a, float b, float k) { float h = clamp(0.5 + 0.5 * (a - b) / k, 0.0, 1.0); return mix(b, a, h) + k * h * (1.0 - h); }

// ---- hashing and noise (integer lattice hashes stay exact far from the origin) -----------------
uvec2 pcg2d(uvec2 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * 1664525u; v.y += v.x * 1664525u;
    v ^= v >> 16u;
    v.x += v.y * 1664525u; v.y += v.x * 1664525u;
    v ^= v >> 16u;
    return v;
}
float hash(ivec2 c, int s) { return float(pcg2d(uvec2(c) + uvec2(uint(s) * 0x9E3779B9u, uint(s) * 0x85EBCA6Bu)).x >> 8) / 16777216.0; }
vec2 hash2(ivec2 c, int s) { uvec2 u = pcg2d(uvec2(c) + uvec2(uint(s) * 0x9E3779B9u, uint(s) * 0x85EBCA6Bu)); return vec2(u >> 8) / 16777216.0; }

float vnoise(vec2 x) {
    vec2 fl = floor(x), f = x - fl;
    ivec2 i = ivec2(fl);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash(i, 0), b = hash(i + ivec2(1, 0), 0), c = hash(i + ivec2(0, 1), 0), d = hash(i + ivec2(1, 1), 0);
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}
vec3 vnoised(vec2 x) {
    vec2 fl = floor(x), f = x - fl;
    ivec2 i = ivec2(fl);
    vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    vec2 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    float a = hash(i, 0), b = hash(i + ivec2(1, 0), 0), c = hash(i + ivec2(0, 1), 0), d = hash(i + ivec2(1, 1), 0);
    float k1 = b - a, k2 = c - a, k4 = a - b - c + d;
    return vec3(a + k1 * u.x + k2 * u.y + k4 * u.x * u.y, du * vec2(k1 + k4 * u.y, k2 + k4 * u.x));
}
const mat2 M2 = mat2(1.6, 1.2, -1.2, 1.6);
float fbm(vec2 p, int oct) {
    float s = 0.0, a = 0.5;
    for (int i = 0; i < oct; i++) { s += a * vnoise(p); p = M2 * p + vec2(13.7, -7.3); a *= 0.5; }
    return s;
}
// Value-noise fbm whose higher octaves fade on steep ground (a cheap look of erosion).
float erosion(vec2 p, int oct) {
    float s = 0.0, a = 0.5;
    vec2 d = vec2(0.0);
    for (int i = 0; i < oct; i++) {
        vec3 n = vnoised(p);
        d += n.yz;
        s += a * n.x / (1.0 + dot(d, d));
        a *= 0.5;
        p = M2 * p + vec2(13.7, -7.3);
    }
    return s;
}

// ---- the valley floor and the river ----------------------------------------------------------
float riverX(float z) { return 210.0 + 0.085 * z + 150.0 * sin(z / 820.0 + 0.4) + 55.0 * sin(z / 300.0 + 1.3); }
float riverDist(vec2 p) {
    float s = 0.085 + 150.0 / 820.0 * cos(p.y / 820.0 + 0.4) + 55.0 / 300.0 * cos(p.y / 300.0 + 1.3);
    return abs(p.x - riverX(p.y)) / sqrt(1.0 + s * s);
}
float floorBase(vec2 p, float r) {
    return 1.0 + 2.2 * fbm(p / 350.0, 3) + 6.0 * vnoise(p / 2400.0) + 30.0 * smoothstep(2500.0, 9000.0, r);
}
float floorH(vec2 p, float r, out float water, out float bed) {
    float base = floorBase(p, r);
    float d = riverDist(p);
    bed = smoothstep(44.0, 32.0, d);
    float h = mix(base, base - 3.6 + 0.35 * vnoise(p / 23.0), bed);
    h += 3.0 * exp(-sq((d - 49.0) / 5.0)) * (1.0 - bed);         // levees
    water = smoothstep(17.0, 13.0, d + 8.0 * (vnoise(p / 90.0) - 0.5));
    return mix(h, base - 3.9, water);                              // the water surface
}

// ---- the lookout: a cliff edge in front, the wooded hill rising behind ------------------------
// To the right (azimuth ~38..75 degrees) the lookout ends in a sheer drop to the valley floor with no
// trees on it: the right edge of the importer's view C (100 degrees) then shows only far ground, so the
// near layers stop inside C and the side screen of the L2 layout never sees their plates' edges.
float rightDrop(vec2 p) {
    float az = degrees(atan(p.x, -p.y));
    return smoothstep(34.0, 40.0, az) * smoothstep(80.0, 72.0, az);
}
float nearHillSmooth(vec2 p, float r) {
    float c = -p.y / max(r, 1e-3);
    float yP = EYE_Y - 1.6;
    float front = yP - 15.0 * smoothstep(0.8, 7.5, r) - 0.30 * max(r - 7.5, 0.0) - 0.28 * max(r - 40.0, 0.0);
    front = mix(front, yP - 95.0 * smoothstep(1.2, 5.5, r), rightDrop(p));
    float back = yP + 170.0 * (1.0 - exp(-max(r - 8.0, 0.0) / 450.0));
    return mix(back, front, smoothstep(-0.35, 0.45, c));
}
float nearHill(vec2 p, float r) {
    float h = nearHillSmooth(p, r);
    if (r < 400.0) h += 1.5 * (fbm(p / 11.0, 3) - 0.5) * smoothstep(2.0, 8.0, r);
    return h;
}

// ---- mountains ---------------------------------------------------------------------------------
float volcano(vec2 p, out float gully) {
    gully = 0.0;
    vec2 q = p - VOLC;
    float rv = length(q);
    if (rv > 14300.0) return 0.0;
    float th = atan(q.y, q.x);
    vec2 cs = vec2(cos(th), sin(th));
    float rr = rv * (1.0 + 0.035 * sin(th * 2.0 + 0.7) + 0.02 * sin(th * 3.0 + 2.0));
    float top = sqrt(rr * rr + 300.0 * 300.0) - 300.0;            // a rounded, flattish summit
    float h = VOLC_H * pow(clamp(1.0 - top / 13800.0, 0.0, 1.0), 2.6);
    h += 24.0 * (vnoise(cs * 4.0 + 3.0) - 0.5) * exp(-sq(rv / 700.0)); // the crater rim's bumps
    // Radial gullies: narrow lines of the zero set of an angular noise, deepest on the upper slopes.
    float g1 = vnoise(cs * 11.0 + vec2(rv / 3000.0, 0.0));
    float g2 = vnoise(cs * 29.0 + vec2(5.0, rv / 1300.0));
    float line = abs(2.0 * (0.62 * g1 + 0.38 * g2) - 1.0);
    gully = (1.0 - smoothstep(0.0, 0.28, line)) * smoothstep(150.0, 1100.0, rv) * smoothstep(9500.0, 2500.0, rv);
    h -= 110.0 * gully;
    h += 30.0 * (fbm(p / 420.0, 5) - 0.5) * smoothstep(400.0, 3000.0, rv);
    return h;
}
float leftRidges(vec2 p, float r, float az) {
    float m = smoothstep(1700.0, 2700.0, r) * smoothstep(-4.0, -22.0, az) * smoothstep(-150.0, -120.0, az);
    if (m <= 0.0) return 0.0;
    float amp = mix(330.0, 1150.0, smoothstep(2300.0, 9500.0, r));
    amp *= 1.0 - 0.65 * exp(-sq((az - SUN_AZ) / 16.0));    // a saddle the rising sun shines through
    return m * amp * smoothstep(0.12, 0.78, erosion(p / 2400.0 + vec2(3.7, 11.2), 7));
}
float rightHills(vec2 p, float r, float az) {
    float m = smoothstep(2300.0, 3500.0, r) * smoothstep(9500.0, 7000.0, r) * smoothstep(26.0, 44.0, az) * smoothstep(150.0, 120.0, az);
    if (m <= 0.0) return 0.0;
    return m * 420.0 * smoothstep(0.15, 0.8, erosion(p / 1900.0 + vec2(-5.1, 2.3), 6));
}
float backHills(vec2 p, float r, float az) {
    float m = smoothstep(105.0, 135.0, abs(az)) * smoothstep(500.0, 1400.0, r);
    if (m <= 0.0) return 0.0;
    return m * 380.0 * smoothstep(0.1, 0.8, erosion(p / 1600.0 + vec2(8.3, -1.9), 6));
}
float farRanges(vec2 p, float r) {
    float m = smoothstep(16000.0, 23000.0, r);
    if (m <= 0.0) return 0.0;
    return m * 2100.0 * smoothstep(0.18, 0.85, erosion(p / 7000.0 + vec2(1.3, 6.1), 6));
}

struct Gnd { float h, fl, water, bed, gully, above, r, az, hAbs, volc, mtn; };

Gnd ground(vec2 p) {
    Gnd g;
    g.r = length(p);
    g.az = degrees(atan(p.x, -p.y));
    g.fl = floorH(p, g.r, g.water, g.bed);
    g.volc = volcano(p, g.gully);
    g.mtn = leftRidges(p, g.r, g.az) + rightHills(p, g.r, g.az) + backHills(p, g.r, g.az) + farRanges(p, g.r);
    float rise = g.volc + g.mtn;
    float h = smax(g.fl + rise, nearHill(p, g.r), 6.0);
    float lift = h - g.fl;                                   // above the valley floor (mountains, the hill)
    g.water *= smoothstep(1.5, 0.3, lift);
    g.bed *= smoothstep(1.5, 0.3, lift);
    g.above = lift;
    g.hAbs = h;
    g.h = h - g.r * g.r / (2.0 * R_EFF);                     // the Earth's curvature
    return g;
}

// ---- the town ----------------------------------------------------------------------------------
const float VANG = 0.21;                                     // the street grid follows the valley
mat2 vrot() { return mat2(cos(VANG), sin(VANG), -sin(VANG), cos(VANG)); }
const float BCELL = 12.0;

float townDensity(vec2 p, float r) {
    if (r < 230.0 || r > 4500.0) return 0.0;
    vec2 a = mat2(cos(0.25), sin(0.25), -sin(0.25), cos(0.25)) * (p - vec2(140.0, -1400.0));
    float core = exp(-dot(a / vec2(950.0, 600.0), a / vec2(950.0, 600.0)));
    vec2 b = p - vec2(-330.0, -2650.0);
    float west = 0.7 * exp(-dot(b / vec2(560.0, 400.0), b / vec2(560.0, 400.0)));
    vec2 c = p - vec2(480.0, -640.0);
    float east = 0.8 * exp(-dot(c / vec2(430.0, 300.0), c / vec2(430.0, 300.0)));
    float d = max(core, max(west, east)) * (0.75 + 0.5 * vnoise(p / 240.0));
    d *= mix(smoothstep(0.30, 0.50, vnoise(p / 420.0 + 9.0)), 1.0, smoothstep(0.55, 0.85, core)); // fields between the quarters
    d *= smoothstep(52.0, 70.0, riverDist(p));
    d *= smoothstep(260.0, 400.0, r);
    return clamp(d, 0.0, 1.0);
}

// Roof height of the building covering p (or -1e9). info: id, type (1 house, 2 apartments, 3 shop), floors;
// geo: position in the footprint and its half size.
float buildingH(vec2 p, float gh, out vec3 info, out vec4 geo) {
    info = vec3(0.0);
    geo = vec4(0.0);
    vec2 q = vrot() * p;
    vec2 cf = floor(q / BCELL);
    ivec2 ci = ivec2(cf);
    int mx = ((ci.x % 8) + 8) % 8, mz = ((ci.y % 5) + 5) % 5;
    if (mx == 0 || mz == 0) return -1e9;                     // streets
    vec2 cc = (cf + 0.5) * BCELL;
    vec2 pc = transpose(vrot()) * cc;
    float dens = townDensity(pc, length(pc));
    if (hash(ci, 31) >= dens) return -1e9;                   // an empty lot
    bool apt = hash(ci, 32) < 0.11 * smoothstep(0.45, 0.9, dens);
    bool shop = !apt && hash(ci, 38) < 0.12;
    vec2 hsz = apt ? vec2(5.3, 4.3 + 0.9 * hash(ci, 33)) : vec2(2.9 + 1.9 * hash(ci, 33), 2.6 + 1.5 * hash(ci, 34));
    if (shop) hsz = vec2(4.6, 4.0 + 1.0 * hash(ci, 34));
    vec2 slack = max(vec2(BCELL * 0.5) - hsz - 0.6, vec2(0.0));
    vec2 l = q - cc - (hash2(ci, 35) * 2.0 - 1.0) * slack;
    vec2 a = abs(l);
    if (a.x > hsz.x || a.y > hsz.y) return -1e9;
    geo = vec4(l, hsz);
    float id = hash(ci, 39);
    if (apt) {
        float floors = 4.0 + floor(7.0 * hash(ci, 37));
        info = vec3(id, 2.0, floors);
        return gh + floors * 2.9 + 1.0 + 0.6 * step(hsz.x - 0.3, a.x) * 0.0;
    }
    if (shop) {
        float floors = 1.0 + floor(2.0 * hash(ci, 37));
        info = vec3(id, 3.0, floors);
        return gh + floors * 3.6 + 0.5;
    }
    float eaves = hash(ci, 37) < 0.25 ? 3.1 : 5.8;
    float roof = hash(ci, 36) < 0.55 ? 0.52 * (hsz.y - a.y) : 0.5 * min(hsz.x - a.x, hsz.y - a.y); // gable or hipped
    info = vec3(id, 1.0, eaves < 4.0 ? 1.0 : 2.0);
    return gh + eaves + roof;
}

// ---- forest ------------------------------------------------------------------------------------
float forestDensity(vec2 p, Gnd g, float town) {
    // forest on the ridges and hills, and on the volcano's slopes above its gentle foot
    float slope = max(smoothstep(6.0, 35.0, g.mtn), smoothstep(250.0, 450.0, g.volc + 120.0 * (vnoise(p / 1500.0) - 0.5)));
    float treeline = smoothstep(1750.0, 1450.0, g.hAbs + 220.0 * (vnoise(p / 900.0) - 0.5));
    float farWoods = 0.13 * smoothstep(2500.0, 5000.0, g.r);  // the far valley: woods between the fields
    float groves = smoothstep(0.64 - farWoods, 0.72 - farWoods, fbm(p / 420.0 + 7.0, 3)) * (1.0 - smoothstep(0.03, 0.2, town)) * smoothstep(60.0, 20.0, g.volc + g.mtn);
    float rd = riverDist(p);
    float banks = 0.55 * smoothstep(64.0, 56.0, rd) * smoothstep(51.0, 55.0, rd) * (1.0 - town);
    float d = max(slope * treeline, max(groves, banks));
    d = max(d, 0.03 * town);                                 // garden trees
    d *= (1.0 - g.water) * (1.0 - smoothstep(0.2, 0.6, g.bed));
    d = max(d, smoothstep(170.0, 130.0, g.r));               // the lookout's hill is wooded
    d *= 1.0 - rightDrop(p) * smoothstep(240.0, 200.0, g.r); // but not below the drop on the right
    return d * smoothstep(8.5, 9.5, g.r);
}

// The near trees (within ~85 m) are real 3D shapes, placed for the composition: their tops follow a
// line of elevation that is low in front (the town shows over it) and rises to the sides.
const float NCELL = 4.6;
const float NEAR_R = 86.0;                                   // the shell the 3D trees live in
float canopyLineDeg(float az) {
    float a = abs(az - 4.0);
    return mix(-13.0, -4.5, smoothstep(8.0, 46.0, a)) + 12.0 * smoothstep(52.0, 95.0, a);
}
float frontWeight(vec2 p) { return smoothstep(118.0, 98.0, abs(degrees(atan(p.x, -p.y)))); }
struct Tree { vec2 c; float base, top, R, kind, seed; };  // kind 0 conifer, 1 broadleaf, 2 autumn broadleaf

bool nearTree(ivec2 ci, out Tree t) {
    t = Tree(vec2(0.0), 0.0, 0.0, 0.0, 0.0, 0.0);
    if (hash(ci, 12) > 0.93) return false;
    t.c = (vec2(ci) + 0.15 + 0.7 * hash2(ci, 11)) * NCELL;
    float rc = length(t.c);
    if (rc > 80.0) return false;
    float az = degrees(atan(t.c.x, -t.c.y));
    float front = smoothstep(118.0, 98.0, abs(az));
    if (rightDrop(t.c) > 0.02) return false;
    float k = hash(ci, 15);
    t.kind = k < mix(0.42, 0.30, front) ? 0.0 : (k < 0.66 ? 1.0 : 2.0);
    t.R = t.kind < 0.5 ? 2.3 + 1.0 * hash(ci, 16) : 2.5 + 1.6 * hash(ci, 16);
    if (rc - 1.15 * t.R < mix(5.0, 9.6, front)) return false; // the lookout's clearing and the cliff edge stay open
    t.base = nearHillSmooth(t.c, rc);
    float hs = hash(ci, 13);
    float natural = t.base + 13.0 + 8.0 * hs;
    float designed = EYE_Y + rc * tan(radians(canopyLineDeg(az) + 3.2 * (hs - 0.5) - (t.kind < 0.5 ? 1.2 : 0.0))) + (hash(ci, 14) < 0.05 ? 2.0 : 0.0);
    t.top = clamp(mix(natural, designed, front * smoothstep(72.0, 50.0, rc)), t.base + 7.0, t.base + 27.0);
    t.seed = hash(ci, 17);
    return true;
}

// Shrubs and young trees under the near trees (a heightfield part).
float nearShrubs(vec2 p, float r) {
    float rmin = mix(5.0, 10.5, frontWeight(p));
    return nearHillSmooth(p, r) + mix(-3.0, 1.8 + 1.6 * vnoise(p / 1.7), smoothstep(rmin, rmin + 2.0, r));
}

uvec3 pcg3d(uvec3 v) {
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    return v;
}
float hash3(ivec3 c) { return float(pcg3d(uvec3(c)).x >> 8) / 16777216.0; }
float vnoise3(vec3 x) {
    vec3 fl = floor(x), f = x - fl;
    ivec3 i = ivec3(fl);
    vec3 u = f * f * (3.0 - 2.0 * f);
    float a = hash3(i), b = hash3(i + ivec3(1, 0, 0)), c = hash3(i + ivec3(0, 1, 0)), d = hash3(i + ivec3(1, 1, 0));
    float e = hash3(i + ivec3(0, 0, 1)), f1 = hash3(i + ivec3(1, 0, 1)), g = hash3(i + ivec3(0, 1, 1)), h = hash3(i + ivec3(1, 1, 1));
    return mix(mix(mix(a, b, u.x), mix(c, d, u.x), u.y), mix(mix(e, f1, u.x), mix(g, h, u.x), u.y), u.z);
}
// Cellular noise: distances to the nearest two feature points, the offset to the nearest and its id.
vec2 worley3(vec3 p, out vec3 toNearest, out float id) {
    ivec3 i = ivec3(floor(p));
    vec3 f = p - floor(p);
    float f1 = 9.0, f2 = 9.0;
    toNearest = vec3(0.0);
    id = 0.0;
    for (int z = -1; z <= 1; z++)
        for (int y = -1; y <= 1; y++)
            for (int x = -1; x <= 1; x++) {
                ivec3 c = i + ivec3(x, y, z);
                uvec3 u = pcg3d(uvec3(c) + 977u);
                vec3 o = vec3(x, y, z) + vec3(u >> 8) / 16777216.0 - f;
                float d = dot(o, o);
                if (d < f1) { f2 = f1; f1 = d; toNearest = o; id = float(u.y >> 8) / 16777216.0; }
                else if (d < f2) f2 = d;
            }
    return sqrt(vec2(f1, f2));
}
float smin(float a, float b, float k) { float h = clamp(0.5 + 0.5 * (b - a) / k, 0.0, 1.0); return mix(b, a, h) - k * h * (1.0 - h); }

// Distance to one tree's crown (undisplaced) and trunk. trunk: 1 when the trunk is the nearer part.
float treeShape(vec3 p, Tree t, out float trunk) {
    vec3 q = vec3(p.x - t.c.x, p.y, p.z - t.c.y);
    float height = t.top - t.base;
    float crown, crownBase;
    if (t.kind < 0.5) {
        // conifer (sugi, hinoki): a narrow cone with whorls of branches
        float Lc = 0.78 * height;
        float k = max(t.R / Lc, 0.27);
        float y = t.top - q.y;                               // depth below the apex
        float tier = fract(y / 1.5 + t.seed * 3.0);
        float rad = k * clamp(y, 0.0, Lc) * (0.9 + 0.22 * smoothstep(0.0, 0.8, tier) * smoothstep(1.0, 0.8, tier) * smoothstep(0.8, 3.0, y));
        crown = max((length(q.xz) - rad) / sqrt(1.0 + k * k), max(-y, y - Lc));
        crownBase = t.top - Lc;
    } else {
        // broadleaf: a few overlapping lobes
        float Hc = max(0.62 * height, 5.0);
        crown = 1e9;
        ivec2 s = ivec2(int(t.seed * 9973.0), 7);
        for (int i = 0; i < 4; i++) {
            vec3 h = vec3(hash(s, 80 + i), hash(s, 90 + i), hash(s, 100 + i));
            vec3 o = vec3((h.x - 0.5) * 1.15 * t.R, t.top - Hc * (0.32 + 0.3 * h.y), (h.z - 0.5) * 1.15 * t.R);
            float rr = t.R * (0.58 + 0.18 * hash(s, 110 + i));
            crown = smin(crown, length((q - o) * vec3(1.0, 1.15, 1.0)) - rr, 0.9);
        }
        crownBase = t.top - Hc;
    }
    float tr = max(length(q.xz) - (0.10 + 0.012 * height) * (1.0 + 0.6 * smoothstep(t.base + 1.0, t.base, q.y)), max(q.y - crownBase - 1.5, t.base - 1.0 - q.y));
    trunk = tr < crown ? 1.0 : 0.0;
    return min(crown, tr);
}

// The near trees: distance (with leaf clusters), and info: kind (3 trunk), seed, undisplaced distance, cluster noise.
float treesSDF(vec3 p, out vec4 info) {
    info = vec4(0.0);
    ivec2 ci = ivec2(floor(p.xz / NCELL));
    float best = 1e9;
    for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++) {
            Tree t;
            if (!nearTree(ci + ivec2(i, j), t)) continue;
            float trunk;
            float d = treeShape(p, t, trunk);
            if (d < best) {
                best = d;
                info = vec4(trunk > 0.5 ? 3.0 : t.kind, t.seed, d, 0.0);
            }
        }
    if (best < 1.6 && info.x < 2.5) {
        // leaf clusters: a displaced surface (finer leaves only bend the normal)
        float n = 0.62 * vnoise3(p * 1.25) + 0.38 * vnoise3(p * 2.9 + 17.0);
        info.w = n;
        best -= (info.x < 0.5 ? 0.42 : 1.05) * (n - 0.45);
    }
    return best;
}
float treesSDFonly(vec3 p) { vec4 i; return treesSDF(p, i); }

float marchTrees(vec3 ro, vec3 rd, float tMax) {
    float t = 0.0;
    for (int i = 0; i < 320; i++) {
        vec3 p = ro + rd * t;
        if (t > tMax || (dot(p.xz, p.xz) > NEAR_R * NEAR_R && dot(p.xz, rd.xz) > 0.0) || (p.y > EYE_Y + 45.0 && rd.y > 0.0)) return -1.0;
        float d = treesSDFonly(p);
        if (d < 0.002 + 0.0007 * t) return t;
        t += clamp(0.55 * d, 0.004 + 0.0004 * t, 2.5);
    }
    return -1.0;
}
vec3 treesNormal(vec3 p, float t) {
    float e = 0.004 + 0.0006 * t;
    const vec2 k = vec2(1.0, -1.0);
    return normalize(k.xyy * treesSDFonly(p + k.xyy * e) + k.yyx * treesSDFonly(p + k.yyx * e) + k.yxy * treesSDFonly(p + k.yxy * e) + k.xxx * treesSDFonly(p + k.xxx * e));
}
// Soft shadow of the near trees toward the sun.
float treesShadow(vec3 p, vec3 L) {
    if (dot(p.xz, p.xz) > sq(NEAR_R + 40.0)) return 1.0;
    float res = 1.0, t = 0.03 + 0.05 * gJitter;
    for (int i = 0; i < 90; i++) {
        vec3 q = p + L * t;
        if ((dot(q.xz, q.xz) > NEAR_R * NEAR_R && dot(q.xz, L.xz) > 0.0) || q.y > EYE_Y + 45.0) break;
        float d = treesSDFonly(q);
        res = min(res, 5.0 * d / t);
        if (res < 0.01) return 0.0;
        t += clamp(0.6 * d, 0.03, 2.0) * (0.75 + 0.5 * fract(gJitter + float(i) * 0.618));
    }
    return clamp(res, 0.0, 1.0);
}

// The rest of the forest: crowns on a 5.5 m grid relative to the ground, smooth beyond ~3.5 km.
const float MCELL = 5.5;
float midCanopy(vec2 p, float F, float conifer, float autumn, float detail, out vec4 info) {
    ivec2 ci = ivec2(floor(p / MCELL));
    float best = mix(-5.0, 5.5 + 2.0 * vnoise(p / 3.0), smoothstep(0.35, 0.7, F));
    info = vec4(3.0, 0.0, 0.0, 8.0);
    for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++) {
            ivec2 c = ci + ivec2(i, j);
            if (hash(c, 21) > F) continue;
            vec2 cc = (vec2(c) + 0.2 + 0.6 * hash2(c, 22)) * MCELL;
            float R = 2.2 + 1.4 * hash(c, 23);
            float H = (12.0 + 9.0 * hash(c, 24)) * mix(0.45, 1.0, smoothstep(0.3, 0.7, F)); // lone trees are smaller
            float d = length(p - cc);
            float h, kind;
            if (hash(c, 25) < conifer) {
                h = H - 2.6 * min(d, 0.85 * R) - 5.0 * max(d - 0.85 * R, 0.0);
                kind = 0.0;
            } else {
                float rr = min(d / R, 1.0);
                h = H - 0.9 * R * (1.0 - sqrt(1.0 - rr * rr)) - 4.5 * max(d - R, 0.0);
                kind = hash(c, 26) < autumn ? 2.0 : 1.0;
            }
            if (h > best) {
                best = h;
                info = vec4(kind, hash(c, 27), 0.0, H - h);
            }
        }
    return best + detail * 0.6 * (vnoise(p * 1.1) - 0.5);
}
float coniferShare(vec2 p, Gnd g) { return (0.25 + 0.6 * smoothstep(0.4, 0.62, vnoise(p / 350.0 + 4.0))) * mix(0.3, 1.0, smoothstep(10.0, 40.0, g.above)); }
float autumnShare(Gnd g, vec2 p) { return (0.35 + 0.4 * vnoise(p / 500.0)) * smoothstep(1500.0, 900.0, g.hAbs); }

float canopyH(vec2 p, Gnd g, float F, float detail, out vec4 info, out bool near) {
    float best = -1e9;
    near = false;
    info = vec4(3.0, 0.0, 0.0, 0.0);
    if (g.r < NEAR_R) {
        best = nearShrubs(p, g.r);
        info = vec4(3.0, 0.5, 0.0, 2.0);
        near = true;
    }
    if (g.r > 78.0 && F > 0.01) {
        vec4 mi = vec4(1.0, 0.5, 0.0, 0.0);
        float sm = F * (12.5 + 3.0 * (vnoise(p / 6.5) - 0.5) * smoothstep(9000.0, 3500.0, g.r)) - 6.0 * (1.0 - smoothstep(0.2, 0.5, F));
        float rel = sm;
        if (g.r < 3500.0) rel = mix(midCanopy(p, F, coniferShare(p, g), autumnShare(g, p), detail, mi), sm, smoothstep(2800.0, 3500.0, g.r));
        if (g.h + rel > best) {
            best = g.h + rel;
            info = mi;
            near = false;
        }
    }
    return best;
}

// ---- the whole heightfield ---------------------------------------------------------------------
// The height under p.xz. bounded: above everything that can stand on the ground (36 m) the
// ground + 36 m is returned instead, a lower bound that keeps the march safe and cheap.
float mapH(vec3 p, float detail, bool bounded) {
    Gnd g = ground(p.xz);
    if (bounded && p.y > g.h + 36.0) return g.h + 36.0;
    float h = g.h;
    float town = townDensity(p.xz, g.r) * smoothstep(25.0, 8.0, g.above);
    float F = forestDensity(p.xz, g, town);
    vec4 ci;
    bool nr;
    h = max(h, canopyH(p.xz, g, F, detail, ci, nr));
    if (town > 0.01) {
        vec3 bi;
        vec4 geo;
        h = max(h, buildingH(p.xz, g.h, bi, geo));
    }
    return h;
}
float detailAt(float t) { return smoothstep(260.0, 40.0, t); }

float march(vec3 ro, vec3 rd, out bool hit) {
    hit = false;
    float t = 0.02, tPrev = 0.02;
    for (int i = 0; i < 2400; i++) {
        vec3 p = ro + rd * t;
        if ((rd.y >= 0.0 && p.y > H_TOP) || t > 160000.0) return -1.0;
        float dh = p.y - mapH(p, detailAt(t), true);
        if (dh < 0.0) {
            float a = tPrev, b = t;
            for (int k = 0; k < 12; k++) {
                float m = 0.5 * (a + b);
                vec3 q = ro + rd * m;
                if (q.y - mapH(q, detailAt(m), true) < 0.0) b = m; else a = m;
            }
            hit = true;
            return 0.5 * (a + b);
        }
        tPrev = t;
        t += max(0.45 * dh, 0.0008 * t + 0.004);
    }
    hit = true; // out of steps while still grazing the ground: take where it got to
    return t;
}

// ---- atmosphere: single scattering, Rayleigh + Mie (a hazy morning) -----------------------------
const float RP = 6371e3, RA = 6471e3;
const vec3 BETA_R = vec3(5.8e-6, 13.5e-6, 33.1e-6);
const float BETA_M = 9e-6;
const float HR = 8000.0, HM = 1200.0;
const vec3 BETA_O = vec3(0.650e-6, 1.881e-6, 0.085e-6); // ozone absorption: the blue of the dawn sky

vec3 planetPos(vec3 p) { return vec3(p.x, p.y + RP, p.z); }
vec2 raySphere(vec3 o, vec3 d, float R) {
    float b = dot(o, d), c = dot(o, o) - R * R, disc = b * b - c;
    if (disc < 0.0) return vec2(-1e30);                     // no hit (not "ahead")
    float s = sqrt(disc);
    return vec2(-b - s, -b + s);
}
vec3 densityAt(vec3 q) {
    float h = max(length(q) - RP, 0.0);
    return vec3(exp(-h / vec2(HR, HM)), max(1.0 - abs(h - 25000.0) / 15000.0, 0.0));
}
vec3 extinction(vec3 od) { return BETA_R * od.x + BETA_M * 1.11 * od.y + BETA_O * od.z; }

// Optical depth from q (planet-centred) to the sun; samples crowd near q, where the air is dense.
vec3 opticalToSun(vec3 q, vec3 L) {
    if (raySphere(q, L, RP).x > 0.0) return vec3(1e12);
    float len = raySphere(q, L, RA).y;
    vec3 od = vec3(0.0);
    float prev = 0.0;
    for (int i = 0; i < 12; i++) {
        float f = (float(i) + 1.0) / 12.0;
        float t1 = len * f * f;
        od += densityAt(q + L * (0.5 * (prev + t1))) * (t1 - prev);
        prev = t1;
    }
    return od;
}
vec3 sunlightAt(vec3 p) { return SUN_I * exp(-extinction(opticalToSun(planetPos(p), sunDir()))); }

float phaseR(float mu) { return 3.0 / (16.0 * PI) * (1.0 + mu * mu); }
float phaseM(float mu, float g) {
    float g2 = g * g;
    return 3.0 / (8.0 * PI) * ((1.0 - g2) * (1.0 + mu * mu)) / ((2.0 + g2) * pow(max(1.0 + g2 - 2.0 * g * mu, 1e-4), 1.5));
}

void scatter(vec3 ro, vec3 rd, float tEnd, int n, out vec3 inscat, out vec3 trans) {
    vec3 o = planetPos(ro);
    vec3 L = sunDir();
    float mu = dot(rd, L);
    vec3 od = vec3(0.0);
    vec3 sR = vec3(0.0), sM = vec3(0.0);
    float prev = 0.0;
    for (int i = 0; i < n; i++) {
        float f = (float(i) + 1.0) / float(n);
        float t1 = tEnd * f * f;
        float ds = t1 - prev;
        vec3 q = o + rd * (0.5 * (prev + t1));
        prev = t1;
        vec3 d = densityAt(q) * ds;
        vec3 att = exp(-extinction(od + 0.5 * d + opticalToSun(q, L)));
        sR += d.x * att;
        sM += d.y * att;
        od += d;
    }
    inscat = SUN_I * (sR * BETA_R * phaseR(mu) + sM * BETA_M * phaseM(mu, 0.76));
    trans = exp(-extinction(od));
}
float skyLength(vec3 rd) {
    vec3 o = planetPos(EYE);
    vec2 pl = raySphere(o, rd, RP);
    return pl.x > 0.0 ? pl.x : raySphere(o, rd, RA).y;
}

// ---- clouds -------------------------------------------------------------------------------------
// Soft altocumulus at 3.6 km lit by the low sun, and thin cirrus at 8.5 km.
vec4 altocumulus(vec3 rd, out float tc) {
    tc = -1.0;
    if (rd.y < 0.012) return vec4(0.0);
    tc = (3600.0 - EYE.y) / rd.y;
    vec2 p = rd.xz * tc;
    vec2 q = p / 6500.0 + vec2(3.0, 1.0);
    float w = fbm(q * 0.55 + vec2(2.0, 7.0), 4);
    float n = fbm(q + 1.2 * vec2(w, -w), 6) + 0.10 * (vnoise(p / 300.0) - 0.5) + 0.05 * (vnoise(p / 120.0) - 0.5);
    // fewer clouds low over the volcano, a clear band above the horizon
    float az = degrees(atan(rd.x, -rd.z));
    float cov = 0.55 + 0.06 * exp(-sq((az - 16.0) / 25.0)) * smoothstep(0.45, 0.1, rd.y);
    float dens = smoothstep(cov, cov + 0.16, n) * smoothstep(0.012, 0.06, rd.y) * smoothstep(120000.0, 50000.0, tc);
    float thick = smoothstep(cov + 0.03, cov + 0.3, n);
    vec3 L = sunDir();
    // the side of each puff toward the sun is lit, the far side and the thick middle shaded
    float n2 = fbm(q + 1.2 * vec2(w, -w) + normalize(L.xz) * 0.05, 6);
    float lit = clamp(0.5 + (n - n2) * 7.0, 0.0, 1.0);
    vec3 sunAt = sunlightAt(vec3(p.x, 3600.0, p.y));
    float mu = dot(rd, L);
    vec3 col = sunAt * (0.01 + 0.11 * lit * (1.0 - 0.6 * thick) + 0.40 * phaseM(mu, 0.6) * (1.0 - 0.7 * thick))
             + uAmbient / PI * (0.46 - 0.26 * thick) * vec3(0.86, 0.86, 1.0);
    return vec4(col, dens * 0.85);
}
vec4 cirrus(vec3 rd, out float tc) {
    tc = -1.0;
    if (rd.y < 0.02) return vec4(0.0);
    tc = (8500.0 - EYE.y) / rd.y;
    vec2 p = rd.xz * tc;
    vec2 q = mat2(cos(0.6), sin(0.6), -sin(0.6), cos(0.6)) * p / vec2(14000.0, 3200.0);
    float n = fbm(q + vec2(0.3 * fbm(q * 2.0, 3), 0.0), 6);
    float a = smoothstep(0.52, 0.80, n) * smoothstep(0.35, 0.65, vnoise(q * 3.0)) * smoothstep(0.02, 0.15, rd.y) * smoothstep(250000.0, 90000.0, tc) * 0.35;
    vec3 sunAt = sunlightAt(vec3(p.x, 8500.0, p.y));
    float mu = dot(rd, sunDir());
    vec3 col = sunAt * (0.05 + 0.4 * phaseM(mu, 0.7)) + uAmbient / PI * 0.45;
    return vec4(col, a);
}

vec3 skyColour(vec3 rd, bool withSun) {
    vec3 ins, tr;
    scatter(EYE, rd, skyLength(rd), 24, ins, tr);
    vec3 col = ins;
    float mu = dot(rd, sunDir());
    if (withSun && mu > cos(radians(0.27))) {
        float x = acos(clamp(mu, -1.0, 1.0)) / radians(0.27);
        col += tr * SUN_I * 2500.0 * (0.6 + 0.4 * sqrt(max(1.0 - x * x, 0.0)));
    }
    float tc;
    vec4 ci = cirrus(rd, tc);
    if (ci.a > 0.0) {
        vec3 i2, t2;
        scatter(EYE, rd, tc, 12, i2, t2);
        col = mix(col, ci.rgb * t2 + i2, ci.a);
    }
    vec4 ac = altocumulus(rd, tc);
    if (ac.a > 0.0) {
        vec3 i2, t2;
        scatter(EYE, rd, tc, 12, i2, t2);
        col = mix(col, ac.rgb * t2 + i2, ac.a);
    }
    return col;
}

vec3 ambientIrradiance() {
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 24; j++) {
            float u = (float(i) + 0.5) / 8.0;
            float se = sqrt(u), ce = sqrt(1.0 - u);           // cosine-weighted elevations
            float a = (float(j) + 0.5) / 24.0 * 2.0 * PI;
            vec3 d = vec3(ce * sin(a), se, -ce * cos(a));
            vec3 ins, tr;
            scatter(EYE, d, skyLength(d), 16, ins, tr);
            sum += ins;
        }
    return sum / 192.0 * PI;
}

// ---- valley mist --------------------------------------------------------------------------------
float sunVisCoarse(vec3 p, vec3 L) {
    float t = 30.0, res = 1.0;
    for (int i = 0; i < 9; i++) {
        vec3 q = p + L * t;
        if (q.y > 1300.0) break;
        float dh = q.y - ground(q.xz).h;
        res = min(res, 8.0 * dh / t);
        if (res <= 0.0) return 0.0;
        t *= 1.9;
    }
    return clamp(res, 0.0, 1.0);
}
float mistDensity(vec3 p) {
    float r = length(p.xz);
    float fl = floorBase(p.xz, r) - r * r / (2.0 * R_EFF);
    float hgt = p.y - fl;
    float layer = exp(-max(hgt - 6.0, 0.0) / 22.0);
    float patches = smoothstep(0.42, 0.80, fbm(p.xz / 650.0 + vec2(4.0, 9.0), 5));
    float far = 0.25 + 0.45 * smoothstep(1500.0, 5500.0, r);
    float river = 0.8 * smoothstep(160.0, 30.0, riverDist(p.xz)) * smoothstep(400.0, 900.0, r);
    return (patches * far + river) * layer / 900.0 + exp(-max(hgt, 0.0) / 120.0) / 25000.0;
}
vec3 applyMist(vec3 col, vec3 rd, float tEnd, float jitter) {
    float tTop = rd.y > 0.0 ? (220.0 - EYE_Y) / rd.y : 1e9;
    float tB = min(min(tEnd, tTop), 40000.0), tA = 5.0;
    if (tB <= tA) return col;
    vec3 L = sunDir();
    float mu = dot(rd, L);
    float ph = mix(phaseM(mu, 0.55), 1.0 / (4.0 * PI), 0.35);
    vec3 sunAt = sunlightAt(vec3(0.0, 40.0, -1500.0));
    vec3 amb = uAmbient / PI * 1.1;
    float T = 1.0;
    vec3 acc = vec3(0.0);
    float prev = tA;
    const int N = 14;
    for (int i = 0; i < N; i++) {
        float t1 = tA * pow(tB / tA, (float(i) + 1.0) / float(N));
        float ds = t1 - prev;
        vec3 p = EYE + rd * mix(prev, t1, jitter);
        prev = t1;
        float s = mistDensity(p);
        if (s < 1e-7) continue;
        float dT = exp(-s * ds);
        acc += T * (1.0 - dT) * (sunAt * ph * sunVisCoarse(p, L) * 4.0 * PI * 0.12 + amb);
        T *= dT;
    }
    return col * T + acc;
}

// ---- surfaces -----------------------------------------------------------------------------------
struct Surf { int kind; float elem; vec3 alb; float ao; float emit; vec4 info; vec3 binfo; vec4 geo; Gnd g; float town; };
// kind: 0 ground, 1 near tree, 2 forest canopy, 3 building, 4 water

Surf classify(vec3 p, float t) {
    Surf s;
    float detail = detailAt(t);
    s.g = ground(p.xz);
    s.town = townDensity(p.xz, s.g.r) * smoothstep(25.0, 8.0, s.g.above);
    float F = forestDensity(p.xz, s.g, s.town);
    bool nr;
    float hc = canopyH(p.xz, s.g, F, detail, s.info, nr);
    float hb = s.town > 0.01 ? buildingH(p.xz, s.g.h, s.binfo, s.geo) : -1e9;
    float top = max(s.g.h, max(hc, hb));
    s.alb = vec3(0.1);
    s.ao = 1.0;
    s.emit = 0.0;
    if (hb > -1e8 && hb >= top - 1e-3) { s.kind = 3; s.elem = E_TOWN; }
    else if (hc > s.g.h && hc >= top - 1e-3) {
        s.kind = nr ? 1 : 2;
        s.elem = (s.g.r > 1200.0 && (s.g.mtn > 40.0 || s.g.volc > 150.0)) ? E_MOUNTAIN : E_TREES;
    } else if (s.g.water > 0.5) { s.kind = 4; s.elem = E_RIVER; }
    else {
        s.kind = 0;
        if (s.g.r < 14.0) s.elem = E_NONE;                   // the lookout's rock and grass
        else if (s.g.bed > 0.5) s.elem = E_NONE;             // gravel bed
        else if (s.g.mtn > 35.0 || s.g.volc > 150.0) s.elem = E_MOUNTAIN;
        else if (s.town > 0.08) s.elem = E_TOWN;
        else s.elem = E_GRASS;
    }
    return s;
}

// The height of the hit part alone (for its normal).
float partH(vec2 p, int kind, float detail) {
    Gnd g = ground(p);
    if (kind == 0 || kind == 4) return g.h;
    if (kind == 3) {
        vec3 bi;
        vec4 geo;
        return max(g.h, buildingH(p, g.h, bi, geo));
    }
    float town = townDensity(p, g.r) * smoothstep(25.0, 8.0, g.above);
    vec4 ci;
    bool nr;
    return max(g.h, canopyH(p, g, forestDensity(p, g, town), detail, ci, nr));
}
vec3 partNormal(vec3 p, int kind, float t) {
    float e = max(0.012, 0.0006 * t);
    float d = detailAt(t);
    float hx = partH(p.xz + vec2(e, 0.0), kind, d) - partH(p.xz - vec2(e, 0.0), kind, d);
    float hz = partH(p.xz + vec2(0.0, e), kind, d) - partH(p.xz - vec2(0.0, e), kind, d);
    return normalize(vec3(-hx, 2.0 * e, -hz));
}

float sunShadow(vec3 p, vec3 L, float t0, float detail) {
    float res = 1.0, t = t0 * (0.6 + 0.8 * gJitter);
    for (int i = 0; i < 200; i++) {
        vec3 q = p + L * t;
        if (q.y > H_TOP || t > 60000.0) break;
        float dh = q.y - mapH(q, detail * smoothstep(40.0, 6.0, t), true);
        res = min(res, 28.0 * dh / t);
        if (res < 0.002) return 0.0;
        t += clamp(0.4 * dh, 0.02 + 0.002 * t, 300.0) * (0.75 + 0.5 * fract(gJitter + float(i) * 0.618));
    }
    return clamp(res, 0.0, 1.0);
}

vec3 foliageColour(float kind, float seed) {
    if (kind < 0.5) return mix(vec3(0.042, 0.068, 0.038), vec3(0.062, 0.074, 0.040), seed);   // sugi / hinoki
    if (kind < 1.5) return mix(vec3(0.050, 0.080, 0.028), vec3(0.085, 0.100, 0.035), seed);   // broadleaf
    if (kind < 2.5) {                                                                           // autumn
        float k = fract(seed * 7.13);
        vec3 c = k < 0.3 ? vec3(0.30, 0.050, 0.025) : k < 0.6 ? vec3(0.38, 0.13, 0.030) : k < 0.85 ? vec3(0.36, 0.27, 0.050) : vec3(0.20, 0.11, 0.045);
        return c * (0.85 + 0.3 * fract(seed * 13.7));
    }
    return vec3(0.035, 0.042, 0.022);                                                         // understory
}

vec3 groundAlbedo(vec3 p, Surf s, float t) {
    Gnd g = s.g;
    vec2 xz = p.xz;
    float fine = smoothstep(1500.0, 150.0, t);
    if (g.r < 14.0) {                                        // lookout: rock edge, dry grass behind
        float c = -xz.y / max(g.r, 1e-3);
        vec3 rock = vec3(0.15, 0.135, 0.115) * (0.7 + 0.6 * fbm(xz * 1.7, 3));
        vec3 grass = vec3(0.12, 0.115, 0.055) * (0.7 + 0.6 * fbm(xz * 0.9, 3));
        float leaves = smoothstep(0.6, 0.8, vnoise(xz * 9.0)) * fine;
        grass = mix(grass, vec3(0.30, 0.13, 0.05), 0.6 * leaves);
        grass = mix(grass, vec3(0.16, 0.15, 0.13), smoothstep(0.62, 0.7, fbm(xz * 0.35 + 3.0, 3)));
        return mix(grass, rock, smoothstep(-0.1, 0.4, c) * smoothstep(0.6, 2.5, g.r));
    }
    if (g.bed > 0.5) return vec3(0.30, 0.29, 0.27) * (0.8 + 0.35 * vnoise(xz / 7.0) * fine + 0.1);
    if (g.mtn > 35.0 || g.volc > 150.0) {
        // bare mountain: scoria on the volcano, snow on its top (first snow of late October)
        float rv = length(xz - VOLC);
        vec3 bare = rv < 11000.0 ? vec3(0.115, 0.078, 0.066) * (0.8 + 0.4 * fbm(xz / 160.0, 4)) : vec3(0.12, 0.105, 0.075);
        float line = 2350.0 - 320.0 * g.gully + 160.0 * (fbm(xz / 260.0, 4) - 0.5);
        float snow = smoothstep(line - 60.0, line + 60.0, g.hAbs) * (rv < 11000.0 ? 1.0 : 0.0);
        return mix(bare, vec3(0.86, 0.87, 0.90), snow);
    }
    if (s.town > 0.08) {
        vec2 q = vrot() * xz;
        ivec2 ci = ivec2(floor(q / BCELL));
        int mx = ((ci.x % 8) + 8) % 8, mz = ((ci.y % 5) + 5) % 5;
        if (mx == 0 || mz == 0) return vec3(0.075, 0.075, 0.078) * (0.9 + 0.2 * vnoise(xz / 4.0));
        float k = hash(ci, 51);
        return k < 0.5 ? vec3(0.19, 0.18, 0.16) : k < 0.8 ? vec3(0.07, 0.10, 0.04) : vec3(0.25, 0.20, 0.14);
    }
    // fields
    vec2 q = vrot() * xz;
    vec2 cell = q / vec2(46.0, 28.0);
    ivec2 ci = ivec2(floor(cell));
    vec2 f = cell - floor(cell);
    float k = hash(ci, 41);
    float greenhouse = 0.12 * smoothstep(3000.0, 1500.0, g.r);  // a few near the town
    vec3 c = k < 0.42 ? vec3(0.27, 0.215, 0.12) : k < 0.70 ? vec3(0.085, 0.14, 0.05) : k < 1.0 - greenhouse ? vec3(0.16, 0.11, 0.07) : vec3(0.44, 0.45, 0.45);
    c *= 0.82 + 0.3 * hash(ci, 42);
    c *= 1.0 + fine * 0.12 * sin(q.x * 2.2 + 6.0 * hash(ci, 43));
    float edge = min(min(f.x, 1.0 - f.x) * 46.0, min(f.y, 1.0 - f.y) * 28.0);
    return mix(vec3(0.21, 0.19, 0.14), c, smoothstep(0.5, 1.4, edge));
}

vec3 buildingAlbedo(Surf s, vec3 n, vec3 p, out float emit) {
    emit = 0.0;
    float id = s.binfo.x;
    float type = s.binfo.y;
    bool roof = n.y > 0.45;
    if (roof) {
        if (type > 1.5) return vec3(0.22, 0.22, 0.21) * (0.85 + 0.3 * id);              // flat concrete
        float k = fract(id * 7.31);
        vec3 c = k < 0.38 ? vec3(0.085, 0.09, 0.10) : k < 0.58 ? vec3(0.10, 0.14, 0.19) : k < 0.72 ? vec3(0.20, 0.12, 0.08)
               : k < 0.82 ? vec3(0.30, 0.10, 0.06) : k < 0.92 ? vec3(0.09, 0.15, 0.11) : vec3(0.30, 0.30, 0.30);
        return c * (0.85 + 0.3 * fract(id * 3.7));
    }
    float kw = fract(id * 5.1);
    vec3 wall = kw < 0.35 ? vec3(0.56, 0.54, 0.49) : kw < 0.6 ? vec3(0.42, 0.40, 0.37) : kw < 0.8 ? vec3(0.50, 0.43, 0.34) : vec3(0.26, 0.21, 0.17);
    if (type > 1.5) {
        // windows: a grid of floors and bays, a few lit
        vec2 l = s.geo.xy;
        float u = abs(abs(l.x) - s.geo.z) < abs(abs(l.y) - s.geo.w) ? l.y : l.x;
        float v = p.y - s.g.h;
        float fl = floor(v / 2.9), bay = floor(u / 2.4);
        vec2 f = vec2(fract(u / 2.4), fract(v / 2.9));
        bool win = f.x > 0.18 && f.x < 0.82 && f.y > 0.30 && f.y < 0.80 && fl >= 0.0 && fl < s.binfo.z;
        if (win) {
            float lit = hash(ivec2(int(bay) + int(id * 1000.0), int(fl)), 61);
            if (lit < 0.12) emit = 0.05 + 0.08 * fract(lit * 37.0);
            return vec3(0.05, 0.06, 0.07);
        }
        return vec3(0.50, 0.49, 0.46);
    }
    return wall;
}

vec3 shadeSurface(vec3 p, vec3 rd, float t) {
    Surf s = classify(p, t);
    vec3 L = sunDir();
    vec3 sunAt = sunlightAt(p);
    float detail = detailAt(t);
    if (s.kind == 4) {
        // water: the sky's reflection with faint ripples
        vec2 rp = p.xz / 9.0;
        vec3 n = normalize(vec3(0.04 * (vnoise(rp) - 0.5), 1.0, 0.04 * (vnoise(rp + 7.0) - 0.5)));
        vec3 rr = reflect(rd, n);
        rr.y = max(rr.y, 0.01);
        rr = normalize(rr);
        float fres = 0.02 + 0.98 * pow(1.0 - max(dot(-rd, n), 0.0), 5.0);
        vec3 body = vec3(0.02, 0.035, 0.04) / PI * (uAmbient * 0.7 + sunAt * max(L.y, 0.0));
        return skyColour(rr, true) * fres * 0.9 + body * (1.0 - fres);
    }
    vec3 n = partNormal(p, s.kind, t);
    vec3 alb;
    float ao = 1.0, emit = 0.0;
    bool leaf = s.kind == 1 || s.kind == 2;
    if (s.kind == 1) {
        alb = foliageColour(s.info.x, s.info.y) * (0.82 + 0.36 * vnoise(p.xz * 2.3));
        ao = (0.55 + 0.45 * smoothstep(-0.35, 0.3, s.info.z)) * mix(0.35, 1.0, exp(-s.info.w / 3.0));
        if (s.info.x > 2.5) ao *= 0.5;
    } else if (s.kind == 2) {
        if (t > 3000.0) {
            // too far for single crowns: the mixture of the stand
            float c = coniferShare(p.xz, s.g), a = autumnShare(s.g, p.xz);
            float k = vnoise(p.xz / 9.0);
            alb = k < c ? foliageColour(0.0, 0.5) : mix(foliageColour(1.0, 0.5), foliageColour(2.0, vnoise(p.xz / 40.0)), smoothstep(1.0 - a - 0.1, 1.0 - a + 0.1, vnoise(p.xz / 60.0)));
            ao = 0.75;
        } else {
            alb = foliageColour(s.info.x, s.info.y);
            ao = s.info.x > 2.5 ? 0.35 : mix(0.5, 1.0, exp(-s.info.w / 4.0));
        }
    } else if (s.kind == 3) {
        alb = buildingAlbedo(s, n, p, emit);
        ao = 0.85;
    } else {
        alb = groundAlbedo(p, s, t);
        ao = s.g.r < 3000.0 && s.town < 0.08 ? 0.9 : 1.0;
    }
    float ndl = dot(n, L);
    float wrap = leaf ? max((ndl + 0.35) / 1.35, 0.0) : max(ndl, 0.0);
    float sh = 0.0;
    if (wrap > 0.0) {
        vec3 o = p + n * (0.03 + 0.0008 * t);
        sh = sunShadow(o, L, 0.06 + 0.0015 * t, detail);
        if (sh > 0.0) sh *= treesShadow(o, L);
    }
    vec3 amb = 2.0 * uAmbient * (0.55 + 0.45 * n.y) * ao;
    vec3 col = alb / PI * (sunAt * wrap * sh + amb);
    if (leaf) {
        // light through the leaves when looking toward the sun
        float through = pow(max(dot(rd, L), 0.0), 2.5) * (1.0 - max(ndl, 0.0));
        col += alb * vec3(1.1, 1.3, 0.55) / PI * sunAt * sh * through * 0.6 * ao;
    }
    col += vec3(1.0, 0.72, 0.42) * emit;
    return col;
}

vec3 shadeTree(vec3 p, vec3 rd, float t) {
    vec4 info;
    treesSDF(p, info);
    vec3 n = treesNormal(p, t);
    vec3 L = sunDir();
    vec3 sunAt = sunlightAt(p);
    vec3 alb;
    float ao;
    bool trunk = info.x > 2.5;
    if (trunk) {
        alb = vec3(0.075, 0.058, 0.046) * (0.8 + 0.4 * vnoise3(p * vec3(6.0, 0.8, 6.0)));
        ao = 0.55;
    } else {
        // leaf clusters: cells that bulge toward the light with dark gaps between; single leaves only bend the normal
        vec3 toC;
        float cid;
        float sc = info.x < 0.5 ? 4.5 : 3.0;
        vec3 wp = p * sc + 0.9 * vec3(vnoise3(p * 1.7), vnoise3(p * 1.7 + 31.0), vnoise3(p * 1.7 + 57.0)); // irregular clusters
        vec2 w = worley3(wp, toC, cid);
        float centre = 1.0 - smoothstep(0.12, 0.62, w.x);         // bright cluster tops, darker toward their rims
        float holes = smoothstep(0.30, 0.52, vnoise3(p * 1.9 + 7.0)); // dark openings into the crown
        vec3 q = p * 11.0;
        n = normalize(n + 0.4 * normalize(-toC + 1e-4) * (1.0 - centre) + 0.35 * (vec3(vnoise3(q), vnoise3(q + 11.0), vnoise3(q + 23.0)) - 0.5));
        alb = foliageColour(info.x, info.y) * (0.72 + 0.56 * vnoise3(p * 2.7 + 5.0)) * (0.85 + 0.3 * cid);
        ao = (0.35 + 0.65 * smoothstep(0.2, 0.75, info.w)) * clamp(1.0 + info.z / 1.1, 0.3, 1.0) * mix(0.62, 1.0, centre) * mix(0.45, 1.0, holes);
    }
    ao *= clamp(0.45 + 0.55 * treesSDFonly(p + n * 0.7) / 0.7, 0.35, 1.0);
    float ndl = dot(n, L);
    float wrap = trunk ? max(ndl, 0.0) : max((ndl + 0.4) / 1.4, 0.0);
    float sh = 0.0;
    if (wrap > 0.0) {
        vec3 o = p + n * 0.04;
        sh = treesShadow(o, L);
        if (sh > 0.0) sh *= sunShadow(o, L, 0.3, 0.0);
    }
    vec3 col = alb / PI * (sunAt * wrap * sh + 2.8 * uAmbient * (0.55 + 0.45 * n.y) * ao);
    if (!trunk) {
        float through = pow(max(dot(rd, L), 0.0), 2.5) * (1.0 - max(ndl, 0.0));
        col += alb * vec3(1.1, 1.3, 0.55) / PI * sunAt * sh * through * 0.6 * ao;
    }
    return col;
}

// ---- tone curve ---------------------------------------------------------------------------------
vec3 aces(vec3 x) {
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    vec2 px = vec2(float(uTileOrigin.x) + gl_FragCoord.x, float(uTileOrigin.y) + float(uTileH) - gl_FragCoord.y) + uJitter;
    if (uMode == 2) {
        fragColor = vec4(ambientIrradiance(), 1.0);
        return;
    }
    vec3 rd;
    if (uProjection == 0) {
        float lon = (px.x / float(uImageSize.x) - 0.5) * 2.0 * PI + radians(uViewTurnDeg.x);
        float lat = (0.5 - px.y / float(uImageSize.y)) * PI;
        rd = vec3(cos(lat) * sin(lon), sin(lat), -cos(lat) * cos(lon));
    } else {
        float f = float(uImageSize.x) / (2.0 * tan(radians(uHfovDeg) * 0.5));
        rd = normalize(vec3((px.x - 0.5 * float(uImageSize.x)) / f, -(px.y - 0.5 * float(uImageSize.y)) / f, -1.0));
        float pe = radians(uViewTurnDeg.y), az = radians(uViewTurnDeg.x);
        rd = vec3(rd.x, rd.y * cos(pe) + rd.z * sin(pe), -rd.y * sin(pe) + rd.z * cos(pe)); // up by the elevation
        rd = vec3(rd.x * cos(az) - rd.z * sin(az), rd.y, rd.x * sin(az) + rd.z * cos(az));  // right by the azimuth
    }
    gJitter = hash(ivec2(px * 4.0), 131 + uPass);
    bool hit;
    float t = march(EYE, rd, hit);
    float tTree = marchTrees(EYE, rd, hit ? t : 400.0);
    bool tree = tTree > 0.0;
    if (tree) {
        t = tTree;
        hit = true;
    }
    if (uMode == 1) {
        if (!hit) fragColor = vec4(-1.0, E_SKY, -1.0, 1.0);
        else fragColor = vec4(t, tree ? E_TREES : classify(EYE + rd * t, t).elem, t * -rd.z, 1.0);
        return;
    }
    vec3 col;
    float tEnd = 1e9;
    if (!hit) col = skyColour(rd, true);
    else {
        vec3 p = EYE + rd * t;
        col = tree ? shadeTree(p, rd, t) : shadeSurface(p, rd, t);
        vec3 ins, tr;
        scatter(EYE, rd, t, 12, ins, tr);
        col = col * tr + ins;
        tEnd = t;
    }
    float jitter = hash(ivec2(px * 4.0), 97 + uPass);
    col = applyMist(col, rd, tEnd, jitter);
    fragColor = vec4(aces(col * uExposure) * uWeight, uWeight);
}
