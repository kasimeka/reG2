#include "gl_renderer.hpp"
#include <algorithm>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <string>


namespace
{
// Faithful path: kept exactly as validated against the reference (any change of the varyings can
// move a rasterisation tie).
const char* kFaithfulVS =
    "layout(location = 0) in vec3 aPos;\n"
    "layout(location = 1) in vec4 aCol;\n"
    "layout(location = 2) in vec2 aUV;\n"
    "layout(location = 9) in float aLayer;\n"
    "uniform vec2 uScale;\n"
    "uniform vec2 uOffset;\n"
    "out vec4 vCol;\n"
    "out vec2 vUV;\n"
    "flat out float vLayer;\n"
    "void main()\n"
    "{\n"
    "    float w = 1.0 / max(aPos.z, 1e-7);\n"
    "    vec2 p = (aPos.xy + uOffset) * uScale;\n"
    "    gl_Position = vec4((p.x - 1.0) * w, (p.y - 1.0) * w, 0.0, w);\n"
    "    vCol = aCol;\n"
    "    vUV = aUV;\n"
    "    vLayer = aLayer;\n"
    "}\n";

// Smooth magnification for the menus: the colour is the bilinear mix of the visible texels only
// (transparent texels keep their palette colour), and the edge is one screen pixel wide where the
// bilinear alpha crosses one half, so magnified glyphs are neither blurred nor blocky. Opaque
// texels get the plain bilinear sample.
// uSmooth 2 (SHARP BILINEAR): each texel's centre sampled as is, blended only over a screen pixel at its edges.
// uSmooth 0: the plain sample, without the others' cost.
#define SMOOTH_SAMPLE \
    "uniform int uSmooth;\n" \
    "vec4 SmoothSample(vec2 uv)\n" \
    "{\n" \
    "    if (uSmooth == 0)\n" \
    "        return texture(uTex, vec3(uv, vLayer));\n" \
    "    vec2 size = vec2(textureSize(uTex, 0).xy);\n" \
    "    vec2 p = uv * size - 0.5;\n" \
    "    vec2 fw = max(fwidth(p), vec2(1e-6));\n" \
    "    if (uSmooth == 2)\n" \
    "        uv = (floor(p) + clamp((fract(p) - 0.5) / fw + 0.5, 0.0, 1.0) + 0.5) / size;\n" \
    "    vec4 c = texture(uTex, vec3(uv, vLayer));\n" \
    "    float scale = 1.0 / max(fw.x, fw.y);\n" \
    "    if (uSmooth != 1 || scale <= 1.0 || c.a >= 0.999)\n" \
    "        return c;\n" \
    "    ivec2 i0 = ivec2(floor(p));\n" \
    "    ivec2 hi = ivec2(size) - 1;\n" \
    "    vec2 f = fract(p);\n" \
    "    vec4 t00 = texelFetch(uTex, ivec3(clamp(i0, ivec2(0), hi), int(vLayer)), 0);\n" \
    "    vec4 t10 = texelFetch(uTex, ivec3(clamp(i0 + ivec2(1, 0), ivec2(0), hi), int(vLayer)), 0);\n" \
    "    vec4 t01 = texelFetch(uTex, ivec3(clamp(i0 + ivec2(0, 1), ivec2(0), hi), int(vLayer)), 0);\n" \
    "    vec4 t11 = texelFetch(uTex, ivec3(clamp(i0 + ivec2(1, 1), ivec2(0), hi), int(vLayer)), 0);\n" \
    "    vec4 w = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);\n" \
    "    vec4 wa = w * vec4(t00.a, t10.a, t01.a, t11.a);\n" \
    "    float a = wa.x + wa.y + wa.z + wa.w;\n" \
    "    vec3 rgb = (t00.rgb * wa.x + t10.rgb * wa.y + t01.rgb * wa.z + t11.rgb * wa.w) / max(a, 1e-5);\n" \
    "    float e = 0.5 / scale;\n" \
    "    return vec4(rgb, smoothstep(0.5 - e, 0.5 + e, a));\n" \
    "}\n"

const char* kFaithfulFS =
    "uniform sampler2DArray uTex;\n"
    "flat in float vLayer;\n"
    SMOOTH_SAMPLE
    "uniform int uUseTex;\n"
    "uniform float uSampleShift;\n"
    "in vec4 vCol;\n"
    "in vec2 vUV;\n"
    "out vec4 oColor;\n"
    "void main()\n"
    "{\n"
    "    vec2 uv = vUV - (dFdx(vUV) + dFdy(vUV)) * uSampleShift;\n"
    "    vec4 t = uUseTex != 0 ? SmoothSample(uv) : vec4(1.0);\n"
    "    oColor = t * vCol;\n"
    "}\n";

// Enhanced path (bloom output, per pixel lighting).
const char* kSceneVS =
    "layout(location = 0) in vec3 aPos;\n"
    "layout(location = 1) in vec4 aCol;\n"
    "layout(location = 2) in vec2 aUV;\n"
    "layout(location = 3) in vec3 aWorld;\n"
    "layout(location = 4) in vec4 aUnlit;\n"
    "layout(location = 5) in float aShade;\n"
    "layout(location = 6) in float aLit;\n"
    "layout(location = 7) in float aAo;\n"
    "layout(location = 8) in uvec2 aLights;\n"
    "layout(location = 9) in float aLayer;\n"
    "layout(location = 10) in float aFace;\n"
    "uniform vec2 uScale;\n"
    "uniform vec2 uOffset;\n"
    "out vec4 vCol;\n"
    "out vec2 vUV;\n"
    "out vec3 vWorld;\n"
    "flat out float vFace;\n"
    "out vec4 vUnlit;\n"
    "out float vShade;\n"
    "out float vLit;\n"
    "out float vAo;\n"
    "flat out uvec2 vLights;\n"
    "flat out float vLayer;\n"
    "void main()\n"
    "{\n"
    "    float w = 1.0 / max(aPos.z, 1e-7);\n"
    "    vec2 p = (aPos.xy + uOffset) * uScale;\n"
    "    gl_Position = vec4((p.x - 1.0) * w, (p.y - 1.0) * w, 0.0, w);\n"
    "    vCol = aCol;\n"
    "    vUV = aUV;\n"
    "    vWorld = aWorld;\n"
    "    vUnlit = aUnlit;\n"
    "    vShade = aShade;\n"
    "    vLit = aLit;\n"
    "    vAo = aAo;\n"
    "    vLights = aLights;\n"
    "    vLayer = aLayer;\n"
    "    vFace = aFace;\n"
    "}\n";

// Per pixel lighting is the original's LightVertex formula with a real square root.
const char* kSceneFS =
    "uniform sampler2DArray uTex;\n"
    "flat in float vLayer;\n"
    SMOOTH_SAMPLE
    "uniform int uUseTex;\n"
    "uniform float uSampleShift;\n"
    "uniform int uAdditive;\n"
    "uniform int uPerPixel;\n"
    "uniform vec3 uAmbient;\n"
    "vec3 gHaze;\n"
    "uniform float uUnlitAmbient;\n"
    "layout(std140) uniform Lights\n"
    "{\n"
    "    vec4 uLightPos[MAX_LIGHTS];\n" // xyz, radius
    "    vec4 uLightCol[MAX_LIGHTS];\n" // rgb * brightness, the height it fades out above
    "    vec4 uLightDir[MAX_LIGHTS];\n" // beam direction xy, width, 1 for a beam
    "};\n"
    // The lights binned in LIGHT_GRID cells a side over the lights' extent (GLRenderer::BinLights): per cell its first
    // index in uLightIndex and how many, each list in the lights' order.
    "uniform highp usampler2D uLightCell;\n"
    "uniform highp usampler2D uLightIndex;\n"
    "uniform vec4 uLightGrid;\n" // origin xy, cells per block xy
    "in vec4 vCol;\n"
    "in vec2 vUV;\n"
    "in vec3 vWorld;\n"
    "in vec4 vUnlit;\n"
    "in float vShade;\n"
    "in float vLit;\n"
    "in float vAo;\n"
    "flat in uvec2 vLights;\n"
    "flat in float vFace;\n"
    "uniform sampler3D uAoSides;\n"
    "uniform sampler3D uAoUp;\n"
    "uniform vec3 uAoGrid;\n"
    "uniform float uAo;\n"
    "uniform int uAoDebug;\n"
    "layout(location = 0) out vec4 oColor;\n"
    "layout(location = 1) out vec4 oBloom;\n"
    "layout(location = 2) out vec4 oShadow;\n"
    "#ifdef SCENE_UNLIT\n"
    "#define PIXEL_LIT false\n"
    "#else\n"
    "#define PIXEL_LIT (uPerPixel != 0 && vLit > 0.5)\n"
    "#endif\n"
    // The light i at vWorld, as LightVertex in gbh_api.cpp: a beam's into spots (and a little into gHaze), the others'
    // into acc. smoke 1: a particle (FLAG_TINTED in gbh_api.cpp), above the lights' ceilings.
    "void AddLight(int i, float smoke, inout vec3 acc, inout vec3 spots)\n"
    "{\n"
    "    vec3 d = vWorld - uLightPos[i].xyz;\n"
    "    float d2 = dot(d, d);\n"
    "    float r = uLightPos[i].w;\n"
    "    if (d2 <= r * r)\n"
    "    {\n"
    "        float dist = sqrt(d2);\n"
    "        float att = (r - dist) / max(r, 1e-6);\n"
    // As BelowCeiling in gbh_api.cpp.
    "        float below = smoke > 0.5 ? 1.0 : 1.0 - smoothstep(uLightCol[i].w, uLightCol[i].w + 0.4, vWorld.z);\n"
    "        vec4 s = uLightDir[i];\n"
    "#ifndef SCENE_NOBEAM\n"
    "        if (s.w > 0.0)\n"
    "        {\n"
    // As Beam in gbh_api.cpp.
    "            float along = dot(d.xy, s.xy);\n"
    "            float ahead = max(along, 0.0);\n"
    "            float sigma = s.z + 0.58 * ahead;\n"
    "            float cone = exp(-ahead / (0.33 * r) - max(dot(d.xy, d.xy) - along * along, 0.0) / (2.0 * sigma * sigma));\n"
    "            float glow = exp(-dot(d.xy, d.xy) / 0.0288);\n"
    "            float beam = smoothstep(-0.02, 0.08, along) * (1.0 - smoothstep(0.7 * r, r, along)) * (cone + glow) * below;\n"
    // A little of a beam's light is added as haze, on top of lighting the texture.
    "            spots += uLightCol[i].rgb * beam;\n"
    "            gHaze += uLightCol[i].rgb * beam * 0.12;\n"
    "        }\n"
    "        else\n"
    "#endif\n"
    "        if (att > 0.0) acc += uLightCol[i].rgb * att * below;\n"
    "    }\n"
    "}\n"
    "vec3 LightSum(float smoke)\n"
    "{\n"
    "    vec3 acc = vec3(0.0);\n"
    "    vec3 spots = vec3(0.0);\n"
    "    gHaze = vec3(0.0);\n"
    // The primitive's own list (RVertex::lights): the grid's lights that can reach it, in the same order.
    "    if (vLights.x != 0xFFFFFFFFu)\n"
    "    {\n"
    "        for (int k = 0; k < 8; k++)\n"
    "        {\n"
    "            uint b = ((k < 4 ? vLights.x : vLights.y) >> uint(8 * (k & 3))) & 255u;\n"
    "            if (b == 0u) break;\n"
    "            AddLight(int(b) - 1, smoke, acc, spots);\n"
    "        }\n"
    "        return acc + min(spots, vec3(0.6));\n"
    "    }\n"
    "    ivec2 cell = ivec2(floor((vWorld.xy - uLightGrid.xy) * uLightGrid.zw));\n"
    "    if (any(lessThan(cell, ivec2(0))) || any(greaterThanEqual(cell, ivec2(LIGHT_GRID)))) return vec3(0.0);\n"
    "    uvec2 range = texelFetch(uLightCell, cell, 0).rg;\n"
    "    for (uint k = range.x; k < range.x + range.y; k++)\n"
    "    {\n"
    "        AddLight(int(texelFetch(uLightIndex, ivec2(int(k % uint(LIGHT_INDEX_WIDTH)), int(k / uint(LIGHT_INDEX_WIDTH))), 0).r), smoke, acc, spots);\n"
    "    }\n"
    "    return acc + min(spots, vec3(0.6));\n" // kSpotCap in gbh_api.cpp
    "}\n"
    // The texture's alpha averaged over a square of that radius in texels; outside the texture is transparent.
    "float SoftAlpha(vec2 uv, float radius)\n"
    "{\n"
    "    vec2 texel = 1.0 / vec2(textureSize(uTex, 0).xy);\n"
    "    int n = int(clamp(ceil(radius), 1.0, 4.0));\n"
    "    vec2 stepUV = texel * (radius / float(n));\n"
    "    float sum = 0.0;\n"
    "    for (int y = -n; y <= n; y++)\n"
    "    {\n"
    "        for (int x = -n; x <= n; x++)\n"
    "        {\n"
    "            vec2 p = uv + vec2(float(x), float(y)) * stepUV;\n"
    "            vec2 inside = step(vec2(0.0), p) * step(p, vec2(1.0));\n"
    "            sum += textureLod(uTex, vec3(p, vLayer), 0.0).a * inside.x * inside.y;\n"
    "        }\n"
    "    }\n"
    "    return sum / float((2 * n + 1) * (2 * n + 1));\n"
    "}\n"
    // Occlusion's value for a face along an axis (1 to 6: +x, -x, +y, -y, +z, -z), without its blend's arithmetic.
    "float FaceOcclusion(float face)\n"
    "{\n"
    "    vec3 q = (floor(vWorld * 64.0) + 0.5) / 64.0;\n"
    "    if (face > 5.5) return 1.0;\n"
    "    if (face > 4.5) return 1.0 - uAo * textureLod(uAoUp, (vec3(q.xy, vWorld.z) * 2.0 + 0.5) / uAoGrid, 0.0).r;\n"
    "    if (face < 2.5)\n"
    "    {\n"
    "        vec4 s = textureLod(uAoSides, (vec3(vWorld.x, q.yz) * 2.0 + 0.5) / uAoGrid, 0.0);\n"
    "        return 1.0 - uAo * (face < 1.5 ? s.r : s.g);\n"
    "    }\n"
    "    vec4 s = textureLod(uAoSides, (vec3(q.x, vWorld.y, q.z) * 2.0 + 0.5) / uAoGrid, 0.0);\n"
    "    return 1.0 - uAo * (face < 3.5 ? s.b : s.a);\n"
    "}\n"
    // Ambient occlusion from the baked volumes (kAoBakeFS), per texel of the 64 per block as the tiles are drawn.
    // Slopes blend the axes they face, so that the facing's rounding never picks one axis per pixel.
    "float Occlusion(vec3 dx, vec3 dy)\n"
    "{\n"
    // vFace: the triangle's axis, as the derivatives' normal would give it (GLRenderer::DrawTriangles).
    "    if (vFace > 0.5) return FaceOcclusion(vFace);\n"
    "    vec3 n = cross(dx, dy);\n"
    "    if (dot(n, n) < 1e-24) return 1.0;\n"
    "    vec3 an = abs(n);\n"
    "    float major = max(an.x, max(an.y, an.z));\n"
    "    if (an.x + an.y + an.z - major < major * 1e-6)\n"
    "        return FaceOcclusion(an.x == major ? (n.x > 0.0 ? 1.0 : 2.0) : an.y == major ? (n.y > 0.0 ? 3.0 : 4.0) : (n.z > 0.0 ? 5.0 : 6.0));\n"
    "    vec3 a = abs(normalize(n));\n"
    "    vec3 w = a * a;\n"
    "    w *= w;\n"
    "    w *= w;\n"
    "    w /= w.x + w.y + w.z;\n"
    "    vec3 p = (floor(vWorld * 64.0) + 0.5) / 64.0;\n"
    "    float occ = 0.0;\n"
    "    if (w.z > 0.01 && n.z > 0.0) occ += w.z * textureLod(uAoUp, (vec3(p.xy, vWorld.z) * 2.0 + 0.5) / uAoGrid, 0.0).r;\n"
    "    if (w.x > 0.01)\n"
    "    {\n"
    "        vec4 s = textureLod(uAoSides, (vec3(vWorld.x, p.yz) * 2.0 + 0.5) / uAoGrid, 0.0);\n"
    "        occ += w.x * (n.x > 0.0 ? s.r : s.g);\n"
    "    }\n"
    "    if (w.y > 0.01)\n"
    "    {\n"
    "        vec4 s = textureLod(uAoSides, (vec3(p.x, vWorld.y, p.z) * 2.0 + 0.5) / uAoGrid, 0.0);\n"
    "        occ += w.y * (n.y > 0.0 ? s.b : s.a);\n"
    "    }\n"
    "    return 1.0 - uAo * occ;\n"
    "}\n"
    "void main()\n"
    "{\n"
    "    vec3 worldDx = vec3(0.0);\n"
    "    vec3 worldDy = vec3(0.0);\n"
    // Only Occlusion's blend reads them; vFace is the same over the primitive, so its quads all take this or not.
    "    if (vFace < 0.5)\n"
    "    {\n"
    "        worldDx = dFdx(vWorld);\n"
    "        worldDy = dFdy(vWorld);\n"
    "    }\n"
    "    vec2 uv = vUV - (dFdx(vUV) + dFdy(vUV)) * uSampleShift;\n"
    "#ifdef SCENE_SHADOW\n"
    "    {\n"
    // A shadow takes away the ambient light and half of the lights' (as in gbh_api.cpp).
    "        float a = SoftAlpha(uv, vCol.r * 255.0 / 32.0) * vCol.a;\n"
    "        if (uPerPixel != 0 && vLit > 0.5)\n"
    "        {\n"
    "            vec3 l = min(255.0 * LightSum(0.0) + uAmbient, vec3(255.0));\n"
    "            a *= 0.5 + 0.5 * min((uAmbient.r + uAmbient.g + uAmbient.b) / max(l.r + l.g + l.b, 1.0), 1.0);\n"
    "        }\n"
    "        oColor = vec4(0.0);\n"
    "        oBloom = vec4(0.0);\n"
    "        oShadow = vec4(a);\n"
    "        return;\n"
    "    }\n"
    "#else\n"
    "    vec4 t = uUseTex != 0 ? SmoothSample(uv) : vec4(1.0);\n"
    "    vec4 c = vCol;\n"
    // A tinted particle is alpha blended: where its texture is transparent it changes no target.
    "    if (vLit > 1.5 && t.a == 0.0) discard;\n"
    "    float ao = uAo > 0.0 && vAo > 0.0 ? Occlusion(worldDx, worldDy) : 1.0;\n"
    "    if (PIXEL_LIT)\n"
    "    {\n"
    // Ambient occlusion takes the ambient light and a quarter of the lights' (kAoOfLights in gbh_api.cpp). A tinted
    // particle (lit 2, FLAG_TINTED) has its colour multiplied by the ambient light too, takes twice the lights (they
    // light it through, not only its surface) and may be lit up to 3 times its colour (overbright, as Quake 3's).
    "        c = vec4(min((vShade * vUnlit.rgb * 255.0 * LightSum(vLit > 1.5 ? 1.0 : 0.0) * (vLit > 1.5 ? 2.0 : 1.0) * mix(1.0, ao, 0.25) + uAmbient * ao * (1.0 - (vLit > 1.5 ? 1.0 : uUnlitAmbient) * (1.0 - vUnlit.rgb))) / 255.0, vec3(vLit > 1.5 ? 3.0 : 1.0)), vUnlit.a);\n"
    "    }\n"
    "    else\n"
    "    {\n"
    "        c.rgb *= 1.0 - (1.0 - ao) * vAo;\n"
    "    }\n"
    "    oColor = t * c;\n"
    "    if (uAoDebug != 0 && vAo > 0.0) oColor.rgb = vec3(ao) * t.a;\n"
    "    if (PIXEL_LIT) oColor.rgb += min(gHaze, vec3(0.3)) * t.a;\n"
    "    oShadow = vec4(0.0, 0.0, 0.0, oColor.a);\n"
    // With a shadow mask, additive draws blend with (1, 1 - alpha): no alpha keeps them additive, and the
    // mask is lightened by their brightness, as a shadow under them would have been.
    "    if (uAdditive == 2)\n"
    "    {\n"
    "        oShadow.a = max(oColor.r, max(oColor.g, oColor.b));\n"
    "        oColor.a = 0.0;\n"
    "    }\n"
    "    oBloom = uAdditive != 0 ? oColor : vec4(0.0, 0.0, 0.0, oColor.a);\n"
    "#endif\n"
    "}\n";

// Fullscreen triangle; also composites the CPU surface (alpha 0 where the game did not write).
const char* kPresentVS =
    "out vec2 vUV;\n"
    "void main()\n"
    "{\n"
    "    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
    "    vUV = p;\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

const char* kPresentFS =
    "uniform sampler2D uTex;\n"
    "uniform vec3 uGamma;\n"
    "uniform int uFlipY;\n"
    "in vec2 vUV;\n"
    "layout(location = 0) out vec4 oColor;\n"
    "layout(location = 2) out vec4 oShadow;\n"
    "void main()\n"
    "{\n"
    "    vec2 uv = uFlipY != 0 ? vec2(vUV.x, 1.0 - vUV.y) : vUV;\n"
    "    vec4 c = texture(uTex, uv);\n"
    "    if (uGamma != vec3(1.0)) c.rgb = pow(c.rgb, 1.0 / uGamma);\n"
    "    oColor = c;\n"
    "    oShadow = vec4(0.0, 0.0, 0.0, c.a);\n"
    "}\n";

// Bloom: 4x4 box downsample (four bilinear taps), separable 9 tap gaussian, additive compose.
const char* kDownFS =
    "uniform sampler2D uTex;\n"
    "uniform vec2 uTexel;\n"
    "in vec2 vUV;\n"
    "out vec4 oColor;\n"
    "void main()\n"
    "{\n"
    "    oColor = 0.25 * (texture(uTex, vUV + uTexel * vec2(-1.0, -1.0)) + texture(uTex, vUV + uTexel * vec2(1.0, -1.0)) +\n"
    "                     texture(uTex, vUV + uTexel * vec2(-1.0, 1.0)) + texture(uTex, vUV + uTexel * vec2(1.0, 1.0)));\n"
    "}\n";

const char* kBlurFS =
    "uniform sampler2D uTex;\n"
    "uniform vec2 uStep;\n"
    "in vec2 vUV;\n"
    "out vec4 oColor;\n"
    "void main()\n"
    "{\n"
    "    const float w[5] = float[](0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216);\n"
    "    vec4 c = texture(uTex, vUV) * w[0];\n"
    "    for (int i = 1; i < 5; i++)\n"
    "    {\n"
    "        c += (texture(uTex, vUV + uStep * float(i)) + texture(uTex, vUV - uStep * float(i))) * w[i];\n"
    "    }\n"
    "    oColor = c;\n"
    "}\n";

// The finished frame in one pass, as it is presented: the soft shadow mask, then the bloom, then the gamma.
const char* kComposeFS =
    "uniform sampler2D uTex;\n"
    "uniform sampler2D uBloom;\n"
    "uniform sampler2D uShadow;\n"
    "uniform float uIntensity;\n" // 0 without bloom
    "uniform int uShadows;\n"
    "uniform vec3 uGamma;\n"
    "uniform int uFlipY;\n"
    "in vec2 vUV;\n"
    "out vec4 oColor;\n"
    "void main()\n"
    "{\n"
    "    vec2 uv = uFlipY != 0 ? vec2(vUV.x, 1.0 - vUV.y) : vUV;\n"
    "    vec3 c = texture(uTex, uv).rgb;\n"
    "    if (uShadows != 0) c *= 1.0 - texture(uShadow, uv).r;\n"
    "    if (uIntensity > 0.0) c = min(c + texture(uBloom, uv).rgb * (uIntensity * 2.0), vec3(1.0));\n"
    "    if (uGamma != vec3(1.0)) c = pow(c, 1.0 / uGamma);\n"
    "    oColor = vec4(c, 1.0);\n"
    "}\n";

// Ambient occlusion baked on a grid of half blocks, one z slice per draw: for each axis facing, how solid the map is
// on a ring of half a block round the point half a block out (never its own block): 0.5 on a wall's contact line,
// 0.75 in an inner corner, nothing a block away.
const char* kAoBakeFS =
    "uniform sampler3D uOcc;\n"
    "uniform vec3 uOccScale;\n"
    "uniform float uZ;\n"
    "layout(location = 0) out vec4 oSides;\n"
    "layout(location = 1) out vec4 oUp;\n"
    // How solid the map is at a point, trilinear between block centres.
    "float Solid(vec3 p)\n"
    "{\n"
    "    return textureLod(uOcc, p * uOccScale, 0.0).r;\n"
    "}\n"
    "float Occlusion(vec3 p, vec3 n, vec3 t1, vec3 t2)\n"
    "{\n"
    "    const vec2 ring[8] = vec2[](vec2(0.92388, 0.38268), vec2(0.38268, 0.92388), vec2(-0.38268, 0.92388), vec2(-0.92388, 0.38268),\n"
    "                                vec2(-0.92388, -0.38268), vec2(-0.38268, -0.92388), vec2(0.38268, -0.92388), vec2(0.92388, -0.38268));\n"
    "    float sum = 0.0;\n"
    "    for (int k = 0; k < 8; k++)\n"
    "    {\n"
    "        sum += Solid(p + n * 0.5 + (t1 * ring[k].x + t2 * ring[k].y) * 0.5);\n"
    "    }\n"
    "    return sum * 0.125;\n"
    "}\n"
    "void main()\n"
    "{\n"
    "    vec3 p = vec3(floor(gl_FragCoord.xy), uZ) * 0.5;\n"
    "    vec3 x = vec3(1.0, 0.0, 0.0), y = vec3(0.0, 1.0, 0.0), z = vec3(0.0, 0.0, 1.0);\n"
    "    oSides = vec4(Occlusion(p, x, y, z), Occlusion(p, -x, y, z), Occlusion(p, y, x, z), Occlusion(p, -y, x, z));\n"
    "    oUp = vec4(Occlusion(p, z, x, y));\n"
    "}\n";

const s32 kMaxBatchVerts = 6 * 4096;
const s32 kMaxLights = 256;
// Ambient occlusion textures' units (0 is the batch's texture, 1 the bloom's): the baked sides and up volumes, and
// the map's blocks they are baked from.
const s32 kAoSidesUnit = 2;
const s32 kAoUpUnit = 3;
const s32 kOcclusionUnit = 4;
// The light grid's (BinLights): cells a side, its two textures' units, the index texture's width.
const s32 kLightGrid = 32;
const s32 kLightCellUnit = 5;
const s32 kLightIndexUnit = 6;
const s32 kLightIndexWidth = 1024;
// The soft shadow mask's unit in the final pass (kComposeFS).
const s32 kComposeShadowUnit = 7;
const u32 kStateMipmap = 1u << 31; // the batch's texture has mip levels and is filtered
const u32 kStateUnlit = 1u << 30;  // no per pixel lighting (RVertex::lit 0): the enhanced program without it
const u32 kStateNoBeam = 1u << 29; // per pixel lighting without beams in RVertex::lights: the program without them

const GLenum kTextureMaxAnisotropy = 0x84FE;
const GLenum kMaxTextureMaxAnisotropy = 0x84FF;

// kSceneFS's vFace for a triangle: 1 to 6 for +x, -x, +y, -y, +z, -z when its world corners lie in a plane across that
// axis, signed as the normal the shader takes from its screen derivatives (cross(dFdx, dFdy)); 0 otherwise. A
// projection keeps or flips a triangle's winding as a whole, so the sign is the world winding's times the screen's.
f32 AxisFace(const RVertex* pTri)
{
    const f32 sx1 = pTri[1].x - pTri[0].x, sy1 = pTri[1].y - pTri[0].y;
    const f32 sx2 = pTri[2].x - pTri[0].x, sy2 = pTri[2].y - pTri[0].y;
    const f32 screen = sx1 * sy2 - sy1 * sx2;
    const f32 x1 = pTri[1].wx - pTri[0].wx, y1 = pTri[1].wy - pTri[0].wy, z1 = pTri[1].wz - pTri[0].wz;
    const f32 x2 = pTri[2].wx - pTri[0].wx, y2 = pTri[2].wy - pTri[0].wy, z2 = pTri[2].wz - pTri[0].wz;
    const f32 across[3] = {y1 * z2 - z1 * y2, z1 * x2 - x1 * z2, x1 * y2 - y1 * x2};
    if (screen == 0.0f)
    {
        return 0.0f;
    }
    for (int axis = 0; axis < 3; axis++)
    {
        if (across[axis] != 0.0f && across[(axis + 1) % 3] == 0.0f && across[(axis + 2) % 3] == 0.0f)
        {
            return (f32)(axis * 2 + ((across[axis] > 0.0f) == (screen > 0.0f) ? 1 : 2));
        }
    }
    return 0.0f;
}

// A mip level from the one above it: 2x2 boxes, edges clamped. With alpha, transparent texels lend
// no colour, and fully transparent ones take their neighbours' so filtering adds no dark fringe.
void Downsample(const u32* src, s32 sw, s32 sh, u32* dst, s32 dw, s32 dh, bool alpha)
{
    for (s32 y = 0; y < dh; y++)
    {
        const s32 ys[2] = {2 * y < sh ? 2 * y : sh - 1, 2 * y + 1 < sh ? 2 * y + 1 : sh - 1};
        for (s32 x = 0; x < dw; x++)
        {
            const s32 xs[2] = {2 * x < sw ? 2 * x : sw - 1, 2 * x + 1 < sw ? 2 * x + 1 : sw - 1};
            u32 sum[3] = {0, 0, 0}, weighted[3] = {0, 0, 0}, a = 0;
            for (int i = 0; i < 4; i++)
            {
                const u32 c = src[(size_t)ys[i >> 1] * sw + xs[i & 1]];
                const u32 ca = c >> 24;
                for (int k = 0; k < 3; k++)
                {
                    const u32 v = (c >> (8 * k)) & 0xFF;
                    sum[k] += v;
                    weighted[k] += v * ca;
                }
                a += ca;
            }
            u32 out = ((a + 2) / 4) << 24;
            for (int k = 0; k < 3; k++)
            {
                const u32 v = alpha && a ? (weighted[k] + a / 2) / a : (sum[k] + 2) / 4;
                out |= v << (8 * k);
            }
            dst[(size_t)y * dw + x] = out;
        }
    }
    if (!alpha)
    {
        return;
    }
    static std::vector<u32> sCopy;
    sCopy.assign(dst, dst + (size_t)dw * dh);
    for (s32 y = 0; y < dh; y++)
    {
        for (s32 x = 0; x < dw; x++)
        {
            if (sCopy[(size_t)y * dw + x] >> 24)
            {
                continue;
            }
            u32 weighted[3] = {0, 0, 0}, a = 0;
            for (s32 ny = y - 1; ny <= y + 1; ny++)
            {
                for (s32 nx = x - 1; nx <= x + 1; nx++)
                {
                    if (nx < 0 || ny < 0 || nx >= dw || ny >= dh)
                    {
                        continue;
                    }
                    const u32 c = sCopy[(size_t)ny * dw + nx];
                    const u32 ca = c >> 24;
                    for (int k = 0; k < 3; k++)
                    {
                        weighted[k] += ((c >> (8 * k)) & 0xFF) * ca;
                    }
                    a += ca;
                }
            }
            if (a)
            {
                dst[(size_t)y * dw + x] = ((weighted[0] + a / 2) / a) | (((weighted[1] + a / 2) / a) << 8) | (((weighted[2] + a / 2) / a) << 16);
            }
        }
    }
}
} // namespace

GLRenderer::GLRenderer()
    : mReady(false), mLogicalW(640), mLogicalH(480), mTargetW(640), mTargetH(480), mDrawableW(0), mDrawableH(0), mFbo(0), mFboTex(0), mBloomSrcTex(0), mShadowTex(0), mPostFbo(0), mPostTex(0), mBlurW(0),
      mBlurH(0), mTargetsTrueColour(false), mTargetsBloom(false), mTargetsShadows(false), mPostValid(false), mFrameFence(0), mMsFbo(0), mTargetsSamples(0), mMaxSamples(0), mProgram(0), mPresentProgram(0),
      mDownProgram(0), mBlurProgram(0), mComposeProgram(0), mVao(0), mVbo(0), mLightUbo(0), mSamplerNearest(0), mSamplerLinear(0),
      mSamplerMip(0), mMaxAnisotropy(1.0f), mWhiteTex(0), mSurfaceTex(0), mSurfaceW(0), mSurfaceH(0), mBatchTex(0), mBatchState(0), mAppliedState(0), mStateValid(false),
      mOffsetX(0.5f - 1.0f / 2048.0f), mOffsetY(0.5f - 1.0f / 2048.0f), mSampleShift(1.0f / 1024.0f), mNumLights(0),
      mAmbient{255.0f, 255.0f, 255.0f}, mUnlitAmbient(0.0f), mOccTex(0), mAoTex{0, 0}, mAoFbo(0), mAoGrid{1, 1, 1}, mAoStrength(0.0f),
      mAoBakeProgram(0), mUniBakeOccScale(-1), mUniBakeZ(-1), mDrawCalls(0), mUploads(0), mVertices(0)
{
    memset(mScene, 0, sizeof(mScene));
    mClipping = false;
    mActiveScene = 0;
    memset(&gl, 0, sizeof(gl));
    mGamma[0] = mGamma[1] = mGamma[2] = 1.0f;
    mBlurFbo[0] = mBlurFbo[1] = 0;
    mBlurTex[0] = mBlurTex[1] = 0;
    mMsColour[0] = mMsColour[1] = mMsColour[2] = 0;
}

GLRenderer::~GLRenderer()
{
    Shutdown();
}

// The shaders are GLSL ES 3.00 (OpenGL ES 3.0, WebGL2) and GLSL 3.30 alike; only the first line differs.
GLuint GLRenderer::CompileProgram(const char* vs, const char* fs, const char** ppError)
{
    static char log[1024];
    const char* version = reinterpret_cast<const char*>(gl.glGetString(GL_VERSION));
    const char* header = (version && strncmp(version, "OpenGL ES", 9) == 0)
        ? "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler3D;\nprecision highp sampler2DArray;\n"
        : "#version 330 core\n";
    GLuint shaders[2];
    const char* srcs[2] = {vs, fs};
    const GLenum types[2] = {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER};
    for (int i = 0; i < 2; i++)
    {
        shaders[i] = gl.glCreateShader(types[i]);
        const char* parts[2] = {header, srcs[i]};
        gl.glShaderSource(shaders[i], 2, parts, NULL);
        gl.glCompileShader(shaders[i]);
        GLint ok = 0;
        gl.glGetShaderiv(shaders[i], GL_COMPILE_STATUS, &ok);
        if (!ok)
        {
            gl.glGetShaderInfoLog(shaders[i], sizeof(log), NULL, log);
            *ppError = log;
            for (int j = 0; j <= i; j++)
            {
                gl.glDeleteShader(shaders[j]);
            }
            return 0;
        }
    }
    GLuint prog = gl.glCreateProgram();
    gl.glAttachShader(prog, shaders[0]);
    gl.glAttachShader(prog, shaders[1]);
    gl.glLinkProgram(prog);
    gl.glDeleteShader(shaders[0]);
    gl.glDeleteShader(shaders[1]);
    GLint ok = 0;
    gl.glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        gl.glGetProgramInfoLog(prog, sizeof(log), NULL, log);
        *ppError = log;
        gl.glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

// The enhanced scene program and its variants (mScene from kSceneEnhanced) with as many lights as the driver takes, up
// to kMaxLights: the lights' uniform block within GL_MAX_UNIFORM_BLOCK_SIZE, else within the fragment uniforms (some
// translators count the block there), else fewer again. Returns the enhanced one, 0 if any fails: mLightsError says why.
GLuint GLRenderer::CompileSceneProgram()
{
    GLint blockBytes = 16384;
    GLint fragmentVectors = 224;
    gl.glGetIntegerv(GL_MAX_UNIFORM_BLOCK_SIZE, &blockBytes);
    gl.glGetIntegerv(GL_MAX_FRAGMENT_UNIFORM_VECTORS, &fragmentVectors);
    // Each light is 3 vec4s; the scene program's other uniforms take about 32 vectors.
    const s32 byBlock = blockBytes / 48;
    const s32 byVectors = (fragmentVectors - 32) / 3;
    s32 tries[8];
    s32 numTries = 0;
    tries[numTries++] = byBlock < kMaxLights ? byBlock : kMaxLights;
    for (s32 n = byVectors < tries[0] ? byVectors : tries[0] / 2; n >= 8 && numTries < 8; n /= 2)
    {
        tries[numTries++] = n;
    }
    for (s32 i = 0; i < numTries; i++)
    {
        const std::string fs = "#define MAX_LIGHTS " + std::to_string(tries[i]) + "\n#define LIGHT_GRID " +
                               std::to_string(kLightGrid) + "\n#define LIGHT_INDEX_WIDTH " + std::to_string(kLightIndexWidth) +
                               "\n" + kSceneFS;
        const char* pError = "";
        static const char* const kDefines[kSceneCount] = {"",
                                                          "",
                                                          "#define SCENE_SHADOW\n",
                                                          "#define SCENE_UNLIT\n",
                                                          "#define SCENE_NOBEAM\n"};
        s32 built = kSceneEnhanced;
        while (built < kSceneCount && (mScene[built].mId = CompileProgram(kSceneVS, (kDefines[built] + fs).c_str(), &pError)) != 0)
        {
            built++;
        }
        if (built == kSceneCount)
        {
            mMaxLights = tries[i];
            return mScene[kSceneEnhanced].mId;
        }
        for (s32 k = kSceneEnhanced; k < built; k++)
        {
            gl.glDeleteProgram(mScene[k].mId);
            mScene[k].mId = 0;
        }
        mLightsError = pError;
    }
    mMaxLights = 0;
    return 0;
}

bool GLRenderer::Init(GLFuncs::Loader loader, const char** ppError)
{
    const char* missing = gl.Load(loader);
    if (missing)
    {
        *ppError = missing;
        return false;
    }

    mScene[0].mId = CompileProgram(kFaithfulVS, kFaithfulFS, ppError);
    mProgram = mScene[0].mId ? CompileSceneProgram() : 0;
    // Without it, the original's rendering: no per pixel lighting, bloom, soft shadows or ambient occlusion.
    for (s32 i = kSceneEnhanced; !mProgram && i < kSceneCount; i++)
    {
        mScene[i].mId = mScene[0].mId;
    }
    mPresentProgram = mScene[0].mId ? CompileProgram(kPresentVS, kPresentFS, ppError) : 0;
    mDownProgram = mPresentProgram ? CompileProgram(kPresentVS, kDownFS, ppError) : 0;
    mBlurProgram = mDownProgram ? CompileProgram(kPresentVS, kBlurFS, ppError) : 0;
    mComposeProgram = mBlurProgram ? CompileProgram(kPresentVS, kComposeFS, ppError) : 0;
    mAoBakeProgram = mComposeProgram ? CompileProgram(kPresentVS, kAoBakeFS, ppError) : 0;
    if (!mAoBakeProgram)
    {
        return false;
    }
    for (int i = 0; i < kSceneCount; i++)
    {
        SceneProgram& sp = mScene[i];
        sp.mScale = gl.glGetUniformLocation(sp.mId, "uScale");
        sp.mOffset = gl.glGetUniformLocation(sp.mId, "uOffset");
        sp.mUseTex = gl.glGetUniformLocation(sp.mId, "uUseTex");
        sp.mSampleShift = gl.glGetUniformLocation(sp.mId, "uSampleShift");
        sp.mSmooth = gl.glGetUniformLocation(sp.mId, "uSmooth");
        sp.mAdditive = gl.glGetUniformLocation(sp.mId, "uAdditive");
        sp.mPerPixel = gl.glGetUniformLocation(sp.mId, "uPerPixel");
        sp.mNumLights = gl.glGetUniformLocation(sp.mId, "uNumLights");
        sp.mAmbient = gl.glGetUniformLocation(sp.mId, "uAmbient");
        sp.mUnlitAmbient = gl.glGetUniformLocation(sp.mId, "uUnlitAmbient");
        sp.mLightGrid = gl.glGetUniformLocation(sp.mId, "uLightGrid");
        sp.mAoGrid = gl.glGetUniformLocation(sp.mId, "uAoGrid");
        sp.mAo = gl.glGetUniformLocation(sp.mId, "uAo");
        sp.mAoDebug = gl.glGetUniformLocation(sp.mId, "uAoDebug");
        gl.glUseProgram(sp.mId);
        gl.glUniform1i(gl.glGetUniformLocation(sp.mId, "uTex"), 0);
    }
    mUniGamma = gl.glGetUniformLocation(mPresentProgram, "uGamma");
    mUniFlipY = gl.glGetUniformLocation(mPresentProgram, "uFlipY");
    mUniDownTexel = gl.glGetUniformLocation(mDownProgram, "uTexel");
    mUniBlurStep = gl.glGetUniformLocation(mBlurProgram, "uStep");
    mUniBloomIntensity = gl.glGetUniformLocation(mComposeProgram, "uIntensity");
    mUniComposeShadows = gl.glGetUniformLocation(mComposeProgram, "uShadows");
    mUniComposeGamma = gl.glGetUniformLocation(mComposeProgram, "uGamma");
    mUniComposeFlipY = gl.glGetUniformLocation(mComposeProgram, "uFlipY");
    if (mProgram)
    {
        for (int i = kSceneEnhanced; i < kSceneCount; i++)
        {
            const GLuint prog = mScene[i].mId;
            gl.glUseProgram(prog);
            gl.glUniformBlockBinding(prog, gl.glGetUniformBlockIndex(prog, "Lights"), 0);
            gl.glUniform1i(gl.glGetUniformLocation(prog, "uAoSides"), kAoSidesUnit);
            gl.glUniform1i(gl.glGetUniformLocation(prog, "uAoUp"), kAoUpUnit);
            gl.glUniform1i(gl.glGetUniformLocation(prog, "uLightCell"), kLightCellUnit);
            gl.glUniform1i(gl.glGetUniformLocation(prog, "uLightIndex"), kLightIndexUnit);
        }
        CreateLightGrid();
    }
    GLuint posts[4] = {mPresentProgram, mDownProgram, mBlurProgram, mComposeProgram};
    for (int i = 0; i < 4; i++)
    {
        gl.glUseProgram(posts[i]);
        gl.glUniform1i(gl.glGetUniformLocation(posts[i], "uTex"), 0);
    }
    gl.glUniform1i(gl.glGetUniformLocation(mComposeProgram, "uBloom"), 1);
    gl.glUniform1i(gl.glGetUniformLocation(mComposeProgram, "uShadow"), kComposeShadowUnit);
    gl.glUseProgram(mAoBakeProgram);
    gl.glUniform1i(gl.glGetUniformLocation(mAoBakeProgram, "uOcc"), kOcclusionUnit);
    mUniBakeOccScale = gl.glGetUniformLocation(mAoBakeProgram, "uOccScale");
    mUniBakeZ = gl.glGetUniformLocation(mAoBakeProgram, "uZ");

    gl.glGenBuffers(1, &mLightUbo);
    gl.glBindBuffer(GL_UNIFORM_BUFFER, mLightUbo);
    gl.glBufferData(GL_UNIFORM_BUFFER, (mMaxLights ? mMaxLights : 1) * 3 * 16, NULL, GL_DYNAMIC_DRAW);
    gl.glBindBufferBase(GL_UNIFORM_BUFFER, 0, mLightUbo);

    gl.glGenVertexArrays(1, &mVao);
    gl.glBindVertexArray(mVao);
    gl.glGenBuffers(1, &mVbo);
    gl.glBindBuffer(GL_ARRAY_BUFFER, mVbo);
    gl.glBufferData(GL_ARRAY_BUFFER, kMaxBatchVerts * sizeof(RVertex), NULL, GL_STREAM_DRAW);
    gl.glEnableVertexAttribArray(0);
    gl.glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(RVertex), (void*)offsetof(RVertex, x));
    gl.glEnableVertexAttribArray(1);
    gl.glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(RVertex), (void*)offsetof(RVertex, rgba));
    gl.glEnableVertexAttribArray(2);
    gl.glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(RVertex), (void*)offsetof(RVertex, u));
    gl.glEnableVertexAttribArray(3);
    gl.glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, sizeof(RVertex), (void*)offsetof(RVertex, wx));
    gl.glEnableVertexAttribArray(4);
    gl.glVertexAttribPointer(4, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(RVertex), (void*)offsetof(RVertex, unlit));
    gl.glEnableVertexAttribArray(5);
    gl.glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, sizeof(RVertex), (void*)offsetof(RVertex, shade));
    gl.glEnableVertexAttribArray(6);
    gl.glVertexAttribPointer(6, 1, GL_FLOAT, GL_FALSE, sizeof(RVertex), (void*)offsetof(RVertex, lit));
    gl.glEnableVertexAttribArray(7);
    gl.glVertexAttribPointer(7, 1, GL_FLOAT, GL_FALSE, sizeof(RVertex), (void*)offsetof(RVertex, ao));
    gl.glEnableVertexAttribArray(8);
    gl.glVertexAttribIPointer(8, 2, GL_UNSIGNED_INT, sizeof(RVertex), (void*)offsetof(RVertex, lights));
    gl.glEnableVertexAttribArray(9);
    gl.glVertexAttribPointer(9, 1, GL_FLOAT, GL_FALSE, sizeof(RVertex), (void*)offsetof(RVertex, layer));
    gl.glEnableVertexAttribArray(10);
    gl.glVertexAttribPointer(10, 1, GL_FLOAT, GL_FALSE, sizeof(RVertex), (void*)offsetof(RVertex, face));

    gl.glGenSamplers(1, &mSamplerNearest);
    gl.glGenSamplers(1, &mSamplerLinear);
    GLuint samplers[2] = {mSamplerNearest, mSamplerLinear};
    for (int i = 0; i < 2; i++)
    {
        const GLint f = i ? GL_LINEAR : GL_NEAREST;
        gl.glSamplerParameteri(samplers[i], GL_TEXTURE_MIN_FILTER, f);
        gl.glSamplerParameteri(samplers[i], GL_TEXTURE_MAG_FILTER, f);
        gl.glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl.glSamplerParameteri(samplers[i], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    gl.glGenSamplers(1, &mSamplerMip);
    gl.glSamplerParameteri(mSamplerMip, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    gl.glSamplerParameteri(mSamplerMip, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.glSamplerParameteri(mSamplerMip, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.glSamplerParameteri(mSamplerMip, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    GLint numExtensions = 0;
    gl.glGetIntegerv(GL_NUM_EXTENSIONS, &numExtensions);
    const char* pCopyImage = NULL;
    for (GLint i = 0; i < numExtensions; i++)
    {
        const char* pName = reinterpret_cast<const char*>(gl.glGetStringi(GL_EXTENSIONS, i));
        // GTA2GL_MSAA_BLIT=1: the resolve by blit even so, to compare.
        if (pName && !strcmp(pName, "GL_EXT_multisampled_render_to_texture") && !getenv("GTA2GL_MSAA_BLIT"))
        {
            mFramebufferTexture2DMultisample =
                reinterpret_cast<PFNFRAMEBUFFERTEXTURE2DMULTISAMPLE>(loader("glFramebufferTexture2DMultisampleEXT"));
        }
        if (pName && (!strcmp(pName, "GL_EXT_copy_image") || !strcmp(pName, "GL_OES_copy_image")))
        {
            pCopyImage = pName[3] == 'E' ? "glCopyImageSubDataEXT" : "glCopyImageSubDataOES";
        }
        if (pName && !strcmp(pName, "GL_ARB_copy_image"))
        {
            pCopyImage = "glCopyImageSubData";
        }
        if (pName && (!strcmp(pName, "GL_EXT_texture_filter_anisotropic") || !strcmp(pName, "GL_ARB_texture_filter_anisotropic")))
        {
            GLint maxAnisotropy = 1;
            gl.glGetIntegerv(kMaxTextureMaxAnisotropy, &maxAnisotropy);
            mMaxAnisotropy = (f32)(maxAnisotropy < 16 ? maxAnisotropy : 16);
        }
    }
    // OpenGL ES 3.0 and OpenGL 4.3 have it; GLX hands out an address for any name.
    GLint major = 0;
    gl.glGetIntegerv(GL_MAJOR_VERSION, &major);
    GLint minor = 0;
    gl.glGetIntegerv(GL_MINOR_VERSION, &minor);
    const char* pVersion = reinterpret_cast<const char*>(gl.glGetString(GL_VERSION));
    const bool es = pVersion && !strncmp(pVersion, "OpenGL ES", 9);
    if (es || major * 10 + minor >= 43)
    {
        mInvalidateFramebuffer = reinterpret_cast<PFNINVALIDATEFRAMEBUFFER>(loader("glInvalidateFramebuffer"));
    }
    if (major * 10 + minor >= (es ? 32 : 43))
    {
        pCopyImage = "glCopyImageSubData";
    }
    mCopyImageSubData = pCopyImage ? reinterpret_cast<PFNCOPYIMAGESUBDATA>(loader(pCopyImage)) : NULL;
    ApplyTextureFilter();
    gl.glGetIntegerv(GL_MAX_SAMPLES, &mMaxSamples);

    const u32 white = 0xFFFFFFFFu;
    gl.glGenTextures(1, &mWhiteTex);
    gl.glBindTexture(GL_TEXTURE_2D_ARRAY, mWhiteTex);
    gl.glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 1, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &white);
    gl.glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 0);
    gl.glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &mMaxLayers);
    mPools.clear();

    gl.glGenTextures(1, &mSurfaceTex);
    gl.glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.glPixelStorei(GL_PACK_ALIGNMENT, 1);

    gl.glGenFramebuffers(1, &mFbo);
    gl.glGenTextures(1, &mFboTex);
    gl.glGenTextures(1, &mBloomSrcTex);
    gl.glGenTextures(1, &mShadowTex);
    gl.glGenFramebuffers(1, &mPostFbo);
    gl.glGenTextures(1, &mPostTex);
    gl.glGenFramebuffers(2, mBlurFbo);
    gl.glGenTextures(2, mBlurTex);
    gl.glGenFramebuffers(1, &mMsFbo);
    gl.glGenRenderbuffers(3, mMsColour);
    gl.glGenFramebuffers(2, mBlitFbo);

    mBatch.reserve(kMaxBatchVerts);
    mReady = true;
    CreateTargets();
    Clear(0, 0, 0, 0, 0, 0, 0);
    return true;
}

void GLRenderer::ThrottleFrames()
{
#if defined(__EMSCRIPTEN__)
    // The browser keeps the GPU at most a frame or two behind, and WebGL cannot wait on a fence.
    return;
#endif
    if (mFrameFence)
    {
        gl.glClientWaitSync(mFrameFence, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
        gl.glDeleteSync(mFrameFence);
    }
    mFrameFence = gl.glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
}

void GLRenderer::Shutdown()
{
    if (!mReady)
    {
        return;
    }
    if (mFrameFence)
    {
        gl.glDeleteSync(mFrameFence);
        mFrameFence = 0;
    }
    gl.glDeleteFramebuffers(1, &mFbo);
    gl.glDeleteFramebuffers(1, &mPostFbo);
    gl.glDeleteFramebuffers(2, mBlurFbo);
    gl.glDeleteTextures(1, &mFboTex);
    gl.glDeleteTextures(1, &mBloomSrcTex);
    gl.glDeleteTextures(1, &mShadowTex);
    gl.glDeleteTextures(1, &mPostTex);
    gl.glDeleteTextures(2, mBlurTex);
    gl.glDeleteFramebuffers(1, &mMsFbo);
    gl.glDeleteRenderbuffers(3, mMsColour);
    gl.glDeleteFramebuffers(2, mBlitFbo);
    gl.glDeleteSamplers(1, &mSamplerMip);
    gl.glDeleteTextures(1, &mWhiteTex);
    CopyStagedTextures();
    for (const TexPool& pool : mPools)
    {
        for (const TexChunk& chunk : pool.mChunks)
        {
            gl.glDeleteTextures(1, &chunk.mId);
        }
    }
    mPools.clear();
    gl.glDeleteTextures(1, &mOccTex);
    gl.glDeleteTextures(2, mAoTex);
    gl.glDeleteFramebuffers(1, &mAoFbo);
    gl.glDeleteProgram(mAoBakeProgram);
    mOccTex = 0;
    mAoTex[0] = mAoTex[1] = 0;
    mAoFbo = 0;
    mAoGrid[0] = mAoGrid[1] = mAoGrid[2] = 1;
    gl.glDeleteTextures(1, &mSurfaceTex);
    gl.glDeleteSamplers(1, &mSamplerNearest);
    gl.glDeleteSamplers(1, &mSamplerLinear);
    gl.glDeleteBuffers(1, &mVbo);
    gl.glDeleteBuffers(1, &mLightUbo);
    gl.glDeleteTextures(1, &mLightCellTex);
    gl.glDeleteTextures(1, &mLightIndexTex);
    mLightCellTex = mLightIndexTex = 0;
    gl.glDeleteVertexArrays(1, &mVao);
    gl.glDeleteProgram(mScene[0].mId);
    for (int i = kSceneEnhanced; mProgram && i < kSceneCount; i++)
    {
        gl.glDeleteProgram(mScene[i].mId);
    }
    gl.glDeleteProgram(mPresentProgram);
    gl.glDeleteProgram(mDownProgram);
    gl.glDeleteProgram(mBlurProgram);
    gl.glDeleteProgram(mComposeProgram);
    FreeHaze();
    mReady = false;
}

void GLRenderer::SetOptions(const RenderOptions& asked)
{
    RenderOptions options = asked;
    if (mReady && !mProgram)
    {
        // Bloom and soft shadows read what the enhanced scene program writes.
        options.mBloom = 0.0f;
        options.mPerPixelLighting = false;
        options.mSoftShadows = false;
    }
    const bool targetsChanged = options.mTrueColour != mOptions.mTrueColour || (options.mBloom > 0.0f) != (mOptions.mBloom > 0.0f) ||
                                options.mMsaa != mOptions.mMsaa || options.mSoftShadows != mOptions.mSoftShadows;
    Flush();
    mOptions = options;
    if (mReady)
    {
        ApplyTextureFilter();
    }
    if (targetsChanged && mReady)
    {
        CreateTargets();
        Clear(0, 0, 0, 0, 0, 0, 0);
    }
    mStateValid = false;
}

void GLRenderer::SetLogicalSize(s32 width, s32 height)
{
    if (width <= 0 || height <= 0)
    {
        return;
    }
    Flush();
    mLogicalW = width;
    mLogicalH = height;
    UpdateTargetSize();
}

void GLRenderer::UpdateTargetSize()
{
    static const char* sNative = getenv("GTA2GL_NATIVE");
    s32 w = mLogicalW;
    s32 h = mLogicalH;
    if ((!sNative || atoi(sNative)) && mDrawableW > 0 && mDrawableH > 0)
    {
        // The logical frame fitted into the window, keeping its shape; never smaller than logical.
        w = mDrawableW;
        h = (s32)((long long)mDrawableW * mLogicalH / mLogicalW);
        if (h > mDrawableH)
        {
            h = mDrawableH;
            w = (s32)((long long)mDrawableH * mLogicalW / mLogicalH);
        }
        if (w < mLogicalW || h < mLogicalH)
        {
            w = mLogicalW;
            h = mLogicalH;
        }
    }
    const bool changed = w != mTargetW || h != mTargetH;
    mTargetW = w;
    mTargetH = h;
    if (mReady && changed)
    {
        CreateTargets();
    }
}

void GLRenderer::CreateTargets()
{
    const s32 width = mTargetW, height = mTargetH;
    gl.glBindTexture(GL_TEXTURE_2D, mFboTex);
    gl.glBindFramebuffer(GL_FRAMEBUFFER, mFbo);
    bool complete = false;
    GLenum colourFormat = GL_RGB565;
    if (!mOptions.mTrueColour)
    {
        // The original's 16-bit back buffer.
        gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB565, width, height, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, NULL);
        gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mFboTex, 0);
        complete = gl.glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    if (!complete)
    {
        colourFormat = GL_RGBA8;
        gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mFboTex, 0);
    }
    mColourFormat = colourFormat;
    mTargetsTrueColour = mOptions.mTrueColour;
    mTargetsBloom = mOptions.mBloom > 0.0f;
    const GLenum one[1] = {GL_COLOR_ATTACHMENT0};
    if (mTargetsBloom)
    {
        gl.glBindTexture(GL_TEXTURE_2D, mBloomSrcTex);
        gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, mBloomSrcTex, 0);
        const GLenum two[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
        gl.glDrawBuffers(2, two);

        mBlurW = (width + 3) / 4;
        mBlurH = (height + 3) / 4;
        for (int i = 0; i < 2; i++)
        {
            gl.glBindTexture(GL_TEXTURE_2D, mBlurTex[i]);
            gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, mBlurW, mBlurH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            gl.glBindFramebuffer(GL_FRAMEBUFFER, mBlurFbo[i]);
            gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mBlurTex[i], 0);
        }
    }
    else
    {
        gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, 0, 0);
        gl.glDrawBuffers(1, one);
    }
    mTargetsShadows = mOptions.mSoftShadows;
    gl.glBindFramebuffer(GL_FRAMEBUFFER, mFbo);
    if (mTargetsShadows)
    {
        gl.glBindTexture(GL_TEXTURE_2D, mShadowTex);
        gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, width, height, 0, GL_RED, GL_UNSIGNED_BYTE, NULL);
    }
    gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT2, GL_TEXTURE_2D, mTargetsShadows ? mShadowTex : 0, 0);
    SetDrawBuffers();
    CreateMultisampleTarget(colourFormat);
    mPostValid = false;
    mPostTexSized = false;
    mComposeShadows = mComposeBloom = false;
    mShadowClearPending = false;
    mStateValid = false;
}

void GLRenderer::CreateMultisampleTarget(GLenum colourFormat)
{
    gl.glBindFramebuffer(GL_FRAMEBUFFER, mMsFbo);
    // New names free the old storage; deleting detaches them from the bound framebuffer.
    gl.glDeleteRenderbuffers(3, mMsColour);
    gl.glGenRenderbuffers(3, mMsColour);
    mTargetsSamples = 0;
    mImplicitResolve = false;
    // A tiler's GPU keeps the samples in its tile memory and writes the single sample textures once
    // (EXT_multisampled_render_to_texture): no multisample buffers in memory, no resolve blit.
    for (s32 samples = mOptions.mMsaa < mMaxSamples ? mOptions.mMsaa : mMaxSamples; mFramebufferTexture2DMultisample && samples > 1;
         samples /= 2)
    {
        for (int i = 0; i < 16 && gl.glGetError() != GL_NO_ERROR; i++)
        {
        }
        const GLuint textures[3] = {mFboTex, mTargetsBloom ? mBloomSrcTex : 0u, mTargetsShadows ? mShadowTex : 0u};
        for (s32 i = 0; i < 3; i++)
        {
            mFramebufferTexture2DMultisample(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, textures[i], 0, samples);
        }
        SetDrawBuffers();
        if (gl.glGetError() == GL_NO_ERROR && gl.glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
        {
            mTargetsSamples = samples;
            mImplicitResolve = true;
            return;
        }
        for (s32 i = 0; i < 3; i++)
        {
            gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, 0, 0);
        }
    }
    // The resolve blit needs the same formats as the single sample target's.
    for (s32 samples = mOptions.mMsaa < mMaxSamples ? mOptions.mMsaa : mMaxSamples; samples > 1; samples /= 2)
    {
        for (int i = 0; i < 16 && gl.glGetError() != GL_NO_ERROR; i++)
        {
        }
        const GLenum formats[3] = {colourFormat, GL_RGBA8, GL_R8};
        const bool used[3] = {true, mTargetsBloom, mTargetsShadows};
        for (s32 i = 0; i < 3; i++)
        {
            gl.glBindRenderbuffer(GL_RENDERBUFFER, mMsColour[i]);
            if (used[i])
            {
                gl.glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, formats[i], mTargetW, mTargetH);
            }
            gl.glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_RENDERBUFFER, used[i] ? mMsColour[i] : 0);
        }
        SetDrawBuffers();
        if (gl.glGetError() == GL_NO_ERROR && gl.glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
        {
            mTargetsSamples = samples;
            break;
        }
    }
    gl.glBindRenderbuffer(GL_RENDERBUFFER, 0);
}

void GLRenderer::ResolveMultisample()
{
    if (!mTargetsSamples || mImplicitResolve)
    {
        return;
    }
    const bool used[3] = {true, mTargetsBloom, mTargetsShadows};
    const GLuint targets[3] = {mFboTex, mBloomSrcTex, mShadowTex};
    for (s32 i = 0; i < 3; i++)
    {
        if (used[i])
        {
            BlitColour(mMsColour[i], true, targets[i], 0, 0, mTargetW, mTargetH);
        }
    }
    gl.glBindFramebuffer(GL_FRAMEBUFFER, mFbo);
}

// Through framebuffers with only these two attached: Apple's AMD driver crashes in blits from or to framebuffers
// with several colour attachments (issue 17).
void GLRenderer::BlitColour(GLuint src, bool srcRenderbuffer, GLuint dstTex, s32 x0, s32 y0, s32 x1, s32 y1)
{
    gl.glBindFramebuffer(GL_READ_FRAMEBUFFER, mBlitFbo[0]);
    gl.glBindFramebuffer(GL_DRAW_FRAMEBUFFER, mBlitFbo[1]);
    if (srcRenderbuffer)
    {
        gl.glFramebufferRenderbuffer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, src);
    }
    else
    {
        gl.glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, src, 0);
    }
    gl.glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dstTex, 0);
    gl.glBlitFramebuffer(x0, y0, x1, y1, x0, y0, x1, y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    // Detached so that freed buffers aren't kept alive by these framebuffers.
    gl.glFramebufferRenderbuffer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, 0);
    gl.glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
}

// For the bound scene target: colour, bloom source and shadow mask, as the options have them.
void GLRenderer::SetDrawBuffers()
{
    const GLenum buffers[3] = {GL_COLOR_ATTACHMENT0, mTargetsBloom ? (GLenum)GL_COLOR_ATTACHMENT1 : (GLenum)GL_NONE, GL_COLOR_ATTACHMENT2};
    gl.glDrawBuffers(mTargetsShadows ? 3 : (mTargetsBloom ? 2 : 1), buffers);
}

void GLRenderer::ApplyTextureFilter()
{
    if (mMaxAnisotropy > 1.0f)
    {
        gl.glSamplerParameterf(mSamplerMip, kTextureMaxAnisotropy, mOptions.mTextureFilter >= 2 ? mMaxAnisotropy : 1.0f);
    }
}

void GLRenderer::BindTarget()
{
    gl.glBindFramebuffer(GL_FRAMEBUFFER, mTargetsSamples ? mMsFbo : mFbo);
    gl.glViewport(0, 0, mTargetW, mTargetH);
    if (mNewFrame)
    {
        // The game draws every pixel of its frames without clearing: a tiler's GPU need not load the last frame's.
        mNewFrame = false;
        if (mInvalidateFramebuffer)
        {
            const GLenum colour = GL_COLOR_ATTACHMENT0;
            mInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &colour);
        }
        // The bloom source is cleared, not invalidated: under the menus the CPU surface (CompositeSurface) covers the
        // colour but writes no bloom.
        if (mTargetsBloom)
        {
            ClearDrawBuffer(1);
        }
    }
    // The last frame's shadow mask, read by its final pass, is cleared as this frame's drawing starts: a tiling GPU
    // then clears it in its tile memory.
    if (mShadowClearPending)
    {
        mShadowClearPending = false;
        if (mTargetsShadows)
        {
            ClearDrawBuffer(2);
        }
    }
}

void GLRenderer::ClearDrawBuffer(GLint buffer)
{
    gl.glDisable(GL_SCISSOR_TEST);
    const GLfloat zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    gl.glClearBufferfv(GL_COLOR, buffer, zero);
    ApplyClip();
}

void GLRenderer::Clear(u8 r, u8 g, u8 b, s32 left, s32 top, s32 right, s32 bottom)
{
    if (!mReady)
    {
        return;
    }
    Flush();
    BindTarget();
    const bool full = (left == 0 && top == 0 && right == 0 && bottom == 0) ||
                      (left <= 0 && top <= 0 && right >= mLogicalW && bottom >= mLogicalH);
    if (!full)
    {
        gl.glEnable(GL_SCISSOR_TEST);
        const f32 sx = (f32)mTargetW / mLogicalW;
        const f32 sy = (f32)mTargetH / mLogicalH;
        gl.glScissor((GLint)(left * sx), (GLint)(top * sy), (GLsizei)((right - left) * sx), (GLsizei)((bottom - top) * sy));
    }
    const GLfloat colour[4] = {r / 255.0f, g / 255.0f, b / 255.0f, 1.0f};
    gl.glClearBufferfv(GL_COLOR, 0, colour);
    const GLfloat zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (mTargetsBloom)
    {
        gl.glClearBufferfv(GL_COLOR, 1, zero);
    }
    if (mTargetsShadows)
    {
        gl.glClearBufferfv(GL_COLOR, 2, zero);
    }
    ApplyClip();
}

RTexture* GLRenderer::CreateTexture()
{
    RTexture* pTex = new RTexture;
    pTex->mId = 0;
    pTex->mLayer = 0;
    pTex->mPool = -1;
    pTex->mChunk = 0;
    pTex->mStage = 0;
    pTex->mWidth = 0;
    pTex->mHeight = 0;
    pTex->mLevels = 1;
#if defined(GTA2GL_KEEP_TEXTURES)
    pTex->mMipmaps = RMIP_NONE;
    mTextures.insert(pTex);
#endif
    return pTex;
}

void GLRenderer::RestoreTextures()
{
#if defined(GTA2GL_KEEP_TEXTURES)
    for (RTexture* pTex : mTextures)
    {
        const s32 width = pTex->mWidth;
        const s32 height = pTex->mHeight;
        std::vector<u32> copy;
        copy.swap(pTex->mCopy);
        pTex->mId = 0;
        pTex->mPool = -1;
        pTex->mWidth = 0;
        pTex->mHeight = 0;
        if (!copy.empty())
        {
            UploadTexture(pTex, width, height, copy.data(), pTex->mMipmaps);
        }
    }
#endif
}

// A pool's arrays hold kPoolChunkBytes of base level each, up to 256 layers. A new pool makes kPoolReserve arrays at
// once, as pools start with a level or the frontend: a new array's first write is slow.
const s32 kPoolChunkBytes = 4 << 20;
const s32 kPoolReserve = 3;

void GLRenderer::NewPoolArray(TexPool& pool)
{
    TexChunk chunk;
    for (s32 i = pool.mLayers - 1; i >= 0; i--)
    {
        chunk.mFree.push_back(i);
    }
    gl.glGenTextures(1, &chunk.mId);
    gl.glBindTexture(GL_TEXTURE_2D_ARRAY, chunk.mId);
    const u32 texel = 0;
    for (s32 l = 0; l < pool.mLevels; l++)
    {
        const s32 w = pool.mSize >> l > 1 ? pool.mSize >> l : 1;
        gl.glTexImage3D(GL_TEXTURE_2D_ARRAY, l, GL_RGBA8, w, w, pool.mLayers, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        // The driver may only reserve the memory at a first write.
        gl.glTexSubImage3D(GL_TEXTURE_2D_ARRAY, l, 0, 0, 0, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &texel);
    }
    gl.glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, pool.mLevels - 1);
    pool.mChunks.push_back(chunk);
}

bool GLRenderer::AllocTexture(RTexture* pTex, s32 width, s32 height, s32 levels, bool pooled)
{
    pTex->mWidth = width;
    pTex->mHeight = height;
    pTex->mLevels = levels;
    pTex->mPool = -1;
    pTex->mLayer = 0;
    if (pooled)
    {
        size_t p = 0;
        while (p < mPools.size() && (mPools[p].mSize != width || mPools[p].mLevels != levels))
        {
            p++;
        }
        if (p == mPools.size())
        {
            const s32 maxLayers = mMaxLayers < 256 ? mMaxLayers : 256;
            const s32 fit = kPoolChunkBytes / (width * width * 4);
            const TexPool pool = {width, levels, fit < 1 ? 1 : fit > maxLayers ? maxLayers : fit, {}};
            mPools.push_back(pool);
            for (s32 i = 0; i < kPoolReserve; i++)
            {
                NewPoolArray(mPools.back());
            }
        }
        TexPool& pool = mPools[p];
        size_t c = 0;
        while (c < pool.mChunks.size() && pool.mChunks[c].mFree.empty())
        {
            c++;
        }
        const bool fresh = c == pool.mChunks.size();
        if (fresh)
        {
            NewPoolArray(pool);
        }
        pTex->mPool = (s32)p;
        pTex->mChunk = (s32)c;
        pTex->mId = pool.mChunks[c].mId;
        pTex->mLayer = pool.mChunks[c].mFree.back();
        pool.mChunks[c].mFree.pop_back();
        return fresh;
    }
    gl.glGenTextures(1, &pTex->mId);
    gl.glBindTexture(GL_TEXTURE_2D_ARRAY, pTex->mId);
    for (s32 l = 0; l < levels; l++)
    {
        const s32 w = width >> l > 1 ? width >> l : 1, h = height >> l > 1 ? height >> l : 1;
        gl.glTexImage3D(GL_TEXTURE_2D_ARRAY, l, GL_RGBA8, w, h, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    }
    gl.glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, levels - 1);
    return true;
}

void GLRenderer::ReleaseTexture(RTexture* pTex)
{
    if (!pTex->mId)
    {
        return;
    }
    // A draw waiting for Flush may sample the layer or array.
    Flush();
    DropStage(pTex);
    if (pTex->mPool >= 0)
    {
        mPools[pTex->mPool].mChunks[pTex->mChunk].mFree.push_back(pTex->mLayer);
    }
    else
    {
        gl.glDeleteTextures(1, &pTex->mId);
    }
    pTex->mId = 0;
    pTex->mPool = -1;
}

// Staging: frames the GPU has queued may still sample a layer of a shared array, and writing it would make the driver
// wait for them. So an upload into storage already in use goes to a stage, a one layer array of its own that this
// frame's draws sample instead (RTexture::DrawId, DrawLayer), and FinishFrame copies it into the layer.
void GLRenderer::UploadTexture(RTexture* pTex, s32 width, s32 height, const u32* pRgba, RMipmaps mipmaps)
{
    if (!mReady || !pTex || width <= 0 || height <= 0)
    {
        return;
    }
    // The draws so far go out before the upload, in the game's order: a driver may otherwise draw some pixels
    // differently, even where they sample other textures.
    Flush();
#if defined(GTA2GL_KEEP_TEXTURES)
    if (pTex->mCopy.data() != pRgba)
    {
        pTex->mCopy.assign(pRgba, pRgba + (size_t)width * height);
    }
    pTex->mMipmaps = mipmaps;
#endif
    mUploads++;
    s32 levels = 1;
    if (mipmaps != RMIP_NONE && mOptions.Mipmaps())
    {
        for (s32 w = width, h = height; w > 1 || h > 1; levels++)
        {
            w = w > 1 ? w / 2 : 1;
            h = h > 1 ? h / 2 : 1;
        }
    }
    const bool pooled = mipmaps != RMIP_NONE && width == height && width >= 8 && width <= 256 && !(width & (width - 1));
    bool fresh = false;
    if (!pTex->mId || pTex->mWidth != width || pTex->mHeight != height || pTex->mLevels != levels || (pTex->mPool >= 0) != pooled)
    {
        ReleaseTexture(pTex);
        fresh = AllocTexture(pTex, width, height, levels, pooled);
    }
    const bool stage = !fresh && mCopyImageSubData;
    if (stage)
    {
        DropStage(pTex);
        gl.glGenTextures(1, &pTex->mStage);
        mStages.push_back({pTex, pTex->mStage});
        gl.glBindTexture(GL_TEXTURE_2D_ARRAY, pTex->mStage);
        gl.glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, levels - 1);
    }
    else
    {
        gl.glBindTexture(GL_TEXTURE_2D_ARRAY, pTex->mId);
    }
    auto upload = [&](s32 level, s32 w, s32 h, const u32* pLevel)
    {
        if (stage)
        {
            gl.glTexImage3D(GL_TEXTURE_2D_ARRAY, level, GL_RGBA8, w, h, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, pLevel);
        }
        else
        {
            gl.glTexSubImage3D(GL_TEXTURE_2D_ARRAY, level, 0, 0, pTex->mLayer, w, h, 1, GL_RGBA, GL_UNSIGNED_BYTE, pLevel);
        }
    };
    upload(0, width, height, pRgba);
    if (levels > 1)
    {
        // The levels below the base hold about a third of its texels; the margin covers thin sizes.
        mMipBuffer.resize((size_t)width * height / 2 + width + height + 8);
        const u32* pSrc = pRgba;
        u32* pDst = &mMipBuffer[0];
        s32 level = 1;
        for (s32 w = width, h = height; w > 1 || h > 1; level++)
        {
            const s32 dw = w > 1 ? w / 2 : 1;
            const s32 dh = h > 1 ? h / 2 : 1;
            Downsample(pSrc, w, h, pDst, dw, dh, mipmaps == RMIP_ALPHA);
            upload(level, dw, dh, pDst);
            pSrc = pDst;
            pDst += (size_t)dw * dh;
            w = dw;
            h = dh;
        }
    }
}

void GLRenderer::DropStage(RTexture* pTex)
{
    for (Stage& s : mStages)
    {
        if (s.mTex == pTex)
        {
            s.mTex = NULL;
        }
    }
    pTex->mStage = 0;
}

// After the scene, so that a tiling GPU need not interrupt its pass. glCopyImageSubData: a blit into an array layer is
// not reliable on every driver.
void GLRenderer::CopyStagedTextures()
{
    for (const Stage& s : mStages)
    {
        for (s32 l = 0; s.mTex && l < s.mTex->mLevels; l++)
        {
            mCopyImageSubData(s.mId, GL_TEXTURE_2D_ARRAY, l, 0, 0, 0, s.mTex->mId, GL_TEXTURE_2D_ARRAY, l, 0, 0, s.mTex->mLayer,
                              std::max(s.mTex->mWidth >> l, 1), std::max(s.mTex->mHeight >> l, 1), 1);
        }
        if (s.mTex)
        {
            s.mTex->mStage = 0;
        }
        gl.glDeleteTextures(1, &s.mId);
    }
    mStages.clear();
}

void GLRenderer::FreeTexture(RTexture* pTex)
{
    if (!pTex)
    {
        return;
    }
    if (mReady)
    {
        ReleaseTexture(pTex);
    }
#if defined(GTA2GL_KEEP_TEXTURES)
    mTextures.erase(pTex);
#endif
    delete pTex;
}

void GLRenderer::BeginScene()
{
    mStateValid = false;
    mHeatVerts.clear();
    mHeatDraws.clear();
}

void GLRenderer::EndScene()
{
    Flush();
}

// Draws after this only inside the rectangle (logical pixels, top left origin, as Clear's), the whole frame again for
// one that covers it.
void GLRenderer::SetClipRect(f32 left, f32 top, f32 right, f32 bottom)
{
    if (!mReady)
    {
        return;
    }
    mClipping = left > 0 || top > 0 || right < mLogicalW || bottom < mLogicalH;
    mClip[0] = left;
    mClip[1] = top;
    mClip[2] = right;
    mClip[3] = bottom;
    mBatchClip = -1;
    if (mBatch.empty())
    {
        ApplyClip();
    }
}

void GLRenderer::ApplyClip()
{
    ApplyClipRect(mClipping, mClip);
}

void GLRenderer::ApplyClipRect(bool clipping, const f32* pRect)
{
    if (!clipping)
    {
        gl.glDisable(GL_SCISSOR_TEST);
        return;
    }
    const f32 sx = (f32)mTargetW / mLogicalW;
    const f32 sy = (f32)mTargetH / mLogicalH;
    // Rounded outward: every pixel the rectangle touches stays drawable.
    const GLint x0 = (GLint)floorf(pRect[0] * sx), y0 = (GLint)floorf(pRect[1] * sy);
    const GLint x1 = (GLint)ceilf(pRect[2] * sx), y1 = (GLint)ceilf(pRect[3] * sy);
    gl.glEnable(GL_SCISSOR_TEST);
    gl.glScissor(x0, y0, x1 - x0, y1 - y0);
}

void GLRenderer::CreateLightGrid()
{
    GLuint* pTex[2] = {&mLightCellTex, &mLightIndexTex};
    for (int i = 0; i < 2; i++)
    {
        gl.glGenTextures(1, pTex[i]);
        gl.glActiveTexture(GL_TEXTURE0 + (i ? kLightIndexUnit : kLightCellUnit));
        gl.glBindTexture(GL_TEXTURE_2D, *pTex[i]);
        gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gl.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    }
    // Every light in every cell at most.
    const s32 rows = kMaxLights * kLightGrid * kLightGrid / kLightIndexWidth;
    mLightCells.assign((size_t)kLightGrid * kLightGrid * 2, 0);
    mLightIndices.assign((size_t)kLightIndexWidth * rows, 0);
    gl.glActiveTexture(GL_TEXTURE0 + kLightCellUnit);
    gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RG32UI, kLightGrid, kLightGrid, 0, GL_RG_INTEGER, GL_UNSIGNED_INT, &mLightCells[0]);
    gl.glActiveTexture(GL_TEXTURE0 + kLightIndexUnit);
    gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, kLightIndexWidth, rows, 0, GL_RED_INTEGER, GL_UNSIGNED_BYTE, &mLightIndices[0]);
    gl.glActiveTexture(GL_TEXTURE0);
    mLightGrid[0] = mLightGrid[1] = mLightGrid[2] = mLightGrid[3] = 0.0f;
}

// Each grid cell's lights: those whose reach (a square round the sphere's disc, a little wider for the fragments'
// rounding) overlaps it, in their order, so that a pixel sums the same lights in the same order as over all of them.
void GLRenderer::BinLights(const RLight* pLights, s32 count)
{
    if (!mLightCellTex)
    {
        return;
    }
    const f32 kMargin = 0.01f;
    f32 x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
    for (s32 i = 0; i < count; i++)
    {
        const RLight& l = pLights[i];
        const f32 r = l.radius + kMargin;
        x0 = i ? std::min(x0, l.x - r) : l.x - r;
        y0 = i ? std::min(y0, l.y - r) : l.y - r;
        x1 = i ? std::max(x1, l.x + r) : l.x + r;
        y1 = i ? std::max(y1, l.y + r) : l.y + r;
    }
    const f32 sx = count ? kLightGrid / std::max(x1 - x0, 1e-3f) : 0.0f;
    const f32 sy = count ? kLightGrid / std::max(y1 - y0, 1e-3f) : 0.0f;
    const auto cellOf = [](f32 v) { return v < 0.0f ? 0 : (v >= kLightGrid ? kLightGrid - 1 : (s32)v); };
    u32* pCells = &mLightCells[0];
    memset(pCells, 0, mLightCells.size() * sizeof(u32));
    for (int pass = 0; pass < 2; pass++)
    {
        for (s32 i = 0; i < count; i++)
        {
            const RLight& l = pLights[i];
            const f32 r = l.radius + kMargin;
            const s32 cx0 = cellOf((l.x - r - x0) * sx), cx1 = cellOf((l.x + r - x0) * sx);
            const s32 cy0 = cellOf((l.y - r - y0) * sy), cy1 = cellOf((l.y + r - y0) * sy);
            for (s32 cy = cy0; cy <= cy1; cy++)
            {
                for (s32 cx = cx0; cx <= cx1; cx++)
                {
                    u32* pCell = &pCells[(cy * kLightGrid + cx) * 2];
                    if (pass == 0)
                    {
                        pCell[1]++;
                    }
                    else
                    {
                        mLightIndices[pCell[0] + pCell[1]++] = (u8)i;
                    }
                }
            }
        }
        if (pass == 0)
        {
            // Each cell's first index, then its count again from 0 for the second pass.
            u32 start = 0;
            for (s32 c = 0; c < kLightGrid * kLightGrid; c++)
            {
                pCells[c * 2] = start;
                start += pCells[c * 2 + 1];
                pCells[c * 2 + 1] = 0;
            }
        }
    }
    const u32 total = pCells[(kLightGrid * kLightGrid - 1) * 2] + pCells[(kLightGrid * kLightGrid - 1) * 2 + 1];
    gl.glActiveTexture(GL_TEXTURE0 + kLightCellUnit);
    gl.glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kLightGrid, kLightGrid, GL_RG_INTEGER, GL_UNSIGNED_INT, pCells);
    if (total)
    {
        gl.glActiveTexture(GL_TEXTURE0 + kLightIndexUnit);
        gl.glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kLightIndexWidth, (total + kLightIndexWidth - 1) / kLightIndexWidth,
                           GL_RED_INTEGER, GL_UNSIGNED_BYTE, &mLightIndices[0]);
    }
    gl.glActiveTexture(GL_TEXTURE0);
    mLightGrid[0] = x0;
    mLightGrid[1] = y0;
    mLightGrid[2] = sx;
    mLightGrid[3] = sy;
}

void GLRenderer::SetLights(const RLight* pLights, s32 count, const f32* pAmbient, f32 unlitAmbient)
{
    if (!mReady)
    {
        return;
    }
    Flush();
    if (count > mMaxLights)
    {
        count = mMaxLights;
    }
    // The block's three arrays, each mMaxLights long.
    static f32 data[kMaxLights * 12];
    const s32 max = mMaxLights;
    for (s32 i = 0; i < count; i++)
    {
        const RLight& l = pLights[i];
        f32* pos = &data[i * 4];
        f32* col = &data[max * 4 + i * 4];
        pos[0] = l.x, pos[1] = l.y, pos[2] = l.z, pos[3] = l.radius;
        col[0] = l.r, col[1] = l.g, col[2] = l.b, col[3] = l.ceiling;
        f32* dir = &data[max * 8 + i * 4];
        dir[0] = l.dx, dir[1] = l.dy, dir[2] = l.width, dir[3] = l.beam;
        mBeamLight[i] = l.beam > 0.0f;
    }
    if (max > 0)
    {
        gl.glBindBuffer(GL_UNIFORM_BUFFER, mLightUbo);
        // Only the lights given: the shader reads none past count (its lists and grid index them).
        for (s32 a = 0; a < 3 && count > 0; a++)
        {
            gl.glBufferSubData(GL_UNIFORM_BUFFER, a * max * 16, count * 16, &data[a * max * 4]);
        }
        BinLights(pLights, count);
    }
    mNumLights = count;
    mAmbient[0] = pAmbient[0], mAmbient[1] = pAmbient[1], mAmbient[2] = pAmbient[2];
    mUnlitAmbient = unlitAmbient;
    mStateValid = false;
}

namespace
{
void SetVolumeParameters(const GLFuncs& gl)
{
    gl.glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl.glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl.glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl.glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    gl.glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAX_LEVEL, 0);
}
} // namespace

void GLRenderer::SetOcclusion(const u8* pCells, s32 width, s32 height, s32 depth, f32 strength)
{
    if (!mReady)
    {
        return;
    }
    Flush();
    mAoStrength = strength;
    mStateValid = false;
    if (!pCells)
    {
        return;
    }
    if (!mOccTex)
    {
        gl.glGenTextures(1, &mOccTex);
        gl.glGenTextures(2, mAoTex);
        gl.glGenFramebuffers(1, &mAoFbo);
    }
    gl.glActiveTexture(GL_TEXTURE0 + kOcclusionUnit);
    gl.glBindTexture(GL_TEXTURE_3D, mOccTex);
    gl.glTexImage3D(GL_TEXTURE_3D, 0, GL_R8, width, height, depth, 0, GL_RED, GL_UNSIGNED_BYTE, pCells);
    SetVolumeParameters(gl);

    // The baked volumes: a point every half block, the map's edges and the top of its levels included.
    const s32 grid[3] = {width * 2 + 1, height * 2 + 1, depth + 1};
    const bool resized = grid[0] != mAoGrid[0] || grid[1] != mAoGrid[1] || grid[2] != mAoGrid[2];
    const GLenum formats[2] = {GL_RGBA8, GL_R8};
    const GLenum layouts[2] = {GL_RGBA, GL_RED};
    const s32 units[2] = {kAoSidesUnit, kAoUpUnit};
    for (s32 i = 0; i < 2; i++)
    {
        gl.glActiveTexture(GL_TEXTURE0 + units[i]);
        gl.glBindTexture(GL_TEXTURE_3D, mAoTex[i]);
        if (resized)
        {
            gl.glTexImage3D(GL_TEXTURE_3D, 0, formats[i], grid[0], grid[1], grid[2], 0, layouts[i], GL_UNSIGNED_BYTE, NULL);
            SetVolumeParameters(gl);
        }
    }
    gl.glActiveTexture(GL_TEXTURE0);
    mAoGrid[0] = grid[0], mAoGrid[1] = grid[1], mAoGrid[2] = grid[2];

    gl.glBindFramebuffer(GL_FRAMEBUFFER, mAoFbo);
    const GLenum two[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    gl.glDrawBuffers(2, two);
    gl.glViewport(0, 0, grid[0], grid[1]);
    gl.glDisable(GL_BLEND);
    gl.glUseProgram(mAoBakeProgram);
    gl.glUniform3f(mUniBakeOccScale, 1.0f / width, 1.0f / height, 1.0f / depth);
    for (s32 z = 0; z < grid[2]; z++)
    {
        gl.glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, mAoTex[0], 0, z);
        gl.glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, mAoTex[1], 0, z);
        gl.glUniform1f(mUniBakeZ, (f32)z);
        DrawFullscreen();
    }
    BindTarget();
}

void GLRenderer::ApplyState(u32 state, int smooth)
{
    // The blend and the sampler belong to the context, the uniforms to the program in use (mBoundScene).
    if (!mStateValid || state != mAppliedState)
    {
        // A shadow keeps the colour (it writes zero) and takes the larger of the shadow masks.
        gl.glBlendEquation((state & RS_SHADOW) ? GL_MAX : GL_FUNC_ADD);
        if (state & RS_BLEND_ADD)
        {
            gl.glEnable(GL_BLEND);
            gl.glBlendFunc(GL_ONE, mTargetsShadows ? GL_ONE_MINUS_SRC_ALPHA : GL_ONE);
        }
        else if (state & RS_BLEND_ALPHA)
        {
            gl.glEnable(GL_BLEND);
            gl.glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        }
        else
        {
            gl.glDisable(GL_BLEND);
        }
        gl.glBindSampler(0, (state & kStateMipmap) ? mSamplerMip : (state & RS_FILTER_LINEAR) ? mSamplerLinear : mSamplerNearest);
        mAppliedState = state;
        mStateValid = true;
    }
    SceneProgram& sp = mScene[mBoundScene];
    const bool fresh = sp.mEpoch != mEpoch;
    sp.mEpoch = mEpoch;
    if (fresh || sp.mScaleSet[0] != 2.0f / mLogicalW || sp.mScaleSet[1] != 2.0f / mLogicalH)
    {
        sp.mScaleSet[0] = 2.0f / mLogicalW;
        sp.mScaleSet[1] = 2.0f / mLogicalH;
        gl.glUniform2f(sp.mScale, sp.mScaleSet[0], sp.mScaleSet[1]);
    }
    if (fresh || smooth != sp.mSmoothSet)
    {
        sp.mSmoothSet = smooth;
        gl.glUniform1i(sp.mSmooth, smooth);
    }
    // The values that do not depend on the state: their changes all clear mStateValid.
    if (fresh && mActiveScene == kSceneEnhanced)
    {
        gl.glUniform1i(sp.mPerPixel, mOptions.mPerPixelLighting ? 1 : 0);
        gl.glUniform1i(sp.mNumLights, mNumLights);
        gl.glUniform4f(sp.mLightGrid, mLightGrid[0], mLightGrid[1], mLightGrid[2], mLightGrid[3]);
        gl.glUniform3f(sp.mAmbient, mAmbient[0], mAmbient[1], mAmbient[2]);
        gl.glUniform1f(sp.mUnlitAmbient, mUnlitAmbient);
        static const char* sAoDebug = getenv("GTA2_AO_DEBUG");
        gl.glUniform1f(sp.mAo, mAoStrength);
        gl.glUniform1i(sp.mAoDebug, sAoDebug && atoi(sAoDebug) ? 1 : 0);
        gl.glUniform3f(sp.mAoGrid, (f32)mAoGrid[0], (f32)mAoGrid[1], (f32)mAoGrid[2]);
    }
    if (!fresh && state == sp.mState)
    {
        return;
    }
    sp.mState = state;
    gl.glUniform1i(sp.mUseTex, (state & RS_NO_TEXTURE) ? 0 : 1);
    if (mActiveScene == kSceneEnhanced)
    {
        gl.glUniform1i(sp.mAdditive, (state & RS_BLEND_ADD) ? (mTargetsShadows ? 2 : 1) : 0);
    }
    if (state & RS_PIXEL_EXACT)
    {
        gl.glUniform2f(sp.mOffset, 0.0f, 0.0f);
        gl.glUniform1f(sp.mSampleShift, 0.0f);
    }
    else if (mTargetsSamples)
    {
        // Edges of integer quads on pixel boundaries, so MSAA leaves them sharp; texels sampled
        // where D3D's pixel centres would see them.
        gl.glUniform2f(sp.mOffset, mOffsetX - 0.5f, mOffsetY - 0.5f);
        gl.glUniform1f(sp.mSampleShift, mSampleShift + 0.5f * mTargetW / mLogicalW);
    }
    else
    {
        gl.glUniform2f(sp.mOffset, mOffsetX, mOffsetY);
        gl.glUniform1f(sp.mSampleShift, mSampleShift);
    }
}

bool GLRenderer::ListsBeam(const u32* pLights) const
{
    if (pLights[0] == 0xFFFFFFFFu)
    {
        return true;
    }
    for (int k = 0; k < 8; k++)
    {
        const u32 b = (pLights[k >> 2] >> (8 * (k & 3))) & 255u;
        if (!b)
        {
            return false;
        }
        if (mBeamLight[b - 1])
        {
            return true;
        }
    }
    return false;
}

void GLRenderer::DrawTriangles(const RVertex* pVerts, s32 count, RTexture* pTex, u32 state)
{
    if (!mReady || count <= 0)
    {
        return;
    }
    if (!pTex || !pTex->mId)
    {
        state |= RS_NO_TEXTURE;
        pTex = 0;
    }
    if (pVerts[0].lit <= 0.5f)
    {
        state |= kStateUnlit;
    }
    else if (!ListsBeam(pVerts[0].lights))
    {
        state |= kStateNoBeam;
    }
    const GLuint id = pTex ? pTex->DrawId() : 0;
    if ((s32)mBatch.size() + count > kMaxBatchVerts)
    {
        Flush();
    }
    if (mBatchClip < 0)
    {
        const BatchClip clip = {mClipping, {mClip[0], mClip[1], mClip[2], mClip[3]}};
        mClips.push_back(clip);
        mBatchClip = (s32)mClips.size() - 1;
    }
    if (mDraws.empty() || id != mBatchTex || state != mBatchState || mDraws.back().mClip != mBatchClip)
    {
        const BatchDraw draw = {(s32)mBatch.size(), 0, id, pTex ? pTex->mLevels : 1, state, mBatchClip};
        mDraws.push_back(draw);
        mBatchTex = id;
        mBatchState = state;
    }
    mDraws.back().mCount += count;
    const size_t first = mBatch.size();
    mBatch.insert(mBatch.end(), pVerts, pVerts + count);
    const f32 layer = pTex ? (f32)pTex->DrawLayer() : 0.0f;
    for (size_t i = first; i + 2 < mBatch.size(); i += 3)
    {
        RVertex* pTri = &mBatch[i];
        // A triangle of one depth interpolates alike at any w; w 1 keeps clip coordinates and 1/w in range for low
        // precision GPUs (the HUD comes with 1/w 0.0001).
        if (pTri[0].rhw == pTri[1].rhw && pTri[0].rhw == pTri[2].rhw)
        {
            pTri[0].rhw = pTri[1].rhw = pTri[2].rhw = 1.0f;
        }
        const f32 face = pTri[0].ao > 0.0f ? AxisFace(pTri) : 0.0f;
        for (int c = 0; c < 3; c++)
        {
            pTri[c].layer = layer;
            pTri[c].face = face;
        }
    }
}

// A shadow draw writes only the mask; a primitive without per pixel lighting needs no lights at all.
int GLRenderer::EnhancedVariant(u32 state)
{
    if (state & RS_SHADOW)
    {
        return kSceneShadow;
    }
    if (state & kStateUnlit)
    {
        return kSceneUnlit;
    }
    return (state & kStateNoBeam) ? kSceneNoBeam : kSceneEnhanced;
}

void GLRenderer::Flush()
{
    if (mBatch.empty() || !mReady)
    {
        ResetBatch();
        return;
    }
    const bool enhanced = mProgram && (mOptions.mBloom > 0.0f || mOptions.mPerPixelLighting || mTargetsShadows || mAoStrength > 0.0f);
    const int scene = enhanced ? kSceneEnhanced : kSceneFaithful;
    if (scene != mActiveScene)
    {
        mActiveScene = scene;
        mStateValid = false;
    }
    // The target, program and vertex array stay from the last batch unless something else drew since (mStateValid).
    if (!mStateValid)
    {
        BindTarget();
        gl.glBindVertexArray(mVao);
        gl.glActiveTexture(GL_TEXTURE0);
        mBoundScene = -1;
        mEpoch++;
    }
    gl.glBindBuffer(GL_ARRAY_BUFFER, mVbo);
    gl.glBufferData(GL_ARRAY_BUFFER, mBatch.size() * sizeof(RVertex), &mBatch[0], GL_STREAM_DRAW);
    s32 appliedClip = -1;
    for (const BatchDraw& d : mDraws)
    {
        if (d.mClip != appliedClip)
        {
            appliedClip = d.mClip;
            ApplyClipRect(mClips[d.mClip].mClipping, mClips[d.mClip].mRect);
        }
        const int program = enhanced ? EnhancedVariant(d.mState) : kSceneFaithful;
        if (program != mBoundScene)
        {
            mBoundScene = program;
            gl.glUseProgram(mScene[program].mId);
        }
        const int smooth = mSmoothMagnify ? !(d.mState & RS_TEXELS)
                           : mOptions.mTextureFilter == 4 && (d.mState & RS_FILTER_LINEAR) ? 2
                                                                                            : 0;
        gl.glBindTexture(GL_TEXTURE_2D_ARRAY, d.mTex ? d.mTex : mWhiteTex);
        const u32 state = mOptions.mTextureFilter == 3 && !mSmoothMagnify ? d.mState & ~RS_FILTER_LINEAR : d.mState;
        const bool mipmap = mOptions.Mipmaps() && d.mTex && d.mLevels > 1 && (state & (RS_FILTER_LINEAR | RS_PIXEL_EXACT)) == RS_FILTER_LINEAR;
        ApplyState(mipmap ? state | kStateMipmap : state, smooth);
        gl.glDrawArrays(GL_TRIANGLES, d.mFirst, (GLsizei)d.mCount);
        mDrawCalls++;
    }
    mVertices += (u32)mBatch.size();
    // GL's clip as SetClipRect last asked, for what draws next without a batch.
    const BatchClip& last = mClips[appliedClip];
    if (last.mClipping != mClipping || (mClipping && memcmp(last.mRect, mClip, sizeof(mClip)) != 0))
    {
        ApplyClip();
    }
    ResetBatch();
}

void GLRenderer::ResetBatch()
{
    mBatch.clear();
    mDraws.clear();
    mClips.clear();
    mBatchClip = -1;
    mBatchTex = 0;
}

void GLRenderer::DrawFullscreen()
{
    gl.glBindVertexArray(mVao);
    gl.glDrawArrays(GL_TRIANGLES, 0, 3);
}

void GLRenderer::CompositeSurface(const u16* pPixels, s32 pitchBytes, s32 width, s32 height, u16 key)
{
    if (!mReady || !pPixels)
    {
        return;
    }
    Flush();
    mSurfaceRgba.resize((size_t)width * height);
    for (s32 y = 0; y < height; y++)
    {
        const u16* row = (const u16*)((const u8*)pPixels + (size_t)y * pitchBytes);
        u32* out = &mSurfaceRgba[(size_t)y * width];
        for (s32 x = 0; x < width; x++)
        {
            const u16 p = row[x];
            if (p == key)
            {
                out[x] = 0;
                continue;
            }
            const u32 r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
            out[x] = ((r << 3) | (r >> 2)) | (((g << 2) | (g >> 4)) << 8) | (((b << 3) | (b >> 2)) << 16) | 0xFF000000u;
        }
    }
    gl.glBindTexture(GL_TEXTURE_2D, mSurfaceTex);
    if (mSurfaceW != width || mSurfaceH != height)
    {
        gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, &mSurfaceRgba[0]);
        mSurfaceW = width;
        mSurfaceH = height;
    }
    else
    {
        gl.glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, &mSurfaceRgba[0]);
    }

    BindTarget();
    const GLenum buffers[3] = {GL_COLOR_ATTACHMENT0, GL_NONE, GL_COLOR_ATTACHMENT2};
    gl.glDrawBuffers(mTargetsShadows ? 3 : 1, buffers);
    gl.glUseProgram(mPresentProgram);
    gl.glUniform3f(mUniGamma, 1.0f, 1.0f, 1.0f);
    gl.glUniform1i(mUniFlipY, 0);
    gl.glActiveTexture(GL_TEXTURE0);
    gl.glBindSampler(0, mSamplerNearest);
    gl.glEnable(GL_BLEND);
    gl.glBlendEquation(GL_FUNC_ADD);
    gl.glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    DrawFullscreen();
    SetDrawBuffers();
    mStateValid = false;
}

void GLRenderer::FinishFrame()
{
    if (!mReady)
    {
        return;
    }
    Flush();
    // A clip left set must not cut the frame's own passes.
    mClipping = false;
    ApplyClip();
    ResolveMultisample();
    CopyStagedTextures();
    // The shadow mask and the bloom are applied by the final pass (Compose), as the frame is presented.
    mComposeShadows = mTargetsShadows;
    mShadowClearPending = mTargetsShadows;
    mComposeBloom = mTargetsBloom && mOptions.mBloom > 0.0f;
    mPostValid = false;
    if (!mComposeBloom)
    {
        mStateValid = false;
        return;
    }
    gl.glDisable(GL_BLEND);
    gl.glActiveTexture(GL_TEXTURE0);
    gl.glBindSampler(0, mSamplerLinear);

    // Additive contributions, quarter size.
    gl.glBindFramebuffer(GL_FRAMEBUFFER, mBlurFbo[0]);
    gl.glViewport(0, 0, mBlurW, mBlurH);
    gl.glUseProgram(mDownProgram);
    gl.glUniform2f(mUniDownTexel, 1.0f / mTargetW, 1.0f / mTargetH);
    gl.glBindTexture(GL_TEXTURE_2D, mBloomSrcTex);
    DrawFullscreen();

    gl.glUseProgram(mBlurProgram);
    for (int pass = 0; pass < 2; pass++)
    {
        gl.glBindFramebuffer(GL_FRAMEBUFFER, mBlurFbo[1 - pass]);
        gl.glUniform2f(mUniBlurStep, pass == 0 ? 1.0f / mBlurW : 0.0f, pass == 0 ? 0.0f : 1.0f / mBlurH);
        gl.glBindTexture(GL_TEXTURE_2D, mBlurTex[pass]);
        DrawFullscreen();
    }
    mStateValid = false;
}

// The scene's colour with the shadow mask and bloom (FinishFrame) into the bound framebuffer's viewport.
void GLRenderer::Compose(bool flipY, const f32* pGamma, GLuint sampler)
{
    gl.glUseProgram(mComposeProgram);
    gl.glUniform1f(mUniBloomIntensity, mComposeBloom ? mOptions.mBloom : 0.0f);
    gl.glUniform1i(mUniComposeShadows, mComposeShadows ? 1 : 0);
    gl.glUniform3f(mUniComposeGamma, pGamma[0], pGamma[1], pGamma[2]);
    gl.glUniform1i(mUniComposeFlipY, flipY ? 1 : 0);
    gl.glActiveTexture(GL_TEXTURE0);
    gl.glBindTexture(GL_TEXTURE_2D, mFboTex);
    gl.glBindSampler(0, sampler);
    gl.glActiveTexture(GL_TEXTURE1);
    gl.glBindTexture(GL_TEXTURE_2D, mComposeBloom ? mBlurTex[0] : 0);
    gl.glBindSampler(1, mSamplerLinear);
    gl.glActiveTexture(GL_TEXTURE0 + kComposeShadowUnit);
    gl.glBindTexture(GL_TEXTURE_2D, mComposeShadows ? mShadowTex : 0);
    gl.glBindSampler(kComposeShadowUnit, sampler);
    gl.glDisable(GL_BLEND);
    DrawFullscreen();
    gl.glBindSampler(kComposeShadowUnit, 0);
    gl.glBindSampler(1, 0);
    gl.glActiveTexture(GL_TEXTURE0);
    mStateValid = false;
}

void GLRenderer::SetGamma(f32 r, f32 g, f32 b)
{
    mGamma[0] = r > 0.05f ? r : 0.05f;
    mGamma[1] = g > 0.05f ? g : 0.05f;
    mGamma[2] = b > 0.05f ? b : 0.05f;
}

void GLRenderer::Present(s32 drawableW, s32 drawableH)
{
    if (!mReady)
    {
        return;
    }
    Flush();
    gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.glViewport(0, 0, drawableW, drawableH);
    gl.glClearColor(0, 0, 0, 1);
    gl.glClear(GL_COLOR_BUFFER_BIT);

    // Keep the aspect ratio of the logical target.
    s32 w = drawableW;
    s32 h = (s32)((long long)drawableW * mLogicalH / mLogicalW);
    if (h > drawableH)
    {
        h = drawableH;
        w = (s32)((long long)drawableH * mLogicalW / mLogicalH);
    }
    gl.glViewport((drawableW - w) / 2, (drawableH - h) / 2, w, h);
    const bool exact = (w == mTargetW && h == mTargetH) || (w % mTargetW == 0 && h % mTargetH == 0);
    if (!mPostValid && (mComposeShadows || mComposeBloom))
    {
        Compose(true, mGamma, exact ? mSamplerNearest : mSamplerLinear);
    }
    else
    {
        gl.glUseProgram(mPresentProgram);
        gl.glUniform3f(mUniGamma, mGamma[0], mGamma[1], mGamma[2]);
        gl.glUniform1i(mUniFlipY, 1);
        gl.glActiveTexture(GL_TEXTURE0);
        gl.glBindTexture(GL_TEXTURE_2D, mPostValid ? mPostTex : mFboTex);
        gl.glBindSampler(0, exact ? mSamplerNearest : mSamplerLinear);
        gl.glDisable(GL_BLEND);
        DrawFullscreen();
    }
    mStateValid = false;
    mNewFrame = true;
    if (drawableW != mDrawableW || drawableH != mDrawableH)
    {
        mDrawableW = drawableW;
        mDrawableH = drawableH;
        UpdateTargetSize();
    }
}

void GLRenderer::PresentImage(const u8* pRgba, s32 width, s32 height, s32 drawableW, s32 drawableH)
{
    if (!mReady || !pRgba || width <= 0 || height <= 0)
    {
        return;
    }
    Flush();
    gl.glBindTexture(GL_TEXTURE_2D, mSurfaceTex);
    if (mSurfaceW != width || mSurfaceH != height)
    {
        gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pRgba);
        mSurfaceW = width;
        mSurfaceH = height;
    }
    else
    {
        gl.glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pRgba);
    }
    gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.glViewport(0, 0, drawableW, drawableH);
    gl.glClearColor(0, 0, 0, 1);
    gl.glClear(GL_COLOR_BUFFER_BIT);
    s32 w = drawableW;
    s32 h = (s32)((long long)drawableW * height / width);
    if (h > drawableH)
    {
        h = drawableH;
        w = (s32)((long long)drawableH * width / height);
    }
    gl.glViewport((drawableW - w) / 2, (drawableH - h) / 2, w, h);
    gl.glUseProgram(mPresentProgram);
    gl.glUniform3f(mUniGamma, mGamma[0], mGamma[1], mGamma[2]);
    gl.glUniform1i(mUniFlipY, 1);
    gl.glActiveTexture(GL_TEXTURE0);
    gl.glBindSampler(0, w % width == 0 && h % height == 0 ? mSamplerNearest : mSamplerLinear);
    gl.glDisable(GL_BLEND);
    DrawFullscreen();
    mStateValid = false;
}

void GLRenderer::ReadPresented(std::vector<u8>& out, s32 drawableW, s32 drawableH)
{
    out.resize((size_t)drawableW * drawableH * 4);
    if (!mReady)
    {
        return;
    }
    gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.glReadPixels(0, 0, drawableW, drawableH, GL_RGBA, GL_UNSIGNED_BYTE, &out[0]);
    const size_t row = (size_t)drawableW * 4;
    std::vector<u8> tmp(row);
    for (s32 y = 0; y < drawableH / 2; y++)
    {
        u8* a = &out[(size_t)y * row];
        u8* b = &out[(size_t)(drawableH - 1 - y) * row];
        memcpy(&tmp[0], a, row);
        memcpy(a, b, row);
        memcpy(b, &tmp[0], row);
    }
}

void GLRenderer::ReadLogical(std::vector<u8>& out)
{
    out.resize((size_t)mTargetW * mTargetH * 4);
    if (!mReady)
    {
        return;
    }
    Flush();
    if (!mPostValid && (mComposeShadows || mComposeBloom))
    {
        if (!mPostTexSized)
        {
            gl.glBindTexture(GL_TEXTURE_2D, mPostTex);
            gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, mTargetW, mTargetH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            gl.glBindFramebuffer(GL_FRAMEBUFFER, mPostFbo);
            gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mPostTex, 0);
            mPostTexSized = true;
        }
        gl.glBindFramebuffer(GL_FRAMEBUFFER, mPostFbo);
        gl.glViewport(0, 0, mTargetW, mTargetH);
        const f32 one[3] = {1.0f, 1.0f, 1.0f};
        Compose(false, one, mSamplerNearest);
        mPostValid = true;
    }
    gl.glBindFramebuffer(GL_FRAMEBUFFER, mPostValid ? mPostFbo : mFbo);
    gl.glReadBuffer(GL_COLOR_ATTACHMENT0);
    gl.glReadPixels(0, 0, mTargetW, mTargetH, GL_RGBA, GL_UNSIGNED_BYTE, &out[0]);
}
