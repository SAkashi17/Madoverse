// The window's drawing (the Window's raster renderer, src/madoverse/scene_gl.cpp and raster.cpp, in Metal): the
// direction background looked up per pixel through the screen rectangle, image planes and vertex-coloured meshes in W
// with the window projection (reversed depth), the rain's particles, then the drops on the glass over the drawn picture.
// Textures hold linear premultiplied light (sRGB-coded); the targets are sRGB, so blending and filtering happen in
// linear light and a flat colour reads back as given.
// The source is compiled when the app starts (MTLDevice.makeLibrary(source:)), so building the app needs no Metal
// toolchain.

let shaderSource = """
#include <metal_stdlib>
using namespace metal;

struct NodeVertex {
    float3 position [[attribute(0)]];
    float2 uv [[attribute(1)]];
    float4 colour [[attribute(2)]];
};

struct NodeOut {
    float4 position [[position]];
    float2 uv;
    float4 colour;
};

struct NodeUniforms {
    float4x4 viewProjection;
    float4 lightScale;   // rgb, unused
    int hasTexture;
    int opaqueNode;
    int checkInside;     // planes: nothing outside the image's rectangle
    int unused;
};

vertex NodeOut nodeVertex(NodeVertex in [[stage_in]], constant NodeUniforms& u [[buffer(1)]]) {
    NodeOut out;
    out.position = u.viewProjection * float4(in.position, 1.0);
    out.uv = in.uv;
    out.colour = in.colour;
    return out;
}

static bool inside(float2 t) { return t.x >= 0.0 && t.y >= 0.0 && t.x <= 1.0 && t.y <= 1.0; }

fragment float4 nodeFragment(NodeOut in [[stage_in]], constant NodeUniforms& u [[buffer(1)]],
                             texture2d<float> mainTexture [[texture(0)]], sampler s [[sampler(0)]]) {
    // Sampled unconditionally: a sample inside a per-pixel condition has undefined derivatives at a border.
    float4 t = mainTexture.sample(s, in.uv);
    float4 c = float4(in.colour.rgb * in.colour.a, in.colour.a);
    if (u.hasTexture == 1) c *= (u.checkInside == 0 || inside(in.uv)) ? t : float4(0.0);
    c.rgb *= u.lightScale.rgb;
    if (u.opaqueNode == 1) c.a = 1.0;
    else if (c.a <= 0.0) discard_fragment();
    return c;
}

struct FullscreenOut {
    float4 position [[position]];
};

vertex FullscreenOut fullscreenVertex(uint vid [[vertex_id]]) {
    float2 p = float2(float((vid << 1) & 2), float(vid & 2));
    FullscreenOut out;
    out.position = float4(p * 2.0 - 1.0, 0.0, 1.0);
    return out;
}

struct BackgroundUniforms {
    float4 eye, corner, right, up;   // W (turned back for a level scene), xyz
    float4 worldToSource0, worldToSource1, worldToSource2;   // columns
    float4 lightScale;
    float2 viewport;
};

// The direction background: the view direction of each pixel through the screen rectangle, turned into S and looked
// up in a 360x180 equirectangular image (u = 0.5 straight ahead along -Z_S, growing to the right; v = 0 at the
// zenith). Gradients are taken across the 0/360 seam from the wrapped coordinate, so the mip level does not jump.
fragment float4 backgroundFragment(FullscreenOut in [[stage_in]], constant BackgroundUniforms& u [[buffer(0)]],
                                   texture2d<float> panorama [[texture(0)]], sampler s [[sampler(0)]]) {
    float2 f = float2(in.position.x / u.viewport.x, 1.0 - in.position.y / u.viewport.y);   // from the bottom-left
    float3 d = normalize(u.corner.xyz + u.right.xyz * f.x + u.up.xyz * f.y - u.eye.xyz);
    float3x3 toSource = float3x3(u.worldToSource0.xyz, u.worldToSource1.xyz, u.worldToSource2.xyz);
    float3 v = toSource * d;
    float lon = atan2(v.x, -v.z);
    float lat = asin(clamp(v.y, -1.0, 1.0));
    float2 uv = float2(0.5 + lon / 6.283185307, 0.5 - lat / 3.141592654);
    float2 wrapped = float2(fract(uv.x + 0.5), uv.y);
    float2 dx = dfdx(uv), dy = dfdy(uv), dxw = dfdx(wrapped), dyw = dfdy(wrapped);
    if (abs(dxw.x) < abs(dx.x)) dx.x = dxw.x;
    if (abs(dyw.x) < abs(dy.x)) dy.x = dyw.x;
    float4 c = panorama.sample(s, uv, gradient2d(dx, dy));
    return float4(c.rgb * u.lightScale.rgb, 1.0);
}

// The drawn picture to the screen (both sRGB: read linear, written linear).
fragment float4 compositeFragment(FullscreenOut in [[stage_in]], texture2d<float> picture [[texture(0)]]) {
    return picture.read(uint2(in.position.xy));
}

// Raindrops on the glass (SPEC 12.8, F58): one instanced quad per drop. Each drop is a small water lens: the view
// bends at the cap (its edge meets the glass at 60 degrees, n 1.33), leaves through the flat glass, and reads the
// picture as drawn that far away - the scene behind, small and upside down (glassDropRefraction, the same formula).
// The rim is darker, a highlight faces up the glass, the bottom gathers a little light. Pixel axes from the bottom-left.
struct Drop {
    float4 drop;    // centre x, y (px), radius across (px), stretch along the flow
    float4 shape;   // flow x, y (unit, pixel axes), alpha, unused
};

struct GlassUniforms {
    float2 size;
    float2 up;
    float depthPx;
    float fade;
};

struct GlassOut {
    float4 position [[position]];
    float2 local;
    float4 drop [[flat]];
    float4 shape [[flat]];
};

vertex GlassOut glassVertex(uint vid [[vertex_id]], uint iid [[instance_id]], const device Drop* drops [[buffer(0)]],
                            constant GlassUniforms& u [[buffer(1)]]) {
    Drop d = drops[iid];
    float2 corner = float2(float(vid & 1), float((vid >> 1) & 1)) * 2.0 - 1.0;
    float pad = 1.0 + 2.0 / max(d.drop.z, 0.5);
    float2 f = d.shape.xy, a = float2(-f.y, f.x);
    GlassOut out;
    out.local = corner * pad;
    float2 p = d.drop.xy + a * (out.local.x * d.drop.z) + f * (out.local.y * d.drop.z * d.drop.w);
    out.position = float4(p / u.size * 2.0 - 1.0, 0.0, 1.0);
    out.drop = d.drop;
    out.shape = d.shape;
    return out;
}

fragment float4 glassFragment(GlassOut in [[stage_in]], constant GlassUniforms& u [[buffer(1)]],
                              texture2d<float> source [[texture(0)]], sampler s [[sampler(0)]]) {
    float rho = length(in.local);
    float edge = 1.5 / max(in.drop.z, 0.5);
    float coverage = 1.0 - smoothstep(1.0 - edge, 1.0, rho);
    if (coverage <= 0.0) discard_fragment();
    float2 f = in.shape.xy, a = float2(-f.y, f.x);
    float2 r = rho > 1.0 ? in.local / rho : in.local;
    float2 nl = r * 0.8660254;
    float3 n = float3(a * nl.x + f * nl.y, sqrt(max(0.0, 1.0 - dot(nl, nl))));
    float3 t = refract(float3(0.0, 0.0, -1.0), n, 1.0 / 1.33);
    float2 side = t.xy * 1.33;
    float tz = sqrt(max(1e-6, 1.0 - dot(side, side)));
    float2 fromBottom = float2(in.position.x, u.size.y - in.position.y) + side / tz * u.depthPx;
    float3 seen = source.sample(s, float2(fromBottom.x / u.size.x, 1.0 - fromBottom.y / u.size.y)).rgb;
    float rim = smoothstep(0.55, 1.0, rho);
    float3 c = seen * (1.0 - 0.5 * rim);
    float spec = pow(max(dot(n, normalize(float3(u.up * 0.55, 1.0))), 0.0), 70.0);
    float gather = smoothstep(0.5, 0.95, rho) * max(0.0, r.y);
    c += float3(0.85) * spec * u.fade + seen * 0.3 * gather;
    return float4(c, coverage * in.shape.z);
}
"""
