#version 410 core
// A Mediterranean terrace at sunset (CC0, procedural; no external data; 2026-10-22). The Door-mode sample
// after the introduction video: the sea with the sun's path, a cape with a white town on the right, a hazy
// island, cypresses on the slope below. The noise, the single-scattering atmosphere, the clouds and the
// tone curve are the fuji-like scene's (CC0, made on the Ubuntu host). Rendered by madoverse-render-landscape.
// World: metres, +y up; azimuth 0 looks along -z (west, out to sea) and +x is to the right.

out vec4 fragColor;

uniform ivec2 uImageSize;
uniform ivec2 uTileOrigin;
uniform int uTileH;
uniform int uProjection;    // 0 equirectangular, 1 perspective
uniform float uHfovDeg;
uniform vec2 uViewTurnDeg;  // azimuth (+ right; also the centre of an equirectangular image), elevation (perspective)
uniform vec2 uJitter;
uniform int uPass;
uniform int uMode;          // 0 colour; 1 data (range m or -1, element, z along -z, 1); 2 ambient irradiance
uniform float uWeight;
uniform float uExposure;
uniform vec3 uAmbient;
uniform vec3 uEye;          // default (0, 45, 0): the terrace (madoverse-render-landscape --eye)
#define EYE uEye
float gJitter = 0.5;

const float PI = 3.14159265359;
const float R_EFF = 7.4e6;
const float SUN_AZ = -11.0, SUN_EL = 2.4;
const float SUN_I = 20.0;
const float WINDOW_LIGHT = 0.8;       // the lit windows' radiance
const float E_NONE = 0.0, E_SKY = 1.0, E_SEA = 2.0, E_TREES = 6.0, E_GRASS = 7.0, E_TOWN = 9.0, E_MOUNTAIN = 10.0;

vec3 sunDir() {
    float a = radians(SUN_AZ), e = radians(SUN_EL);
    return vec3(cos(e) * sin(a), sin(e), -cos(e) * cos(a));
}
float sq(float x) { return x * x; }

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

// ---- the world: a terrace on a hillside above the sea, facing the sunset ---------------------------
// Metres, +y up, azimuth 0 along -z (out to sea), +x to the right. The sea is y = 0 (with the Earth's
// curvature). On the right a cape runs out to sea with a white town on its slope; a hazy island on the
// left and a far coast; the slope below the terrace (olive scrub, cypresses) drops to a rocky shore.
const float H_TOP = 420.0;            // nothing of the land rises above this
const float SEA_LEVEL = 0.0;

float curveDrop(float r) { return r * r / (2.0 * R_EFF); }

// The cape: a ridge from the right running across in front of the terrace, 1.3 to 2 km away.
vec2 capeAxis(float s) { return vec2(1350.0 - 1200.0 * s - 120.0 * sin(PI * s), -650.0 - 1450.0 * s); }
float capeDist(vec2 p, out float s) {
    // the closest point on the axis drawn as 32 segments (s and the distance stay continuous)
    const int N = 32;
    float best = 1e9; s = 0.0;
    vec2 a = capeAxis(0.0);
    for (int i = 1; i <= N; i++) {
        vec2 b = capeAxis(float(i) / float(N));
        vec2 ab = b - a;
        float u = clamp(dot(p - a, ab) / dot(ab, ab), 0.0, 1.0);
        float d = distance(p, a + ab * u);
        if (d < best) { best = d; s = (float(i - 1) + u) / float(N); }
        a = b;
    }
    return best;
}
float capeH(vec2 p) {
    float s;
    float d = capeDist(p, s);
    float width = mix(460.0, 210.0, s);
    float crest = mix(230.0, 55.0, pow(s, 0.8)) * smoothstep(1.03, 0.88, s);
    float x = d / width;
    float body = crest * exp(-x * x * 1.6) - 30.0 * smoothstep(0.9, 1.6, x);
    float rough = 45.0 * (erosion(p / 420.0 + vec2(5.0, 1.0), 6) - 0.45) * smoothstep(0.0, 0.5, crest / 230.0);
    return body + rough * smoothstep(1.4, 0.4, x);
}
// The slope below the terrace: steep scrub and rock down to the shore about 45 m out.
float nearSlope(vec2 p) {
    float fwd = -p.y;                          // metres out to sea
    float side = abs(p.x + 60.0);
    float h = 42.0 - 0.95 * fwd - 0.004 * fwd * abs(fwd);
    h += 6.0 * (fbm(p / 45.0 + vec2(2.0, 8.0), 4) - 0.5);
    float bay = smoothstep(380.0, 620.0, side);  // the hillside ends in the bay on the right
    return mix(h, -40.0, bay);
}
float islandH(vec2 p) {
    vec2 q = (p - vec2(-9700.0, -15500.0)) / vec2(2400.0, 900.0);
    float r = length(q);
    return 360.0 * exp(-r * r * 2.2) * (0.75 + 0.5 * fbm(p / 900.0, 4)) - 30.0;
}
float farCoast(vec2 p) {
    float az = degrees(atan(p.x, -p.y)), r = length(p);
    float band = smoothstep(-20.0, -75.0, az) * smoothstep(26000.0, 34000.0, r);
    return band * (520.0 * fbm(vec2(az / 9.0, 3.0), 5) + 120.0) - 40.0;
}
float landH(vec2 p) {
    return max(max(capeH(p), nearSlope(p)), max(islandH(p), farCoast(p)));
}

// The town on the cape's slope facing the terrace: white cubes, flat and terracotta roofs.
float townDensity(vec2 p, float gh) {
    float s;
    float d = capeDist(p, s);
    vec2 c = capeAxis(s);
    float along = smoothstep(0.3, 0.45, s) * smoothstep(0.97, 0.85, s);
    // the side toward the terrace, down to the harbour
    float facing = smoothstep(0.1, 0.45, dot(normalize(p - c + vec2(1e-3)), normalize(EYE.xz - c)));
    float band = smoothstep(1.5, 4.0, gh) * smoothstep(150.0, 90.0, gh);
    float clumps = smoothstep(0.42, 0.56, fbm(p / 130.0 + vec2(9.0, 2.0), 3) + 0.25 * smoothstep(40.0, 5.0, gh));
    return along * facing * band * clumps;
}
float buildingH(vec2 p, float gh, out vec3 info) {
    const float C = 10.0;
    vec2 cell = floor(p / C);
    ivec2 ci = ivec2(cell);
    vec2 f = p / C - cell;
    info = vec3(0.0);
    if (hash(ci, 31) > 0.72) return -1e9;                 // a lane or a garden
    vec2 lo = 0.08 + 0.18 * hash2(ci, 32), hi = 0.92 - 0.18 * hash2(ci, 33);
    if (any(lessThan(f, lo)) || any(greaterThan(f, hi))) return -1e9;
    float storeys = 1.0 + floor(hash(ci, 34) * 2.7);
    float h = 3.0 * storeys + 0.5;
    bool pitched = hash(ci, 35) < 0.55;
    if (pitched) {
        vec2 c = (lo + hi) * 0.5, e = (hi - lo) * 0.5;
        float roof = 1.0 - abs(f.x - c.x) / e.x;
        h += 1.4 * roof;
    }
    info = vec3(pitched ? 1.0 : 0.0, hash(ci, 36), storeys);
    return gh + h;
}
// Cypresses and scrub: tall dark spires scattered on the slopes, round olive scrub between.
float vegetationH(vec2 p, float gh, float town, out float kind) {
    kind = 0.0;
    if (gh < 3.0 || town > 0.3) return -1e9;
    const float C = 9.0;
    vec2 cell = floor(p / C);
    ivec2 ci = ivec2(cell);
    vec2 c = (cell + 0.25 + 0.5 * hash2(ci, 41)) * C;
    float d = distance(p, c);
    float cover = smoothstep(0.35, 0.6, fbm(p / 140.0 + vec2(1.0, 4.0), 3));
    float h = -1e9;
    if (hash(ci, 42) < 0.07 * cover + 0.01) {             // a cypress: a narrow spire
        float H = 9.0 + 7.0 * hash(ci, 43), R = 1.0 + 0.5 * hash(ci, 44);
        float x = d / R;
        if (x < 1.0) { h = gh + H * pow(1.0 - pow(x, 2.2), 0.45) * (1.0 - 0.18 * x); kind = 2.0; }
    }
    float scrub = 1.5 * (0.3 + 0.7 * cover) * smoothstep(0.45, 0.75, vnoise(p / 2.6));
    if (gh + scrub > h) { h = gh + scrub; kind = 1.0; }
    return h;
}

// Boats moored in the bay below the town: small white hulls on the water.
float boatH(vec2 p, float gh) {
    if (gh > -1.5) return -1e9;
    const float C = 42.0;
    vec2 cell = floor(p / C);
    ivec2 ci = ivec2(cell);
    if (hash(ci, 61) > 0.22) return -1e9;
    vec2 c = (cell + 0.2 + 0.6 * hash2(ci, 62)) * C;
    float s;
    float d = capeDist(c, s);
    vec2 a = capeAxis(s);
    float width = mix(460.0, 210.0, s);
    if (s < 0.42 || s > 0.95 || d > width * 1.5 || dot(normalize(c - a), normalize(EYE.xz - a)) < 0.3) return -1e9;
    float ang = 6.2832 * hash(ci, 63), L = 5.0 + 6.0 * hash(ci, 64);
    vec2 q = mat2(cos(ang), sin(ang), -sin(ang), cos(ang)) * (p - c);
    float e = sq(q.x / (0.5 * L)) + sq(q.y / (0.19 * L));
    if (e > 1.0) return -1e9;
    float cabin = step(abs(q.x + 0.1 * L), 0.18 * L) * step(abs(q.y), 0.11 * L);
    return 0.9 + 0.5 * sqrt(1.0 - e) + 1.2 * cabin;
}

struct Hit { float h; float ground; float town; float veg; vec3 binfo; };
Hit mapAt(vec2 p) {
    Hit o;
    float r = length(p - EYE.xz);
    o.ground = landH(p) - curveDrop(r);
    o.h = max(o.ground, SEA_LEVEL - curveDrop(r));
    o.town = 0.0; o.veg = 0.0; o.binfo = vec3(0.0);
    if (o.ground > 0.5 && r < 6000.0) {
        o.town = townDensity(p, o.ground);
        if (o.town > 0.05) {
            float b = buildingH(p, o.ground, o.binfo);
            if (b > o.h) { o.h = b; o.veg = -1.0; }
        }
        float kind;
        float v = vegetationH(p, o.ground, o.town, kind);
        if (v > o.h) { o.h = v; o.veg = kind; }
    } else if (r < 6000.0) {
        float b = boatH(p, o.ground) - curveDrop(r);
        if (b > o.h) { o.h = b; o.veg = 3.0; }
    }
    return o;
}
float mapH(vec3 p) { return mapAt(p.xz).h; }

float march(vec3 ro, vec3 rd, out bool hit) {
    hit = false;
    float t = 0.5, tPrev = 0.5;
    for (int i = 0; i < 2400; i++) {
        vec3 p = ro + rd * t;
        if ((rd.y >= 0.0 && p.y > H_TOP) || t > 60000.0) return -1.0;
        Hit o = mapAt(p.xz);
        float dh = p.y - o.h;
        if (dh < 0.0) {
            float a = tPrev, b = t;
            for (int k = 0; k < 10; k++) {
                float m = 0.5 * (a + b);
                vec3 q = ro + rd * m;
                if (q.y - mapH(q) < 0.0) b = m; else a = m;
            }
            hit = true;
            return 0.5 * (a + b);
        }
        tPrev = t;
        // Above the trees and houses (up to 17 m) the height above the ground is a safe step; among them
        // the steps stay short, or a ray passes through a narrow cypress.
        float minStep = 0.0012 * t + 0.02;
        bool among = o.ground > 0.5 && p.y - o.ground < 17.0 && length(p.xz - EYE.xz) < 6000.0;
        t += among ? clamp(0.4 * dh, minStep, 0.35 + 0.0012 * t) : max(0.4 * dh, minStep);
    }
    return -1.0;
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

// ---- shading --------------------------------------------------------------------------------------
vec3 normalAt(vec3 p, float t) {
    float e = max(0.04, 0.0009 * t);
    float hx = mapH(p + vec3(e, 0.0, 0.0)) - mapH(p - vec3(e, 0.0, 0.0));
    float hz = mapH(p + vec3(0.0, 0.0, e)) - mapH(p - vec3(0.0, 0.0, e));
    return normalize(vec3(-hx, 2.0 * e, -hz));
}
// Soft shadow toward the sun over the land (the sea casts none).
float sunShadow(vec3 p, vec3 L) {
    float t = 1.0, res = 1.0;
    for (int i = 0; i < 48; i++) {
        vec3 q = p + L * t;
        if (q.y > H_TOP) break;
        float dh = q.y - mapH(q);
        res = min(res, 10.0 * dh / t);
        if (res < 0.0) return 0.0;
        t += max(0.6 * dh, 0.5 + 0.02 * t);
        if (t > 5000.0) break;
    }
    return clamp(res, 0.0, 1.0);
}
vec3 shadeLand(vec3 p, vec3 rd, float t, Hit h) {
    vec3 n = normalAt(p, t);
    vec3 L = sunDir();
    float diff = max(dot(n, L), 0.0) * sunShadow(p + n * 0.3, L);
    vec3 sun = sunlightAt(p);
    float slope = 1.0 - n.y;
    vec3 rock = mix(vec3(0.42, 0.36, 0.30), vec3(0.56, 0.50, 0.42), vnoise(p.xz / 7.0));
    vec3 dry = vec3(0.40, 0.36, 0.24), scrub = vec3(0.10, 0.15, 0.07);
    vec3 alb = mix(scrub, dry, smoothstep(0.55, 0.8, fbm(p.xz / 50.0, 3) + 0.15 * vnoise(p.xz / 6.0)));
    alb = mix(alb, rock, smoothstep(0.35, 0.7, slope));
    alb = mix(alb, rock * 0.9, smoothstep(2.0, 0.4, h.ground));            // the rocky shore
    float ao = 1.0;
    vec3 glow = vec3(0.0);
    if (h.veg == -1.0) {                                 // a house
        float roofTop = step(0.85, n.y);
        float k = h.binfo.y;
        vec3 wall = k < 0.55 ? vec3(0.93, 0.91, 0.87) : k < 0.7 ? vec3(0.96, 0.87, 0.70) : k < 0.8 ? vec3(0.95, 0.78, 0.68)
                  : k < 0.9 ? vec3(0.92, 0.72, 0.45) : vec3(0.86, 0.82, 0.70);
        vec3 roof = h.binfo.x > 0.5 ? vec3(0.66, 0.33, 0.20) : vec3(0.85, 0.83, 0.78);
        alb = mix(wall, roof, roofTop);
        // windows: small dark squares on the walls
        vec2 wq = vec2(p.x + p.z, p.y) / vec2(2.3, 3.2);
        vec2 w = fract(wq);
        if (roofTop < 0.5 && all(greaterThan(w, vec2(0.35, 0.3))) && all(lessThan(w, vec2(0.65, 0.65)))) {
            alb *= 0.25;
            if (hash(ivec2(floor(wq)) + ivec2(0, 7919), 51) < 0.2) glow = vec3(1.0, 0.62, 0.30) * (0.5 + 0.5 * hash(ivec2(floor(wq)), 52));
        }
    } else if (h.veg == 2.0) {                           // a cypress
        alb = vec3(0.07, 0.12, 0.06) * (0.8 + 0.4 * vnoise(p.xz * 3.0 + p.y));
        ao = 0.8;
    } else if (h.veg == 3.0) {                           // a boat
        alb = n.y > 0.8 ? vec3(0.78, 0.74, 0.66) : vec3(0.90, 0.90, 0.88);
        if (p.y - (SEA_LEVEL - curveDrop(length(p.xz - EYE.xz))) < 1.05) alb = vec3(0.10, 0.20, 0.35); // the waterline stripe
    } else if (h.veg == 1.0) {
        alb = mix(vec3(0.20, 0.26, 0.12), vec3(0.32, 0.33, 0.18), vnoise(p.xz / 2.0));
        ao = 0.85;
    }
    vec3 amb = uAmbient / PI * (0.55 + 0.45 * n.y) * ao;
    return alb * (sun * diff / PI + amb) + glow * WINDOW_LIGHT;
}
// Waves: a few swells and fine ripples; the normal flattens with distance (no shimmer).
vec3 seaNormal(vec2 p, float t) {
    float fade = smoothstep(9000.0, 300.0, t);
    vec2 g = vec2(0.0);
    // wave trains from the west-south-west, their directions and lengths spread; each one's phase is
    // warped by noise so the crests break up instead of running in long straight lines
    for (int i = 0; i < 7; i++) {
        float fi = float(i);
        float ang = radians(-70.0 + 37.0 * fract(fi * 0.618) - 18.0);
        vec2 dir = vec2(cos(ang), sin(ang));
        float len = 24.0 * pow(0.72, fi);
        float k = 2.0 * PI / len;
        float a = 0.022 * len / (1.0 + 0.3 * fi);
        float warp = 2.5 * (vnoise(p / (3.0 * len) + vec2(fi * 7.1, fi * 3.3)) - 0.5);
        float env = 0.4 + 0.9 * vnoise(p / (5.0 * len) + vec2(fi * 2.3, -fi));
        g += dir * a * k * env * cos(dot(dir, p) * k + warp * 2.0 * PI + fi * 1.7);
    }
    vec3 nd = vnoised(p / 2.2);
    g += 0.09 * nd.yz * smoothstep(1500.0, 60.0, t);
    return normalize(vec3(-g.x * fade, 1.0, -g.y * fade));
}
vec3 shadeSea(vec3 p, vec3 rd, float t) {
    vec3 n = seaNormal(p.xz, t);
    vec3 L = sunDir();
    vec3 r = reflect(rd, n);
    r.y = abs(r.y) + 0.002;
    float cosi = clamp(dot(-rd, n), 0.0, 1.0);
    float F = 0.02 + 0.98 * pow(1.0 - cosi, 5.0);
    vec3 sky = skyColour(r, false);
    // the sun's glitter: a rough specular lobe (Beckmann), rougher far away
    vec3 hv = normalize(L - rd);
    float rough = mix(0.06, 0.16, smoothstep(200.0, 8000.0, t));
    float nh = max(dot(n, hv), 1e-3);
    float tan2 = (1.0 - nh * nh) / (nh * nh);
    float D = exp(-tan2 / (rough * rough)) / (PI * rough * rough * nh * nh * nh * nh);
    vec3 glitter = sunlightAt(p) * D * F / max(4.0 * cosi * max(dot(n, L), 1e-3), 0.05) * max(dot(n, L), 0.0);
    vec3 body = vec3(0.012, 0.045, 0.060) * (uAmbient / PI + sunlightAt(p) * 0.05);
    return mix(body, sky, F) + glitter;
}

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
        rd = vec3(rd.x, rd.y * cos(pe) + rd.z * sin(pe), -rd.y * sin(pe) + rd.z * cos(pe));
        rd = vec3(rd.x * cos(az) - rd.z * sin(az), rd.y, rd.x * sin(az) + rd.z * cos(az));
    }
    bool hit;
    float t = march(EYE, rd, hit);
    vec3 p = EYE + rd * t;
    Hit h;
    bool sea = false;
    if (hit) {
        h = mapAt(p.xz);
        sea = h.ground < SEA_LEVEL - curveDrop(length(p.xz - EYE.xz)) + 0.05 && h.veg == 0.0;
    }
    if (uMode == 1) {
        if (!hit) fragColor = vec4(-1.0, E_SKY, -1.0, 1.0);
        else fragColor = vec4(t, sea ? E_SEA : h.veg == -1.0 || h.veg == 3.0 ? E_TOWN : h.veg > 0.5 ? E_TREES : E_MOUNTAIN, t * -rd.z, 1.0);
        return;
    }
    vec3 col;
    if (!hit) col = skyColour(rd, true);
    else {
        col = sea ? shadeSea(p, rd, t) : shadeLand(p, rd, t, h);
        vec3 ins, tr;
        scatter(EYE, rd, t, 12, ins, tr);
        col = col * tr + ins;
    }
    fragColor = vec4(aces(col * uExposure) * uWeight, uWeight);
}
