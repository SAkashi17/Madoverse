#version 410 core
// A mountain village in the rain (CC0, procedural; no external data; 2026-10-23). The window mode's rain
// scene (SPEC 2.4, M13): a valley of flooded rice paddies between cedar-covered mountains, a village of
// tiled roofs along the foot of the slopes, low clouds caught on the ridges, an overcast sky; the far
// mountains fade into the rain. No sun: the light is the overcast sky's. The noise and the tone curve are
// the fuji-like scene's (CC0). Rendered by madoverse-render-landscape; the rain itself (falling streaks,
// drops on the glass, its sound) is the pack's motion and sound (madoverse-make-miniature --kind door-rain).
// World: metres, +y up; azimuth 0 looks along -z (down the valley) and +x is to the right.

out vec4 fragColor;

uniform ivec2 uImageSize;
uniform ivec2 uTileOrigin;
uniform int uTileH;
uniform int uProjection;    // 0 equirectangular, 1 perspective
uniform float uHfovDeg;
uniform vec2 uViewTurnDeg;  // azimuth (+ right; also the centre of an equirectangular image), elevation (perspective)
uniform vec2 uJitter;
uniform int uPass;
uniform int uMode;          // 0 colour; 2 ambient irradiance
uniform float uWeight;
uniform float uExposure;
uniform vec3 uAmbient;
uniform vec3 uEye;          // default (0, 32, 0): a veranda on the valley's side (madoverse-render-landscape --eye)
#define EYE uEye

const float PI = 3.14159265359;
const float R_EFF = 7.4e6;
const float WINDOW_LIGHT = 0.55;
const float H_TOP = 1500.0;            // nothing of the land rises above this
const vec3 SKY_LIGHT_DIR = vec3(0.18, 0.95, 0.25); // the brighter part of the overcast (normalised below)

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

// ---- the valley ---------------------------------------------------------------------------------
// The valley runs ahead (-z) and behind, winding; its flat floor (paddies, y about 0) widens away from
// the veranda. Steep mountains rise on both sides, a higher range closes it far ahead.
float axisX(float z) { return 260.0 * sin(z / 2300.0) - 180.0 * sin(z / 5100.0 + 1.0); }
float floorHalfWidth(float z) { return 230.0 + 0.07 * abs(z) + 60.0 * vnoise(vec2(z / 900.0, 3.0)); }
float curveDrop(float r) { return r * r / (2.0 * R_EFF); }

float mountainH(vec2 p) {
    float z = -p.y;
    float d = abs(p.x - axisX(z)) - floorHalfWidth(z);
    float rise = smoothstep(-40.0, 900.0, d);
    float ridge = 620.0 + 380.0 * fbm(vec2(z / 3200.0, sign(p.x - axisX(z)) * 7.0), 3);
    float body = ridge * pow(rise, 0.8) * (0.62 + 0.55 * erosion(p / 1300.0 + vec2(4.0, 1.0), 7));
    // spurs: side ridges reaching into the valley
    body += 120.0 * smoothstep(0.55, 0.85, fbm(p / 650.0 + vec2(9.0, 3.0), 4)) * smoothstep(-120.0, 200.0, d);
    // the far range across the valley's end
    float far = 1100.0 * smoothstep(5200.0, 9000.0, z) * (0.55 + 0.6 * erosion(p / 2600.0 + vec2(2.0, 8.0), 6));
    return max(body, far);
}
float floorH(vec2 p) {
    // terraced paddies climb a little toward the slopes; a river channel in the middle
    float z = -p.y;
    float d = abs(p.x - axisX(z));
    float w = floorHalfWidth(z);
    float terrace = floor(6.0 * smoothstep(0.55 * w, w + 40.0, d)) * 1.4;
    float river = -2.2 * smoothstep(22.0, 10.0, abs(p.x - axisX(z) - 30.0 * sin(z / 400.0)));
    return terrace + river;
}
float groundH(vec2 p) { return max(mountainH(p), floorH(p)); }

// Paddies: rows of fields 14 to 26 m deep across the valley, each row cut into fields 20 to 60 m long
// at its own places, between low earthen banks; the rows bend a little with the land. Returns 1 inside
// a field (0 on a bank), the field's id in cellOut and the position in it (0..1) in fieldOut.
float paddy(vec2 p, out vec2 cellOut, out vec2 fieldOut) {
    vec2 q = p + vec2(0.0, 14.0 * sin(p.x / 230.0) + 9.0 * sin(p.x / 97.0 + 1.3));
    float rowH = 20.0;
    float row = floor(q.y / rowH);
    float depth = rowH * (0.7 + 0.3 * hash(ivec2(int(row), 5), 61));
    float fy = (q.y - row * rowH) / depth;
    float len = 20.0 + 40.0 * hash(ivec2(int(row), 7), 62);
    float shift = len * hash(ivec2(int(row), 9), 63);
    float col = floor((q.x + shift) / len);
    float fx = (q.x + shift) / len - col;
    cellOut = vec2(col, row);
    fieldOut = vec2(fx, fy);
    if (fy > 1.0) return 0.0;                              // a strip of bank between rows of different depth
    float bank = min(min(fx, 1.0 - fx) * len, min(fy, 1.0 - fy) * depth);
    return smoothstep(0.2, 0.45, bank);
}

// The village: houses along the foot of the slopes and on the terraces, gathered in clumps.
float villageDensity(vec2 p, float gh) {
    float z = -p.y;
    float d = abs(p.x - axisX(z)) - floorHalfWidth(z);
    float foot = smoothstep(-95.0, -35.0, d) * smoothstep(90.0, 15.0, d);
    float clumps = smoothstep(0.5, 0.64, fbm(p / 210.0 + vec2(3.0, 5.0), 3));
    float range = smoothstep(80.0, 160.0, length(p - EYE.xz)) * smoothstep(4500.0, 2500.0, length(p - EYE.xz));
    return foot * clumps * range * step(-1.0, gh);
}
float houseH(vec2 p, float gh, out vec3 info) {
    const float C = 15.0;
    vec2 cell = floor(p / C);
    ivec2 ci = ivec2(cell);
    vec2 f = p / C - cell;
    info = vec3(0.0);
    if (hash(ci, 31) > 0.62) return -1e9;                 // a garden, a lane
    vec2 lo = 0.10 + 0.15 * hash2(ci, 32), hi = 0.90 - 0.15 * hash2(ci, 33);
    if (any(lessThan(f, lo)) || any(greaterThan(f, hi))) return -1e9;
    bool alongX = hash(ci, 34) < 0.5;
    float storeys = hash(ci, 35) < 0.25 ? 2.0 : 1.0;
    float wall = 2.8 * storeys + 0.4;
    vec2 c = (lo + hi) * 0.5, e = (hi - lo) * 0.5;
    // a hipped tiled roof with eaves: the ridge along the long side
    float across = alongX ? abs(f.y - c.y) / e.y : abs(f.x - c.x) / e.x;
    float along = alongX ? abs(f.x - c.x) / e.x : abs(f.y - c.y) / e.y;
    float roof = 3.2 * clamp(min(1.0 - across, 1.4 * (1.0 - along)), 0.0, 1.0);
    info = vec3(roof > 0.02 ? 1.0 : 0.0, hash(ci, 36), storeys);
    return gh + wall + roof;
}
// Cedars (tall cones) cover the slopes; broadleaf crowns in the hollows and along the paddies.
float treeH(vec2 p, float gh, float slopeD, out float kind) {
    kind = 0.0;
    if (slopeD < -30.0) return -1e9;                      // the valley floor has no forest
    const float C = 7.0;
    vec2 cell = floor(p / C);
    ivec2 ci = ivec2(cell);
    vec2 c = (cell + 0.2 + 0.6 * hash2(ci, 41)) * C;
    float d = distance(p, c);
    float broad = smoothstep(0.55, 0.7, fbm(p / 260.0 + vec2(6.0, 2.0), 3)) + smoothstep(60.0, -20.0, slopeD) * 0.7;
    if (hash(ci, 42) < broad) {                          // a round broadleaf crown
        float R = 3.0 + 1.5 * hash(ci, 43), H = 9.0 + 5.0 * hash(ci, 44);
        float x = d / R;
        if (x > 1.0) return -1e9;
        kind = 2.0;
        return gh + H * (0.55 + 0.45 * sqrt(1.0 - x * x));
    }
    float R = 2.4 + 0.8 * hash(ci, 45), H = 17.0 + 11.0 * hash(ci, 46);
    float x = d / R;
    if (x > 1.0) return -1e9;
    kind = 1.0;
    return gh + H * (1.0 - x) * (0.94 + 0.06 * vnoise(p * 1.7));
}

struct Hit { float h; float ground; float village; float kind; vec3 binfo; float slopeD; };
Hit mapAt(vec2 p) {
    Hit o;
    float r = length(p - EYE.xz);
    float z = -p.y;
    o.slopeD = abs(p.x - axisX(z)) - floorHalfWidth(z);
    o.ground = groundH(p) - curveDrop(r);
    o.h = o.ground;
    o.village = 0.0; o.kind = 0.0; o.binfo = vec3(0.0);
    if (r < 7000.0) {
        o.village = villageDensity(p, o.ground);
        if (o.village > 0.05) {
            float b = houseH(p, o.ground, o.binfo);
            if (b > o.h) { o.h = b; o.kind = -1.0; }
        }
        if (o.kind == 0.0) {
            float k;
            float t = treeH(p, o.ground, o.slopeD, k);
            if (t > o.h) { o.h = t; o.kind = k; }
        }
    }
    return o;
}
float mapH(vec3 p) { return mapAt(p.xz).h; }

float march(vec3 ro, vec3 rd, out bool hit) {
    hit = false;
    float t = 0.5, tPrev = 0.5;
    for (int i = 0; i < 2600; i++) {
        vec3 p = ro + rd * t;
        if ((rd.y >= 0.0 && p.y > H_TOP) || t > 40000.0) return -1.0;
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
        float minStep = 0.0012 * t + 0.02;
        bool among = p.y - o.ground < 30.0 && length(p.xz - EYE.xz) < 7000.0;
        t += among ? clamp(0.35 * dh, minStep, 0.4 + 0.0012 * t) : max(0.4 * dh, minStep);
    }
    return -1.0;
}

// ---- the overcast sky ---------------------------------------------------------------------------
// A low, even cloud deck (nimbostratus): brighter toward the horizon and a little toward where the sun
// is behind it, darker folds underneath, ragged scud lower down.
vec3 skyColour(vec3 rd) {
    float up = max(rd.y, 0.0);
    vec3 horizon = vec3(0.50, 0.53, 0.56), zenith = vec3(0.30, 0.33, 0.37);
    vec3 col = mix(horizon, zenith, pow(up, 0.55));
    vec3 L = normalize(SKY_LIGHT_DIR);
    col *= 1.0 + 0.22 * pow(max(dot(rd, L), 0.0), 3.0);
    if (rd.y > 0.003) {
        float tc = (900.0 - EYE.y) / rd.y;
        vec2 q = rd.xz * tc / 2600.0;
        float w = fbm(q * 0.6 + vec2(3.0, 1.0), 4);
        float n = fbm(q + 1.3 * vec2(w, -w), 6);
        float fold = smoothstep(0.35, 0.75, n);
        col *= mix(1.08, 0.72, fold) * mix(1.0, 0.96, smoothstep(0.02, 0.4, up));
        // scud: lighter rags drifting lower down
        float ts = (420.0 - EYE.y) / rd.y;
        vec2 s = rd.xz * ts / 700.0;
        float rag = smoothstep(0.58, 0.78, fbm(s + vec2(8.0, 2.0), 5)) * smoothstep(0.003, 0.05, rd.y) * smoothstep(40000.0, 8000.0, ts);
        col = mix(col, horizon * 1.08, 0.55 * rag);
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
            sum += skyColour(vec3(ce * sin(a), se, -ce * cos(a)));
        }
    return sum / 192.0 * PI;
}

// ---- rain and mist in the air -------------------------------------------------------------------
// Rain haze thickens with distance; low clouds sit on the slopes (a band around 260 to 520 m with ragged
// holes) and mist lies over the paddies. Integrated along the view in steps that crowd near the eye.
float mistDensity(vec3 p) {
    float haze = 1.0 / 5200.0;                                           // the rain itself
    float bank = exp(-sq((p.y - 360.0) / 110.0)) * smoothstep(0.45, 0.70, fbm(p.xz / 900.0 + vec2(p.y / 500.0, 2.0), 5));
    float ground = exp(-max(p.y, 0.0) / 10.0) * smoothstep(0.45, 0.75, fbm(p.xz / 300.0 + vec2(5.0, 9.0), 4));
    return haze + bank / 200.0 + ground / 1400.0;
}
void mist(vec3 ro, vec3 rd, float tEnd, out vec3 inscat, out float trans) {
    const int N = 40;
    float od = 0.0;
    vec3 sum = vec3(0.0);
    float prev = 0.0;
    vec3 light = skyColour(normalize(vec3(rd.x, 0.15, rd.z))) * 1.02; // the mist glows with the overcast around it
    for (int i = 0; i < N; i++) {
        float f = (float(i) + 0.5 + 0.5 * (hash(ivec2(gl_FragCoord.xy) + ivec2(uPass * 37, i), 77) - 0.5)) / float(N);
        float t1 = tEnd * f * f;
        float ds = t1 - prev;
        prev = t1;
        float dens = mistDensity(ro + rd * t1);
        float a = exp(-od);
        sum += light * dens * ds * a;
        od += dens * ds;
    }
    inscat = sum;
    trans = exp(-od);
}

// ---- shading --------------------------------------------------------------------------------------
vec3 normalAt(vec3 p, float t) {
    float e = max(0.04, 0.0009 * t);
    float hx = mapH(p + vec3(e, 0.0, 0.0)) - mapH(p - vec3(e, 0.0, 0.0));
    float hz = mapH(p + vec3(0.0, 0.0, e)) - mapH(p - vec3(0.0, 0.0, e));
    return normalize(vec3(-hx, 2.0 * e, -hz));
}
// Sky occlusion: how much of the overcast a point sees (the hills and the trees around it).
float skyView(vec3 p, vec3 n) {
    float vis = 0.0;
    for (int i = 0; i < 6; i++) {
        float a = float(i) * PI / 3.0;
        vec3 d = normalize(vec3(cos(a), 0.6, sin(a)) + n * 0.6);
        float t = 2.0, open = 1.0;
        for (int k = 0; k < 10; k++) {
            vec3 q = p + d * t;
            open = min(open, clamp((q.y - mapH(q)) / (0.25 * t) + 0.2, 0.0, 1.0));
            t *= 1.8;
        }
        vis += open;
    }
    return 0.35 + 0.65 * vis / 6.0;
}
vec3 waterColour(vec3 p, vec3 rd, float t) {
    // still water with rain rings near by: the sky's reflection, a little of the mud below
    vec3 nd = vnoised(p.xz / 0.9) + 0.5 * vnoised(p.xz / 0.35 + 7.0);
    float near = smoothstep(260.0, 20.0, t);
    vec3 n = normalize(vec3(-0.05 * nd.y * near, 1.0, -0.05 * nd.z * near));
    vec3 r = reflect(rd, n);
    r.y = abs(r.y) + 0.004;
    float cosi = clamp(dot(-rd, n), 0.0, 1.0);
    float F = 0.02 + 0.98 * pow(1.0 - cosi, 5.0);
    vec3 sky = skyColour(r);
    vec3 below = vec3(0.10, 0.09, 0.07) * uAmbient / PI;
    return mix(below, sky * 0.92, F);
}
vec3 shadeLand(vec3 p, vec3 rd, float t, Hit h) {
    vec3 n = normalAt(p, t);
    float slope = 1.0 - n.y;
    vec3 L = normalize(SKY_LIGHT_DIR);
    float occl = t < 2500.0 ? skyView(p + n * 0.5, n) : 0.85;
    vec3 light = uAmbient / PI * (0.62 + 0.38 * n.y) * occl * (1.0 + 0.25 * max(dot(n, L), 0.0));
    vec3 glow = vec3(0.0);
    vec3 alb;
    // the far forest seen as texture: cedar dark green with lighter broadleaf patches
    vec3 cedar = vec3(0.045, 0.075, 0.045), broad = vec3(0.11, 0.16, 0.07);
    float patchy = smoothstep(0.5, 0.75, fbm(p.xz / 260.0 + vec2(6.0, 2.0), 4));
    vec3 forest = mix(cedar, broad, patchy) * (0.8 + 0.4 * vnoise(p.xz / 9.0));
    vec3 rock = vec3(0.24, 0.23, 0.21) * (0.8 + 0.4 * vnoise(p.xz / 5.0));
    if (h.kind == -1.0) {                                // a house: dark tiles, wood and plaster walls
        bool roof = p.y - h.ground > 2.8 * h.binfo.z + 0.38; // by height: the normal is noisy at the eaves
        float k = h.binfo.y;
        vec3 wall = k < 0.45 ? vec3(0.28, 0.20, 0.14) : k < 0.8 ? vec3(0.78, 0.76, 0.70) : vec3(0.42, 0.34, 0.26);
        vec3 tiles = mix(vec3(0.16, 0.17, 0.19), vec3(0.22, 0.23, 0.25), vnoise(p.xz * 2.0));
        tiles *= 0.85 + 0.15 * step(0.5, fract((p.x + p.z) * 3.3));    // tile courses
        alb = roof ? tiles : wall;
        if (!roof && t > 180.0) alb *= 0.8;                // windows too small to draw: a little darker
        if (!roof && t <= 180.0) {
            vec2 wq = vec2(p.x + p.z, p.y - h.ground) / vec2(3.1, 2.8);
            vec2 w = fract(wq);
            if (all(greaterThan(w, vec2(0.18, 0.25))) && all(lessThan(w, vec2(0.82, 0.8))) && hash(ivec2(floor(wq)), 53) < 0.55) {
                alb = vec3(0.10, 0.09, 0.08);
                if (hash(ivec2(floor(wq)) + ivec2(0, 7919), 51) < 0.16) glow = vec3(1.0, 0.72, 0.42) * (0.35 + 0.4 * hash(ivec2(floor(wq)), 52));
            }
        }
        light *= 0.9;
    } else if (h.kind == 1.0) {                          // a cedar
        alb = cedar * (0.75 + 0.5 * vnoise(p.xz * 2.2 + p.y * 0.7)) * (0.7 + 0.3 * smoothstep(0.0, 20.0, p.y - h.ground));
    } else if (h.kind == 2.0) {                          // a broadleaf crown
        alb = broad * (0.75 + 0.5 * vnoise(p.xz * 1.5 + p.y));
    } else if (h.slopeD > -30.0 && p.y > 4.0) {          // a slope seen from afar: forest, rock on the steep
        alb = mix(forest, rock, smoothstep(0.55, 0.8, slope));
    } else {                                             // the valley floor: banks and paddies
        vec2 cell, field;
        float inField = paddy(p.xz, cell, field);
        ivec2 ci = ivec2(cell);
        if (h.ground < -0.8) return waterColour(p, rd, t) * vec3(0.92, 0.95, 0.93); // the river
        // flooded fields with young rice in rows (dense in some, barely planted in others), a few fallow
        float planted = hash(ci, 71);
        vec3 bank = vec3(0.085, 0.10, 0.05) * (0.8 + 0.4 * vnoise(p.xz / 1.5));
        vec3 rice = vec3(0.065, 0.10, 0.035) * (0.8 + 0.4 * vnoise(p.xz * 2.5));
        if (inField > 0.5 && n.y > 0.97) {
            // rows 0.3 m apart along the field: seen from far they blend into the water as a green tint
            vec2 hill = abs(fract(vec2(p.x / 0.3, p.z / 0.15 + 0.3 * vnoise(p.xz))) - 0.5) * 2.0; // hills of seedlings
            float plant = smoothstep(0.75, 0.35, max(hill.x, 0.6 * hill.y));
            float cover = planted < 0.25 ? 0.85 : planted < 0.75 ? 0.35 + 0.3 * planted : 0.05;
            float far = smoothstep(12.0, 60.0, t);
            float green = mix(plant, 0.6, far) * cover;
            return mix(waterColour(p, rd, t), rice * light, clamp(green, 0.0, 1.0));
        }
        alb = mix(bank, vec3(0.08, 0.075, 0.055), inField);
    }
    return alb * light + glow * WINDOW_LIGHT;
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
    vec3 col;
    float tEnd;
    if (!hit) {
        col = skyColour(rd);
        tEnd = rd.y > 0.0 ? min((900.0 - EYE.y) / max(rd.y, 1e-4), 20000.0) : 20000.0;
    } else {
        vec3 p = EYE + rd * t;
        col = shadeLand(p, rd, t, mapAt(p.xz));
        tEnd = t;
    }
    vec3 ins;
    float tr;
    mist(EYE, rd, tEnd, ins, tr);
    col = col * tr + ins;
    fragColor = vec4(aces(col * uExposure) * uWeight, uWeight);
}
