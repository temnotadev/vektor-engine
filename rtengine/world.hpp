#pragma once

#include <GLFW/glfw3.h>   

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include "physics.hpp"
#include "audio.hpp"
#include "fbxloader.hpp"


constexpr float kPi = 3.14159265359f;
struct V3 { float x, y, z; };
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(V3 a) { return std::sqrt(dot(a, a)); }
inline V3 normalize(V3 a) { float l = length(a); return l > 0 ? a * (1.0f / l) : V3{0, 1, 0}; }
inline float lum(V3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }


inline V3 rotateEuler(V3 p, V3 deg) {
    float rx = deg.x * kPi / 180, ry = deg.y * kPi / 180, rz = deg.z * kPi / 180;
    float cx = std::cos(rx), sx = std::sin(rx), cy = std::cos(ry), sy = std::sin(ry), cz = std::cos(rz), sz = std::sin(rz);
    p = {p.x, p.y * cx - p.z * sx, p.y * sx + p.z * cx};
    p = {p.x * cy + p.z * sy, p.y, -p.x * sy + p.z * cy};
    p = {p.x * cz - p.y * sz, p.x * sz + p.y * cz, p.z};
    return p;
}


constexpr uint32_t MAX_TRIS = 262144, MAX_LIGHTS = 16384;
constexpr uint32_t CACHE_MAX_TEXELS = 262144;     
constexpr int TEX_SIZE = 512, TEX_MIPS = 10, MAX_TEX_LAYERS = 64;

struct GpuTri {                                     
    float p0[4], p1[4], p2[4], albedo[4], emission[4];
    float uv01[4];                                  
    float uv2m[4];                                  
    uint32_t cache[4];                              
    float material[4];
    float previousP0[4], previousP1[4], previousP2[4];
    uint32_t objectId, pad0, pad1, pad2;
};
static_assert(sizeof(GpuTri) == 208, "GpuTri must match the std430 Tri struct in common.glsl");

enum LightType : uint32_t { LIGHT_TRI = 0, LIGHT_POINT = 1, LIGHT_SPOT = 2, LIGHT_DIR = 3 };
struct GpuLight {                                   
    float pos[3]; float radius;
    float dir[3]; uint32_t type;
    float color[3]; float range;
    float cosOuter, cosInner; uint32_t tri; float power;
    uint32_t strictAttenuation, pad0, pad1, pad2;
};
static_assert(sizeof(GpuLight) == 80, "GpuLight must match the std430 Light struct in common.glsl");
inline void setF3(float* d, V3 v) { d[0] = v.x; d[1] = v.y; d[2] = v.z; }






struct GpuBVHNode {                                 
    float bmin[3]; float power;                     
    float bmax[3]; uint32_t leftOrLight;             
    uint32_t rightOrLeaf; uint32_t pad0, pad1, pad2; 
};
static_assert(sizeof(GpuBVHNode) == 48, "GpuBVHNode must match the std430 BVHNode struct in common.glsl");

inline size_t texLevelOffset(int level) { size_t off = 0; for (int l = 0; l < level; ++l) { size_t s = TEX_SIZE >> l; off += s * s * 4; } return off; }
inline size_t texTotalBytes() { return texLevelOffset(TEX_MIPS); }


struct MTri { V3 p[3]; float uv[3][2]; };
struct Mesh {
    std::string name;
    std::vector<MTri> tris;
    FBXModelData fbx;
    bool hasFBX = false;
};
inline int selectedAnimationIndex(const FBXModelData& model,
                                  const std::string& clip) {
    if (clip.empty()) return model.activeAnimation;
    for (size_t i = 0; i < model.animations.size(); ++i)
        if (model.animations[i].name == clip)
            return static_cast<int>(i);
    return -1;
}
struct Object {
    std::string name; int mesh = 0;
    V3 pos{0, 0, 0}, rot{0, 0, 0}, size{1, 1, 1}, color{0.73f, 0.73f, 0.73f}, emit{0, 0, 0};
    int tex = -1; float uvscale = 1.0f;
    std::vector<int> materialTexIds;
    std::string material;
    bool texClamp = false, texNearest = false;
    bool collide = true;                              
    bool collisionOnly = false;
    bool physicsEnabled = false;
    bool physicsDynamic = false;
    float mass = 1.0f;
    float friction = 0.2f;
    float restitution = 0.0f;
    bool grabable = false;
    std::string modelId;
    std::string animationClip;
    std::string previousAnimationClip;
    V3 previousPos{0, 0, 0}, previousRot{0, 0, 0}, previousSize{1, 1, 1};
    bool previousTransformValid = false;
    double animationTime = 0.0, previousAnimationTime = 0.0;
};
struct Material {
    V3 color{1, 1, 1};
    int tex = -1, normal = -1;
    float metallic = 0.0f, smoothness = 0.5f, reflectivity = 0.0f;
    float tiling = 1.0f;
    float ssrBlur = -1.0f;
    bool ssr = false;
};
struct LightDef {
    std::string name; uint32_t type = LIGHT_POINT;
    V3 pos{0, 0, 0}, dir{0, -1, 0}, color{1, 1, 1};
    float intensity = 1.0f;                                            
    float radius = 0.03f, range = 5.0f, inner = 20.0f, outer = 35.0f;   
    bool strictAttenuation = false;
};





struct SoundDef {
    std::string name;
    std::string path;
    V3 pos{0, 0, 0};
    float volume = 1.0f;
    float pan = 0.0f;
    float range = 10.0f;
    bool loop = false;
    bool autoplay = false;
    bool spatial = false;
};
struct TexUpload { uint32_t layer; std::vector<uint8_t> data; };   


struct OBB { V3 c{0, 0, 0}; V3 ax[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}; float h[3] = {0, 0, 0}; };


inline bool obbOverlap(const OBB& A, const OBB& B) {
    V3 d = B.c - A.c;
    auto separated = [&](V3 L) {
        float l2 = dot(L, L);
        if (l2 < 1e-8f) return false;                 
        L = L * (1.0f / std::sqrt(l2));
        float ra = 0, rb = 0;
        for (int i = 0; i < 3; ++i) { ra += std::fabs(dot(A.ax[i], L)) * A.h[i]; rb += std::fabs(dot(B.ax[i], L)) * B.h[i]; }
        return std::fabs(dot(d, L)) > ra + rb + 1e-5f;
    };
    for (int i = 0; i < 3; ++i) if (separated(A.ax[i]) || separated(B.ax[i])) return false;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) if (separated(cross(A.ax[i], B.ax[j]))) return false;
    return true;
}


inline void addFace(Mesh& m, V3 c, V3 n, V3 u, V3 v) {
    V3 P[4] = {c - u * 0.5f - v * 0.5f, c + u * 0.5f - v * 0.5f, c + u * 0.5f + v * 0.5f, c - u * 0.5f + v * 0.5f};
    float UV[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    if (dot(cross(P[1] - P[0], P[2] - P[0]), n) < 0) { std::swap(P[1], P[3]); std::swap(UV[1], UV[3]); }
    for (int k : {1, 2}) {
        MTri t{};
        int idx[3] = {0, k, k + 1};
        for (int i = 0; i < 3; ++i) { t.p[i] = P[idx[i]]; t.uv[i][0] = UV[idx[i]][0]; t.uv[i][1] = UV[idx[i]][1]; }
        m.tris.push_back(t);
    }
}
inline Mesh makeCube() {
    Mesh m; m.name = "cube";
    addFace(m, {0, 0, 0.5f}, {0, 0, 1}, {1, 0, 0}, {0, 1, 0});
    addFace(m, {0, 0, -0.5f}, {0, 0, -1}, {1, 0, 0}, {0, 1, 0});
    addFace(m, {0.5f, 0, 0}, {1, 0, 0}, {0, 0, 1}, {0, 1, 0});
    addFace(m, {-0.5f, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 1, 0});
    addFace(m, {0, 0.5f, 0}, {0, 1, 0}, {1, 0, 0}, {0, 0, 1});
    addFace(m, {0, -0.5f, 0}, {0, -1, 0}, {1, 0, 0}, {0, 0, 1});
    return m;
}
inline Mesh makeQuad() {                            
    Mesh m; m.name = "quad";
    addFace(m, {0, 0, 0}, {0, 1, 0}, {1, 0, 0}, {0, 0, 1});
    return m;
}
inline Mesh makeSphere() {
    Mesh m; m.name = "sphere";
    const int lon = 24, lat = 16;
    auto pt = [&](int i, int j) {
        float th = kPi * float(i) / lat, ph = 2 * kPi * float(j) / lon;
        return V3{0.5f * std::sin(th) * std::cos(ph), 0.5f * std::cos(th), 0.5f * std::sin(th) * std::sin(ph)};
    };
    for (int i = 0; i < lat; ++i)
        for (int j = 0; j < lon; ++j) {
            V3 P[4] = {pt(i, j), pt(i, j + 1), pt(i + 1, j + 1), pt(i + 1, j)};
            float UV[4][2] = {{float(j) / lon, float(i) / lat}, {float(j + 1) / lon, float(i) / lat},
                              {float(j + 1) / lon, float(i + 1) / lat}, {float(j) / lon, float(i + 1) / lat}};
            for (int k : {1, 2}) {
                int idx[3] = {0, k, k + 1};
                V3 a = P[idx[0]], b = P[idx[1]], c = P[idx[2]];
                V3 n = cross(b - a, c - a);
                if (length(n) < 1e-9f) continue;                          
                if (dot(n, a + b + c) < 0) std::swap(idx[1], idx[2]);     
                MTri t{};
                for (int q = 0; q < 3; ++q) { t.p[q] = P[idx[q]]; t.uv[q][0] = UV[idx[q]][0]; t.uv[q][1] = UV[idx[q]][1]; }
                m.tris.push_back(t);
            }
        }
    return m;
}


inline bool loadObj(const std::string& path, bool fit, Mesh& out, std::string& err) {
    std::ifstream f(path);
    if (!f) { err = "cannot open file"; return false; }
    std::vector<V3> P;
    std::vector<std::array<float, 2>> T;
    std::vector<bool> hasUV;
    out.tris.clear();
    std::string line;
    while (std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        std::istringstream ss(line);
        std::string tag;
        ss >> tag;
        if (tag == "v") { V3 v{0, 0, 0}; ss >> v.x >> v.y >> v.z; P.push_back(v); }
        else if (tag == "vt") { std::array<float, 2> t{0, 0}; ss >> t[0] >> t[1]; t[1] = 1.0f - t[1]; T.push_back(t); }
        else if (tag == "f") {
            struct FV { int p, t; };
            std::vector<FV> fv;
            std::string tok;
            bool ok = true;
            while (ss >> tok) {
                int pi = 0, ti = 0;
                size_t s1 = tok.find('/');
                pi = std::atoi(tok.substr(0, s1).c_str());
                if (s1 != std::string::npos) {
                    size_t s2 = tok.find('/', s1 + 1);
                    std::string tpart = tok.substr(s1 + 1, s2 == std::string::npos ? std::string::npos : s2 - s1 - 1);
                    if (!tpart.empty()) ti = std::atoi(tpart.c_str());
                }
                int pIdx = pi > 0 ? pi - 1 : (int)P.size() + pi;
                int tIdx = ti > 0 ? ti - 1 : (ti < 0 ? (int)T.size() + ti : -1);
                if (pIdx < 0 || pIdx >= (int)P.size()) { ok = false; break; }
                if (tIdx >= (int)T.size()) tIdx = -1;
                fv.push_back({pIdx, tIdx});
            }
            if (!ok || fv.size() < 3) continue;
            for (size_t i = 1; i + 1 < fv.size(); ++i) {
                FV idx[3] = {fv[0], fv[i], fv[i + 1]};
                MTri t{};
                bool allUV = true;
                for (int q = 0; q < 3; ++q) {
                    t.p[q] = P[idx[q].p];
                    if (idx[q].t >= 0) { t.uv[q][0] = T[idx[q].t][0]; t.uv[q][1] = T[idx[q].t][1]; } else allUV = false;
                }
                hasUV.push_back(allUV);
                out.tris.push_back(t);
            }
        }
    }
    if (out.tris.empty()) { err = "no faces found"; return false; }

    if (fit) {                                       
        V3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
        for (auto& t : out.tris) for (auto& p : t.p) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
        float ext = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 1e-9f});
        V3 c{(lo.x + hi.x) * 0.5f, lo.y, (lo.z + hi.z) * 0.5f};
        for (auto& t : out.tris) for (auto& p : t.p) p = (p - c) * (1.0f / ext);
    }
    for (size_t i = 0; i < out.tris.size(); ++i) {   
        if (hasUV[i]) continue;
        auto& t = out.tris[i];
        V3 n = cross(t.p[1] - t.p[0], t.p[2] - t.p[0]);
        float ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
        for (int q = 0; q < 3; ++q) {
            if (ay >= ax && ay >= az) { t.uv[q][0] = t.p[q].x; t.uv[q][1] = t.p[q].z; }
            else if (ax >= az)        { t.uv[q][0] = t.p[q].z; t.uv[q][1] = t.p[q].y; }
            else                      { t.uv[q][0] = t.p[q].x; t.uv[q][1] = t.p[q].y; }
        }
    }
    return true;
}


inline bool loadTextureData(const std::string& path, std::vector<uint8_t>& out) {
    int w, h, n;
    unsigned char* px = stbi_load(path.c_str(), &w, &h, &n, 4);
    if (!px) return false;
    out.assign(texTotalBytes(), 0);
    for (int y = 0; y < TEX_SIZE; ++y)
        for (int x = 0; x < TEX_SIZE; ++x) {
            float fx = std::max(0.0f, (x + 0.5f) * w / TEX_SIZE - 0.5f), fy = std::max(0.0f, (y + 0.5f) * h / TEX_SIZE - 0.5f);
            int x0 = std::min((int)fx, w - 1), y0 = std::min((int)fy, h - 1), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
            float tx = fx - x0, ty = fy - y0;
            for (int c = 0; c < 4; ++c) {
                float a = px[(y0 * w + x0) * 4 + c] * (1 - tx) + px[(y0 * w + x1) * 4 + c] * tx;
                float b = px[(y1 * w + x0) * 4 + c] * (1 - tx) + px[(y1 * w + x1) * 4 + c] * tx;
                out[(size_t(y) * TEX_SIZE + x) * 4 + c] = (uint8_t)std::lround(a * (1 - ty) + b * ty);
            }
        }
    stbi_image_free(px);
    for (int l = 1; l < TEX_MIPS; ++l) {
        size_t s = TEX_SIZE >> l, ps = TEX_SIZE >> (l - 1);
        uint8_t* dst = out.data() + texLevelOffset(l);
        const uint8_t* src = out.data() + texLevelOffset(l - 1);
        for (size_t y = 0; y < s; ++y)
            for (size_t x = 0; x < s; ++x)
                for (int c = 0; c < 4; ++c) {
                    int sum = src[((2 * y) * ps + 2 * x) * 4 + c] + src[((2 * y) * ps + 2 * x + 1) * 4 + c] +
                              src[((2 * y + 1) * ps + 2 * x) * 4 + c] + src[((2 * y + 1) * ps + 2 * x + 1) * 4 + c];
                    dst[(y * s + x) * 4 + c] = (uint8_t)((sum + 2) / 4);
                }
    }
    return true;
}


inline void buildAlias(const std::vector<float>& w, std::vector<float>& prob, std::vector<uint32_t>& alias) {
    size_t n = w.size();
    prob.assign(n, 1.0f); alias.assign(n, 0);
    if (n == 0) return;
    double sum = 0;
    for (float x : w) sum += x;
    std::vector<double> p(n);
    std::vector<size_t> small, large;
    for (size_t i = 0; i < n; ++i) { p[i] = sum > 0 ? w[i] * double(n) / sum : 1.0; (p[i] < 1.0 ? small : large).push_back(i); }
    while (!small.empty() && !large.empty()) {
        size_t s = small.back(); small.pop_back();
        size_t l = large.back(); large.pop_back();
        prob[s] = float(p[s]); alias[s] = (uint32_t)l;
        p[l] = p[l] + p[s] - 1.0;
        (p[l] < 1.0 ? small : large).push_back(l);
    }
}






inline void buildLightBVH(const std::vector<GpuLight>& lights, std::vector<GpuBVHNode>& nodes) {
    nodes.clear();
    size_t n = lights.size();
    if (n == 0) return;

    struct Item { V3 lo, hi; float power; uint32_t idx; };
    std::vector<Item> items(n);
    for (size_t i = 0; i < n; ++i) {
        const GpuLight& L = lights[i];
        V3 p{L.pos[0], L.pos[1], L.pos[2]};
        float r = (L.type == LIGHT_TRI) ? std::max(L.radius, 1e-3f)
                                        : std::min(L.range, 1000.0f);
        items[i].lo    = V3{p.x - r, p.y - r, p.z - r};
        items[i].hi    = V3{p.x + r, p.y + r, p.z + r};
        items[i].power = L.power;
        items[i].idx   = (uint32_t)i;
    }

    nodes.reserve(2 * n - 1);

    std::function<uint32_t(size_t, size_t)> build = [&](size_t lo, size_t hi) -> uint32_t {
        V3 bmin{1e30f, 1e30f, 1e30f}, bmax{-1e30f, -1e30f, -1e30f};
        double power = 0;
        for (size_t i = lo; i < hi; ++i) {
            bmin = {std::min(bmin.x, items[i].lo.x), std::min(bmin.y, items[i].lo.y), std::min(bmin.z, items[i].lo.z)};
            bmax = {std::max(bmax.x, items[i].hi.x), std::max(bmax.y, items[i].hi.y), std::max(bmax.z, items[i].hi.z)};
            power += items[i].power;
        }
        uint32_t ni = (uint32_t)nodes.size();
        nodes.emplace_back();
        GpuBVHNode node{};
        setF3(node.bmin, bmin); setF3(node.bmax, bmax); node.power = float(power);

        if (hi - lo == 1) {
            node.leftOrLight = items[lo].idx; node.rightOrLeaf = 0xFFFFFFFFu;
        } else {
            V3 ext = bmax - bmin;
            int axis = (ext.x > ext.y && ext.x > ext.z) ? 0 : (ext.y > ext.z ? 1 : 2);
            size_t mid = lo + (hi - lo) / 2;
            auto key = [axis](const Item& it) { V3 c = (it.lo + it.hi) * 0.5f; return axis == 0 ? c.x : axis == 1 ? c.y : c.z; };
            std::nth_element(items.begin() + lo, items.begin() + mid, items.begin() + hi,
                              [&](const Item& a, const Item& b) { return key(a) < key(b); });
            uint32_t l = build(lo, mid);
            uint32_t r = build(mid, hi);
            node.leftOrLight = l; node.rightOrLeaf = r;
        }
        nodes[ni] = node;
        return ni;
    };
    build(0, n);
}

struct CustomShader {
    std::string id, path;            
    int  stage = 1;                  
    bool enabled = true;             
    uint32_t runOnce = 0;            
    bool customGroups = false; uint32_t groups[3] = {1, 1, 1};
    float pc[16] = {};               
    bool recompile = true;           
};

enum class UiElementType { Panel, Text, GpuStats };
struct UiElement {
    std::string name;
    UiElementType type = UiElementType::Panel;
    float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;
    V3 color{1.0f, 1.0f, 1.0f};
    float alpha = 1.0f;
    std::string text;
    bool visible = true;
};

constexpr uint32_t MAX_UI_ELEMENTS = 64;
constexpr uint32_t MAX_UI_TEXT_CHARS = 64;

// Unlit text placed in the world. Drawn in composite.comp, so it is not lit,
// not shadowed, and does not cast light.
struct TextDef {
    std::string name, text;
    V3 pos{0, 0, 0}, rot{0, 0, 0}, color{1, 1, 1};
    float size = 0.5f;          // line height in world units
    float emission = 1.0f;      // 1 = exact colour, above 1 = hotter, below 1 = dimmer
    float alpha = 1.0f;
    bool billboard = false;     // always faces the camera
    bool onTop = false;         // ignores depth
    bool visible = true;
};
constexpr uint32_t MAX_WORLD_TEXTS = 64;
constexpr uint32_t MAX_WORLD_TEXT_CHARS = 64;


struct World {
    std::vector<Mesh> meshes;
    std::map<std::string, int> meshIndex, modelByKey;
    std::map<std::string, std::string> modelAnimationClips;
    std::vector<Object> objects;
    std::vector<LightDef> lights;
    std::vector<SoundDef> sounds;
    std::vector<CustomShader> shaders;
    std::vector<UiElement> ui;
    std::vector<TextDef> texts;
    std::map<std::string, Material> materials;
    std::map<std::string, int> texIds, texByPath;     
    int texCount = 0;
    std::vector<TexUpload> pendingTex;                
    std::map<std::string, float> vars;
    std::vector<std::string> assetDirs;               
    std::mt19937 rng{12345};
    uint32_t spawnCounter = 0;
    bool dirty = true;                                
    float gpuFrameMs = 0.0f;
    bool cullingEnabled = true;
    bool areaLights = true;                           
    int giMode = 1;                                   
    int giRate = 2;                                   
    uint32_t giOffscreenRate = 8;                     
    float cacheCellSize = 0.7f;                       
    float denoise = 1.0f;                             
    float ssrBlur = 2.0f;                            
    float ssrOpacity = 1.0f;                         
    float ssrEdgeFade = 0.10f;                       
    float ssrTemporal = 0.90f;                       
    float ssrRt = 1.0f;                              
    float motionBlur = 0.0f;
    bool fogEnabled = false;
    float fogDensity = 0.04f, fogAnisotropy = 0.45f, fogHeightFalloff = 0.15f, fogBaseHeight = 0.0f;
    float fogDistance = 40.0f, fogTemporal = 0.90f, fogAmbient = 0.15f, fogIntensity = 1.0f;
    int fogSteps = 12;
    V3 fogColor{0.90f, 0.92f, 0.95f};
    int dlssMode = 0;                                 
    V3 skyZenith{0.10f, 0.18f, 0.35f};                
    V3 skyHorizon{0.55f, 0.62f, 0.72f};               
    float skyIntensity = 0.5f;                        
    bool camCollide = false;                          
    bool camLocked = false;                           
    float camRadius = 0.3f;                           
    bool playerController = false;
    bool playerGravity = true;
    bool playerGrounded = false;
    float playerRadius = 0.3f, playerHeight = 1.8f, playerEyeHeight = 1.62f;
    float playerSpeed = 4.5f, playerJumpSpeed = 5.2f, playerVelocityY = 0.0f;
    V3 playerFeet{0, 0, 0};
    std::map<int, std::pair<V3, V3>> boundsCache;     

    
    float time = 0, dt = 0; uint32_t frame = 0;
    V3 camPos{0, 2.5f, 8.5f}; float camYaw = 0, camPitch = 0;   
    bool camChanged = false;
    PhysicsWorld physics;
    AudioSystem audio;

    World() {
        for (Mesh m : {makeCube(), makeQuad(), makeSphere()}) { meshIndex[m.name] = (int)meshes.size(); meshes.push_back(m); }
    }
    void clearScene() {                               
        objects.clear(); lights.clear(); shaders.clear(); ui.clear(); texts.clear(); materials.clear(); vars.clear(); texIds.clear(); spawnCounter = 0; dirty = true; gpuFrameMs = 0.0f;
        modelAnimationClips.clear();
        audio.stopAll();
        audio.unloadAll();
        sounds.clear();
        physics.clear();
        areaLights = true; cullingEnabled = true; giMode = 1; giRate = 1; giOffscreenRate = 8; cacheCellSize = 0.3f;
        denoise = 1.0f; ssrBlur = 2.0f; ssrOpacity = 1.0f; ssrEdgeFade = 0.10f; ssrTemporal = 0.90f; ssrRt = 1.0f; motionBlur = 0.0f; dlssMode = 0; camCollide = false; camLocked = false; camRadius = 0.3f;
        playerController = false; playerGravity = true; playerGrounded = false; playerVelocityY = 0.0f;
        playerRadius = 0.3f; playerHeight = 1.8f; playerEyeHeight = 1.62f;
        playerSpeed = 4.5f; playerJumpSpeed = 5.2f;
        fogEnabled = false; fogDensity = 0.04f; fogAnisotropy = 0.45f; fogHeightFalloff = 0.15f; fogBaseHeight = 0.0f;
        fogDistance = 40.0f; fogTemporal = 0.90f; fogAmbient = 0.15f; fogIntensity = 1.0f; fogSteps = 12;
        fogColor = {0.90f, 0.92f, 0.95f};
        skyZenith  = {0.10f, 0.18f, 0.35f};
        skyHorizon = {0.55f, 0.62f, 0.72f};
        skyIntensity = 0.5f;
        rng.seed(12345);
    }

    const std::pair<V3, V3>& meshBounds(int idx) {
        auto it = boundsCache.find(idx);
        if (it != boundsCache.end()) return it->second;
        V3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
        for (const MTri& t : meshes[idx].tris)
            for (const V3& v : t.p) {
                lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
                hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
            }
        if (lo.x > hi.x) { lo = {0, 0, 0}; hi = {0, 0, 0}; }
        return boundsCache[idx] = {lo, hi};
    }
    
    OBB colliderOf(const Object& o) {
        const auto& bb = meshBounds(o.mesh);
        V3 centre{(bb.first.x + bb.second.x) * 0.5f * o.size.x, (bb.first.y + bb.second.y) * 0.5f * o.size.y,
                  (bb.first.z + bb.second.z) * 0.5f * o.size.z};
        OBB b;
        b.c = rotateEuler(centre, o.rot) + o.pos;
        b.ax[0] = rotateEuler({1, 0, 0}, o.rot); b.ax[1] = rotateEuler({0, 1, 0}, o.rot); b.ax[2] = rotateEuler({0, 0, 1}, o.rot);
        b.h[0] = 0.5f * (bb.second.x - bb.first.x) * std::fabs(o.size.x);
        b.h[1] = 0.5f * (bb.second.y - bb.first.y) * std::fabs(o.size.y);
        b.h[2] = 0.5f * (bb.second.z - bb.first.z) * std::fabs(o.size.z);
        return b;
    }
    V3 resolveSphere(const std::vector<OBB>& boxes, V3 oldPos, V3 p, float r) {
        for (int iter = 0; iter < 4; ++iter) {
            bool moved = false;
            for (const OBB& b : boxes) {
                V3 d = p - b.c, od = oldPos - b.c;
                float l[3], ol[3], cl[3];
                for (int i = 0; i < 3; ++i) { l[i] = dot(d, b.ax[i]); ol[i] = dot(od, b.ax[i]); cl[i] = std::clamp(l[i], -b.h[i], b.h[i]); }
                V3 closest = b.ax[0] * cl[0] + b.ax[1] * cl[1] + b.ax[2] * cl[2];
                V3 delta = d - closest;                       
                float dist = length(delta);
                if (dist >= r) continue;
                if (dist > 1e-5f) {
                    if (dot(delta, oldPos - p) < 0.0f) delta = delta * -1.0f; 
                    p = p + delta * ((r - dist) / dist);
                }
                else {                                        
                    int best = 0; float bestPen = 1e30f;
                    for (int i = 0; i < 3; ++i) { float pen = b.h[i] + r - std::fabs(l[i]); if (pen < bestPen) { bestPen = pen; best = i; } }
                    float side = ol[best] < 0 ? -1.0f : 1.0f;
                    p = p + b.ax[best] * (side * (b.h[best] + r) - l[best]);
                }
                moved = true;
            }
            if (!moved) break;
        }
        return p;
    }
    
    V3 resolvePlayer(const std::vector<OBB>& boxes, V3 oldFeet, V3 feet) {
        const float offsets[3] = {playerRadius, playerHeight * 0.5f, playerHeight - playerRadius};
        for (int iter = 0; iter < 4; ++iter) {
            V3 before = feet;
            for (float offset : offsets) {
                V3 oldCenter = oldFeet + V3{0, offset, 0};
                V3 center = feet + V3{0, offset, 0};
                feet = feet + (resolveSphere(boxes, oldCenter, center, playerRadius) - center);
            }
            if (length(feet - before) < 1e-5f) break;
        }
        return feet;
    }
    
    
    V3 moveCamera(V3 from, V3 to) {
        if (!camCollide) return to;
        std::vector<OBB> boxes;
        for (const Object& o : objects) if (o.collide) boxes.push_back(colliderOf(o));
        if (boxes.empty()) return to;
        V3 d = to - from;
        int steps = std::min(64, std::max(1, (int)std::ceil(length(d) / (camRadius * 0.5f))));
        V3 p = from;
        for (int i = 1; i <= steps; ++i) {
            V3 next = from + d * (float(i) / float(steps));
            p = resolveSphere(boxes, p, next, camRadius);
        }
        return p;
    }
    void capturePreviousTransforms() {
        for (Object& object : objects) {
            object.previousPos = object.pos;
            object.previousRot = object.rot;
            object.previousSize = object.size;
            object.previousAnimationTime = object.animationTime;
            object.previousAnimationClip = object.animationClip;
            if (object.previousAnimationClip.empty() && !object.modelId.empty()) {
                const auto modelClip = modelAnimationClips.find(object.modelId);
                if (modelClip != modelAnimationClips.end())
                    object.previousAnimationClip = modelClip->second;
            }
            if (object.previousAnimationClip.empty() &&
                object.mesh >= 0 &&
                object.mesh < static_cast<int>(meshes.size())) {
                const FBXModelData& fbx = meshes[static_cast<size_t>(object.mesh)].fbx;
                if (fbx.activeAnimation >= 0 &&
                    static_cast<size_t>(fbx.activeAnimation) < fbx.animations.size())
                    object.previousAnimationClip =
                        fbx.animations[static_cast<size_t>(fbx.activeAnimation)].name;
            }
            object.previousTransformValid = true;
        }
    }
    void updatePhysics(float dt) {
        std::vector<PhysicsBodyDesc> bodies;
        bodies.reserve(objects.size());
        for (const Object& object : objects) {
            if (!object.physicsEnabled) continue;
            PhysicsBodyDesc body;
            body.name = object.name;
            body.position[0] = object.pos.x; body.position[1] = object.pos.y; body.position[2] = object.pos.z;
            body.rotation[0] = object.rot.x; body.rotation[1] = object.rot.y; body.rotation[2] = object.rot.z;
            body.size[0] = object.size.x; body.size[1] = object.size.y; body.size[2] = object.size.z;
            body.mass = object.mass;
            body.friction = object.friction;
            body.restitution = object.restitution;
            body.dynamic = object.physicsDynamic;
            body.grabable = object.grabable;
            bodies.push_back(std::move(body));
        }
        std::vector<PhysicsTransform> transforms;
        physics.update(bodies, dt, transforms);
        for (const PhysicsTransform& transform : transforms) {
            for (Object& object : objects) {
                if (object.name != transform.name) continue;
                const bool changed =
                    std::fabs(object.pos.x - transform.position[0]) > 1.0e-4f ||
                    std::fabs(object.pos.y - transform.position[1]) > 1.0e-4f ||
                    std::fabs(object.pos.z - transform.position[2]) > 1.0e-4f ||
                    std::fabs(object.rot.x - transform.rotation[0]) > 1.0e-3f ||
                    std::fabs(object.rot.y - transform.rotation[1]) > 1.0e-3f ||
                    std::fabs(object.rot.z - transform.rotation[2]) > 1.0e-3f;
                if (changed) {
                    object.pos = {transform.position[0], transform.position[1], transform.position[2]};
                    object.rot = {transform.rotation[0], transform.rotation[1], transform.rotation[2]};
                    dirty = true;
                }
                break;
            }
        }
    }
    void updateAnimations(float dt) {
        if (!(dt > 0.0f)) return;
        bool changed = false;
        for (Object& object : objects) {
            if (object.mesh < 0 || object.mesh >= static_cast<int>(meshes.size())) continue;
            const Mesh& mesh = meshes[static_cast<size_t>(object.mesh)];
            if (!mesh.hasFBX) continue;
            std::string selectedClip = object.animationClip;
            if (selectedClip.empty() && !object.modelId.empty()) {
                const auto modelClip = modelAnimationClips.find(object.modelId);
                if (modelClip != modelAnimationClips.end())
                    selectedClip = modelClip->second;
            }
            const int animationIndex = selectedAnimationIndex(mesh.fbx, selectedClip);
            if (animationIndex < 0 ||
                static_cast<size_t>(animationIndex) >= mesh.fbx.animations.size()) continue;
            const FBXAnimation& animation = mesh.fbx.animations[static_cast<size_t>(animationIndex)];
            if (!(animation.durationTicks > 0.0) || !(animation.ticksPerSecond > 0.0)) continue;
            const double duration = animation.durationTicks / animation.ticksPerSecond;
            object.animationTime = std::fmod(object.animationTime + dt, duration);
            changed = true;
        }
        if (changed) dirty = true;
    }
    void enablePlayerController() {
        playerController = true;
        playerGrounded = false;
        playerVelocityY = 0.0f;
        playerFeet = camPos - V3{0, playerEyeHeight, 0};
        camCollide = true;
    }
    void updatePlayer(float dt, bool forward, bool backward, bool left, bool right,
                      bool jump, bool fast, bool up, bool down, float yawRadians, float pitchRadians) {
        if (!playerController || camLocked) return;
        dt = std::clamp(dt, 0.0f, 0.1f);
        float cp = playerGravity ? 1.0f : std::cos(pitchRadians);
        V3 fwd{std::sin(yawRadians) * cp, playerGravity ? 0.0f : std::sin(pitchRadians),
               -std::cos(yawRadians) * cp};
        V3 side{std::cos(yawRadians), 0, std::sin(yawRadians)};
        V3 wish{0, 0, 0};
        if (forward) wish = wish + fwd;
        if (backward) wish = wish - fwd;
        if (right) wish = wish + side;
        if (left) wish = wish - side;
        float wishLength = length(wish);
        if (wishLength > 0) wish = wish * (1.0f / wishLength);
        float speed = playerSpeed * (fast ? 1.8f : 1.0f);
        V3 target = playerFeet + wish * (speed * dt);
        if (playerGravity) {
            if (jump && playerGrounded) {
                playerVelocityY = playerJumpSpeed;
                playerGrounded = false;
            }
            playerVelocityY -= 18.0f * dt;
            target.y += playerVelocityY * dt;
        } else {
            playerVelocityY = 0.0f;
            playerGrounded = false;
            target.y += (float(up) - float(down)) * speed * dt;
        }

        std::vector<OBB> boxes;
        for (const Object& o : objects) if (o.collide) boxes.push_back(colliderOf(o));
        int steps = std::min(64, std::max(1, (int)std::ceil(length(target - playerFeet) / (playerRadius * 0.5f))));
        V3 feet = playerFeet;
        bool hitGround = false;
        for (int i = 1; i <= steps; ++i) {
            V3 next = playerFeet + (target - playerFeet) * (float(i) / float(steps));
            V3 resolved = resolvePlayer(boxes, feet, next);
            if (playerVelocityY < 0 && resolved.y > next.y + 1e-4f) hitGround = true;
            feet = resolved;
        }
        playerFeet = feet;
        if (hitGround) playerVelocityY = 0.0f;
        playerGrounded = hitGround;
        camPos = playerFeet + V3{0, playerEyeHeight, 0};
    }
    std::string resolve(const std::string& p) const {
        namespace fs = std::filesystem;
        if (fs::exists(p)) return p;
        for (const auto& d : assetDirs) {
            fs::path a = fs::path(d) / p;
            if (fs::exists(a)) return a.string();
            fs::path b = fs::path(d) / fs::path(p).filename();
            if (fs::exists(b)) return b.string();
        }
        return p;
    }
};


struct Scene {
    std::vector<GpuTri> tris;
    std::vector<float> verts;                         
    std::vector<GpuLight> lights;
    bool truncated = false;
    
    std::vector<uint32_t> cacheOffsets;
    uint32_t cacheTexels = 0;
    uint64_t layoutHash = 1469598103934665603ull;
    float cellSize = 0.3f;
    bool dummy = false;
    bool proxyMode = false;   
    V3 bmin{1e30f, 1e30f, 1e30f}, bmax{-1e30f, -1e30f, -1e30f};

    void addTri(V3 a, V3 b, V3 c, V3 previousA, V3 previousB, V3 previousC,
                V3 albedo, V3 emission, const float uv[3][2], int layer, float footprint,
                uint32_t wrapMode = 0u, uint32_t filterMode = 0u, int normalLayer = -1,
                float metallic = 0.0f, float smoothness = 0.5f, float reflectivity = 0.0f, bool ssr = false,
                float ssrBlur = -1.0f, uint32_t objectId = 0xFFFFFFFFu) {
        if (tris.size() >= MAX_TRIS) { truncated = true; return; }
        GpuTri t{};
        auto set4 = [](float* d, V3 v) { d[0] = v.x; d[1] = v.y; d[2] = v.z; d[3] = 0; };
        set4(t.p0, a); set4(t.p1, b); set4(t.p2, c); set4(t.albedo, albedo); set4(t.emission, emission);
        set4(t.previousP0, previousA); set4(t.previousP1, previousB);
        set4(t.previousP2, previousC);
        t.emission[3] = ssrBlur; // Emission alpha is unused by shaders.
        t.uv01[0] = uv[0][0]; t.uv01[1] = uv[0][1]; t.uv01[2] = uv[1][0]; t.uv01[3] = uv[1][1];
        t.uv2m[0] = uv[2][0]; t.uv2m[1] = uv[2][1]; t.uv2m[2] = float(layer); t.uv2m[3] = footprint;
        t.material[0] = float(normalLayer); t.material[1] = metallic; t.material[2] = smoothness;
        t.material[3] = ssr ? -std::max(reflectivity, 0.001f) : reflectivity;
        t.objectId = objectId;
        
        {
            V3 e0 = b - a, e1 = c - b, e2 = a - c;
            float longest = std::max({length(e0), length(e1), length(e2)});
            float area2 = length(cross(b - a, c - a)) * 0.5f;
            uint32_t k = 0, n = 0;
            if (!proxyMode && albedo.x + albedo.y + albedo.z > 1e-4f && area2 > 1e-8f) {
                k = (uint32_t)std::min(32.0f, std::max(1.0f, std::ceil(longest / std::max(cellSize, 0.02f))));
                n = k * (k + 1) / 2;
                if (cacheTexels + n > CACHE_MAX_TEXELS) { k = 1; n = 1; }          
                if (cacheTexels + n > CACHE_MAX_TEXELS) { k = 0; n = 0; }          
            }
            t.cache[0] = cacheTexels; t.cache[1] = k;
            t.cache[2] = wrapMode; t.cache[3] = filterMode;
            cacheOffsets.push_back(cacheTexels);
            cacheTexels += n;
            layoutHash = (layoutHash ^ k) * 1099511628211ull;
            layoutHash = (layoutHash ^ wrapMode) * 1099511628211ull;
            layoutHash = (layoutHash ^ filterMode) * 1099511628211ull;
            auto hashFloat = [&](float value) {
                uint32_t bits;
                std::memcpy(&bits, &value, sizeof(bits));
                layoutHash = (layoutHash ^ bits) * 1099511628211ull;
            };
            layoutHash = (layoutHash ^ static_cast<uint32_t>(layer)) * 1099511628211ull;
            layoutHash = (layoutHash ^ static_cast<uint32_t>(normalLayer)) * 1099511628211ull;
            hashFloat(albedo.x); hashFloat(albedo.y); hashFloat(albedo.z);
            hashFloat(metallic); hashFloat(smoothness); hashFloat(reflectivity); hashFloat(ssrBlur);
            layoutHash = (layoutHash ^ static_cast<uint64_t>(ssr)) * 1099511628211ull;
            if (!dummy)
                for (V3 v : {a, b, c}) {
                    bmin = {std::min(bmin.x, v.x), std::min(bmin.y, v.y), std::min(bmin.z, v.z)};
                    bmax = {std::max(bmax.x, v.x), std::max(bmax.y, v.y), std::max(bmax.z, v.z)};
                }
        }
        bool emissive = emission.x > 0 || emission.y > 0 || emission.z > 0;
        if (emissive && lights.size() < MAX_LIGHTS) {
            V3    cr       = cross(b - a, c - a);
            float area     = 0.5f * length(cr);
            V3    centroid = (a + b + c) * (1.0f / 3.0f);
            float r2       = std::max({length(a - centroid), length(b - centroid), length(c - centroid)});
            GpuLight L{};
            setF3(L.pos, centroid);
            L.radius = std::max(r2, 1e-3f);            
            setF3(L.dir, normalize(cr));
            L.type = LIGHT_TRI; setF3(L.color, emission); L.range = 1e9f;
            L.tri = (uint32_t)tris.size(); L.power = lum(emission) * area;
            if (L.power > 0) lights.push_back(L);
        }
        tris.push_back(t);
        for (V3 v : {a, b, c}) { verts.push_back(v.x); verts.push_back(v.y); verts.push_back(v.z); }
    }
};

inline float objectCullRadius(const World& w, const Object& o) {
    if (o.mesh < 0 || o.mesh >= static_cast<int>(w.meshes.size())) return length(o.size);
    const Mesh& m = w.meshes[o.mesh];
    float radius = 0.0f;
    for (const MTri& tri : m.tris) {
        for (const V3& p : tri.p) {
            radius = std::max(radius, std::sqrt(
                (p.x * o.size.x) * (p.x * o.size.x) +
                (p.y * o.size.y) * (p.y * o.size.y) +
                (p.z * o.size.z) * (p.z * o.size.z)));
        }
    }
    return radius > 1e-5f ? radius : length(o.size);
}

inline bool objectInFrustum(const World& w, const Object& o,
                            V3 cameraPos, V3 cameraFwd, V3 cameraRight, V3 cameraUp,
                            float tanHalfFov, float aspect,
                            float nearZ = 0.01f, float farZ = 100000.0f) {
    const V3 delta = o.pos - cameraPos;
    const float radius = objectCullRadius(w, o);
    const float forward = dot(delta, cameraFwd);
    if (forward + radius < nearZ) return false;
    if (forward - radius > farZ) return false;

    const float halfVertical = tanHalfFov * std::max(forward, nearZ);
    const float halfHorizontal = halfVertical * aspect;
    if (std::fabs(dot(delta, cameraRight)) - radius > halfHorizontal) return false;
    if (std::fabs(dot(delta, cameraUp)) - radius > halfVertical) return false;
    return true;
}

inline uint64_t frustumVisibleHash(const World& w,
                                   V3 cameraPos, V3 cameraFwd, V3 cameraRight, V3 cameraUp,
                                   float tanHalfFov, float aspect,
                                   float nearZ = 0.01f, float farZ = 100000.0f) {
    uint64_t hash = 1469598103934665603ull;
    for (size_t i = 0; i < w.objects.size(); ++i) {
        const Object& o = w.objects[i];
        if (o.collisionOnly) continue;
        if (!objectInFrustum(w, o, cameraPos, cameraFwd, cameraRight, cameraUp,
                             tanHalfFov, aspect, nearZ, farZ)) continue;
        hash ^= static_cast<uint64_t>(i) + 1;
        hash *= 1099511628211ull;
    }
    return hash;
}

inline void buildScene(const World& w, Scene& s,
                       bool frustumCull = false,
                       V3 cameraPos = {0, 0, 0},
                       V3 cameraFwd = {0, 0, -1},
                       V3 cameraRight = {1, 0, 0},
                       V3 cameraUp = {0, 1, 0},
                       float tanHalfFov = 1.0f, float aspect = 1.7777778f,
                       float nearZ = 0.01f, float farZ = 100000.0f) {
    for (size_t objectIndex = 0; objectIndex < w.objects.size(); ++objectIndex) {
        const Object& o = w.objects[objectIndex];
        if (frustumCull && !objectInFrustum(w, o, cameraPos, cameraFwd, cameraRight, cameraUp,
                                             tanHalfFov, aspect, nearZ, farZ)) continue;
        const V3 previousPos = o.previousTransformValid ? o.previousPos : o.pos;
        const V3 previousRot = o.previousTransformValid ? o.previousRot : o.rot;
        const V3 previousSize = o.previousTransformValid ? o.previousSize : o.size;
        const double previousAnimationTime = o.previousTransformValid
            ? o.previousAnimationTime : o.animationTime;
        const std::string previousAnimationClip = o.previousTransformValid
            ? o.previousAnimationClip : o.animationClip;
        if (o.collisionOnly) continue;
        const Mesh& m = w.meshes[o.mesh];
        const Material* material = nullptr;
        if (!o.material.empty()) {
            auto it = w.materials.find(o.material);
            if (it != w.materials.end()) material = &it->second;
        }
        bool emissive = o.emit.x > 0 || o.emit.y > 0 || o.emit.z > 0;
        bool emitOn = emissive && w.areaLights;        
        V3 albedo = emissive ? V3{0, 0, 0} : o.color;
        int layer = o.tex;
        int normalLayer = -1;
        float metallic = 0.0f, smoothness = 0.5f, reflectivity = 0.0f, ssrBlur = -1.0f;
        bool ssr = false;
        if (material) {
            albedo = {albedo.x * material->color.x, albedo.y * material->color.y, albedo.z * material->color.z};
            if (material->tex >= 0) layer = material->tex;
            normalLayer = material->normal;
            metallic = material->metallic;
            smoothness = material->smoothness;
            reflectivity = material->reflectivity;
            ssrBlur = material->ssrBlur;
            ssr = material->ssr;
        }
        if (emissive) layer = -1;
        auto appendTriangle = [&](const V3 sourcePositions[3],
                                  const V3 previousSourcePositions[3],
                                  const float sourceUV[3][2],
                                  unsigned int materialIndex) {
            V3 q[3], previousQ[3];
            float uv[3][2];
            for (int i = 0; i < 3; ++i) {
                V3 sp{sourcePositions[i].x * o.size.x, sourcePositions[i].y * o.size.y,
                      sourcePositions[i].z * o.size.z};
                q[i] = rotateEuler(sp, o.rot) + o.pos;
                V3 previousSp{
                    previousSourcePositions[i].x * previousSize.x,
                    previousSourcePositions[i].y * previousSize.y,
                    previousSourcePositions[i].z * previousSize.z};
                previousQ[i] = rotateEuler(previousSp, previousRot) + previousPos;
                const float uvScale = o.uvscale * (material ? material->tiling : 1.0f);
                uv[i][0] = sourceUV[i][0] * uvScale;
                uv[i][1] = sourceUV[i][1] * uvScale;
            }
            float worldArea = 0.5f * length(cross(q[1] - q[0], q[2] - q[0]));
            float uvArea = 0.5f * std::fabs((uv[1][0] - uv[0][0]) * (uv[2][1] - uv[0][1]) - (uv[2][0] - uv[0][0]) * (uv[1][1] - uv[0][1]));
            float footprint = worldArea > 1e-12f ? std::sqrt(uvArea / worldArea) : 0.0f;

            V3 triangleAlbedo = albedo;
            int triangleLayer = layer;
            if (m.hasFBX && materialIndex < m.fbx.materials.size()) {
                const FBXMaterial& fbxMaterial = m.fbx.materials[materialIndex];
                triangleAlbedo = {triangleAlbedo.x * fbxMaterial.diffuseColor.x,
                                  triangleAlbedo.y * fbxMaterial.diffuseColor.y,
                                  triangleAlbedo.z * fbxMaterial.diffuseColor.z};
                if (o.tex < 0 && (!material || material->tex < 0) &&
                    materialIndex < o.materialTexIds.size() &&
                    o.materialTexIds[materialIndex] >= 0) {
                    triangleLayer = o.materialTexIds[materialIndex];
                } else if (o.tex < 0 && (!material || material->tex < 0) &&
                           fbxMaterial.textureLayer >= 0) {
                    triangleLayer = fbxMaterial.textureLayer;
                }
            }
            s.addTri(q[0], q[1], q[2], previousQ[0], previousQ[1], previousQ[2],
                     triangleAlbedo, emitOn ? o.emit : V3{0, 0, 0}, uv,
                     triangleLayer, footprint,
                     o.texClamp ? 1u : 0u, o.texNearest ? 1u : 0u, normalLayer,
                     metallic, smoothness, reflectivity, ssr, ssrBlur,
                     static_cast<uint32_t>(objectIndex));
        };
        if (m.hasFBX) {
            std::vector<FBXTrianglePose> pose;
            std::vector<FBXTrianglePose> previousPose;
            std::string selectedClip = o.animationClip;
            if (selectedClip.empty() && !o.modelId.empty()) {
                const auto modelClip = w.modelAnimationClips.find(o.modelId);
                if (modelClip != w.modelAnimationClips.end())
                    selectedClip = modelClip->second;
            }
            const int animationIndex = selectedAnimationIndex(m.fbx, selectedClip);
            std::string previousSelectedClip = previousAnimationClip;
            if (previousSelectedClip.empty() && !o.modelId.empty()) {
                const auto modelClip = w.modelAnimationClips.find(o.modelId);
                if (modelClip != w.modelAnimationClips.end())
                    previousSelectedClip = modelClip->second;
            }
            const int previousAnimationIndex =
                selectedAnimationIndex(m.fbx, previousSelectedClip);
            if (evaluateFBXAnimation(m.fbx, o.animationTime, pose, false,
                                     animationIndex)) {
                evaluateFBXAnimation(m.fbx, previousAnimationTime, previousPose,
                                     false, previousAnimationIndex);
                if (previousPose.size() != pose.size()) previousPose = pose;
                for (size_t triangleIndex = 0; triangleIndex < pose.size(); ++triangleIndex) {
                    const FBXTrianglePose& triangle = pose[triangleIndex];
                    const FBXTrianglePose& previousTriangle = previousPose[triangleIndex];
                    V3 positions[3];
                    V3 previousPositions[3];
                    for (int i = 0; i < 3; ++i)
                        positions[i] = {triangle.positions[i].x, triangle.positions[i].y,
                                        triangle.positions[i].z};
                    for (int i = 0; i < 3; ++i)
                        previousPositions[i] = {
                            previousTriangle.positions[i].x,
                            previousTriangle.positions[i].y,
                            previousTriangle.positions[i].z};
                    appendTriangle(positions, previousPositions, triangle.uv,
                                   triangle.materialIndex);
                }
            }
        } else {
            for (const MTri& triangle : m.tris)
                appendTriangle(triangle.p, triangle.p, triangle.uv, 0);
        }
    }
    for (const LightDef& d : w.lights) {
        if (s.lights.size() >= MAX_LIGHTS) { s.truncated = true; break; }
        GpuLight L{};
        setF3(L.pos, d.pos); L.radius = std::max(d.radius, 0.001f); setF3(L.dir, normalize(d.dir));
        L.type = d.type; L.range = std::max(d.range, 0.01f);
        V3 lightColor = d.color * std::max(d.intensity, 0.0f);
        setF3(L.color, lightColor);
        L.power = lum(lightColor);
        L.strictAttenuation = d.strictAttenuation ? 1u : 0u;
        if (d.type == LIGHT_SPOT) { L.cosOuter = std::cos(d.outer * kPi / 180); L.cosInner = std::cos(d.inner * kPi / 180); }
        if (d.type == LIGHT_DIR)  { L.cosOuter = std::cos(d.outer * kPi / 180); L.range = 1e9f; }
        if (L.power > 0) s.lights.push_back(L);
    }
    if (s.tris.empty()) {                             
        const float uv[3][2] = {{0, 0}, {0, 0}, {0, 0}};
        s.dummy = true;
        s.addTri({0, -1000, 0}, {0, -1000, 0}, {0, -1000, 0},
                 {0, -1000, 0}, {0, -1000, 0}, {0, -1000, 0},
                 {0, 0, 0}, {0, 0, 0}, uv, -1, 0);
        s.dummy = false;
    }
    if (s.bmin.x > s.bmax.x) { s.bmin = {-1, -1, -1}; s.bmax = {1, 1, 1}; }   
}


inline int keyFromName(std::string n) {
    for (auto& c : n) c = (char)std::toupper((unsigned char)c);
    if (n.size() == 1 && n[0] >= 'A' && n[0] <= 'Z') return GLFW_KEY_A + (n[0] - 'A');
    if (n.size() == 1 && n[0] >= '0' && n[0] <= '9') return GLFW_KEY_0 + (n[0] - '0');
    if (n == "SPACE") return GLFW_KEY_SPACE;
    if (n == "ENTER") return GLFW_KEY_ENTER;
    if (n == "TAB") return GLFW_KEY_TAB;
    if (n == "LEFT") return GLFW_KEY_LEFT;
    if (n == "RIGHT") return GLFW_KEY_RIGHT;
    if (n == "UP") return GLFW_KEY_UP;
    if (n == "DOWN") return GLFW_KEY_DOWN;
    if (n.size() >= 2 && n[0] == 'F') { int k = std::atoi(n.c_str() + 1); if (k >= 1 && k <= 12) return GLFW_KEY_F1 + (k - 1); }
    return -1;
}

class Script {
public:
    struct Line { int no; std::string text; };
    struct Event {
        enum Kind { Start, Key, Every, Frame, Collide, Change } kind = Start;
        int key = -1; float interval = 1.0f, acc = 0.0f;
        std::string a, b, target;
        std::set<std::pair<std::string, std::string>> active;   
        std::vector<Line> lines;
    };

    explicit Script(World& world) : w(world) {}

    bool loadFile(const std::string& path) {
        std::ifstream f(path);
        if (!f) { std::fprintf(stderr, "script: cannot open %s\n", path.c_str()); return false; }
        std::stringstream ss; ss << f.rdbuf();
        name = path;
        w.assetDirs.insert(w.assetDirs.begin(), std::filesystem::path(path).parent_path().string());
        loadText(ss.str(), path);
        return true;
    }

    void loadText(const std::string& text, const std::string& label) {
        name = label;
        events.clear();
        events.push_back(Event{});                    
        Event* cur = &events[0];
        bool inBlock = false;
        std::istringstream in(text);
        std::string raw;
        int no = 0;
        while (std::getline(in, raw)) {
            ++no;
            std::string line = stripComment(raw);
            auto tk = tokenize(line);
            if (tk.empty()) continue;
            if (tk[0] == "on") {
                if (inBlock) err(no, "'on' inside another block (missing 'end'?)");
                Event e;
                std::string kind = tk.size() > 1 ? tk[1] : "";
                if (kind == "start") e.kind = Event::Start;
                else if (kind == "frame") e.kind = Event::Frame;
                else if (kind == "collide" && tk.size() > 3) { e.kind = Event::Collide; e.a = tk[2]; e.b = tk[3]; }
                else if (kind == "every" && tk.size() > 2) { e.kind = Event::Every; e.interval = std::max(0.01f, (float)std::atof(tk[2].c_str())); }
                else if (kind == "key" && tk.size() > 2) {
                    e.kind = Event::Key; e.key = keyFromName(tk[2]);
                    if (e.key < 0) { err(no, "unknown key '" + tk[2] + "'"); continue; }
                } else if (kind == "change" && tk.size() > 2) {
                    e.kind = Event::Change; e.target = tk[2];
                } else { err(no, "bad event, expected: on start | on key K | on every S | on frame | on collide A B | on change OBJECT"); continue; }
                events.push_back(e);
                cur = &events.back();
                inBlock = true;
            } else if (tk[0] == "end" && inBlock) {
                inBlock = false;
                events.push_back(Event{});            
                cur = &events.back();
            } else {
                cur->lines.push_back({no, line});
            }
        }
    }

    void runStart() { for (auto& e : events) if (e.kind == Event::Start) run(e); }
    void fireKey(int key) { for (auto& e : events) if (e.kind == Event::Key && e.key == key) run(e); }
    void fireChange(const std::string& target) {
        for (auto& e : events)
            if (e.kind == Event::Change && e.target == target)
                run(e);
    }
    void update(float dt) {
        for (auto& e : events) {
            if (e.kind == Event::Every) {
                e.acc += dt;
                for (int g = 0; e.acc >= e.interval && g < 8; ++g) { e.acc -= e.interval; run(e); }
                if (e.acc > e.interval) e.acc = 0;
            } else if (e.kind == Event::Frame) run(e);
        }
        updateCollisions();
    }
    std::vector<int> keys() const {
        std::vector<int> k;
        for (auto& e : events) if (e.kind == Event::Key && std::find(k.begin(), k.end(), e.key) == k.end()) k.push_back(e.key);
        return k;
    }
    void execLine(const std::string& s) { auto tk = tokenize(s); if (!tk.empty()) command(tk, 0); }

    std::vector<Event> events;
    std::string name;

private:
    World& w;
    std::string subA, subB;                           

    static bool nameMatch(const std::string& pat, const std::string& n) {
        if (!pat.empty() && pat.back() == '*') return n.compare(0, pat.size() - 1, pat, 0, pat.size() - 1) == 0;
        return n == pat;
    }
    static void replaceAll(std::string& s, const std::string& from, const std::string& to) {
        for (size_t p = s.find(from); p != std::string::npos; p = s.find(from, p + to.size())) s.replace(p, from.size(), to);
    }

    
    void updateCollisions() {
        bool any = false;
        for (auto& e : events) if (e.kind == Event::Collide) { any = true; break; }
        if (!any) return;
        std::vector<OBB> boxes;
        std::vector<const Object*> objs;
        for (const Object& o : w.objects) if (o.collide) { boxes.push_back(w.colliderOf(o)); objs.push_back(&o); }
        struct Hit { size_t ev; std::string a, b; V3 at; };
        std::vector<Hit> fire;
        for (size_t ei = 0; ei < events.size(); ++ei) {
            Event& e = events[ei];
            if (e.kind != Event::Collide) continue;
            std::set<std::pair<std::string, std::string>> now;
            for (size_t i = 0; i < objs.size(); ++i) {
                if (!nameMatch(e.a, objs[i]->name)) continue;
                for (size_t j = 0; j < objs.size(); ++j) {
                    if (i == j || !nameMatch(e.b, objs[j]->name)) continue;
                    if (!obbOverlap(boxes[i], boxes[j])) continue;
                    auto key = std::make_pair(objs[i]->name, objs[j]->name);
                    now.insert(key);
                    if (!e.active.count(key)) fire.push_back({ei, key.first, key.second, (boxes[i].c + boxes[j].c) * 0.5f});
                }
            }
            e.active = std::move(now);
        }
        for (const Hit& h : fire) {                    
            w.vars["$hitx"] = h.at.x; w.vars["$hity"] = h.at.y; w.vars["$hitz"] = h.at.z;
            subA = h.a; subB = h.b;
            run(events[h.ev]);
            subA.clear(); subB.clear();
        }
    }

    
    static std::string stripComment(const std::string& s) {
        bool quoted = false;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '"' && (i == 0 || s[i - 1] != '\\')) quoted = !quoted;
            if (quoted) continue;
            bool boundary = i == 0 || std::isspace((unsigned char)s[i - 1]);
            if (boundary && (s[i] == '#' || (s[i] == '/' && i + 1 < s.size() && s[i + 1] == '/'))) return s.substr(0, i);
        }
        return s;
    }
    static std::vector<std::string> tokenize(const std::string& s) {
        std::vector<std::string> t;
        size_t i = 0;
        while (i < s.size()) {
            while (i < s.size() && std::isspace((unsigned char)s[i])) ++i;
            if (i >= s.size()) break;
            std::string x;
            if (s[i] == '"') {
                ++i;
                while (i < s.size()) {
                    if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == '"') { x.push_back('"'); i += 2; }
                    else if (s[i] == '"') { ++i; break; }
                    else x.push_back(s[i++]);
                }
            } else {
                while (i < s.size() && !std::isspace((unsigned char)s[i])) x.push_back(s[i++]);
            }
            t.push_back(std::move(x));
        }
        return t;
    }
    void err(int line, const std::string& m) const {
        std::fprintf(stderr, "script %s:%d: %s\n", name.c_str(), line, m.c_str());
    }

    float num(const std::string& t, int ln) {
        if (!t.empty() && t[0] == '$') {
            auto it = w.vars.find(t);
            if (it == w.vars.end()) { err(ln, "unknown variable " + t); return 0; }
            return it->second;
        }
        char* e = nullptr;
        float v = std::strtof(t.c_str(), &e);
        if (e == t.c_str() || *e != '\0') { err(ln, "bad number '" + t + "'"); return 0; }
        return v;
    }
    bool need(const std::vector<std::string>& t, size_t n, int ln, const char* usage) {
        if (t.size() < n) { err(ln, std::string("usage: ") + usage); return false; }
        return true;
    }
    V3 vec3(const std::vector<std::string>& t, size_t i, int ln) { return {num(t[i], ln), num(t[i + 1], ln), num(t[i + 2], ln)}; }

    void refreshBuiltins() {
        w.vars["$time"] = w.time; w.vars["$dt"] = w.dt; w.vars["$frame"] = float(w.frame);
        w.vars["$camx"] = w.camPos.x; w.vars["$camy"] = w.camPos.y; w.vars["$camz"] = w.camPos.z;
        w.vars["$camyaw"] = w.camYaw; w.vars["$campitch"] = w.camPitch;
        w.vars["$objects"] = float(w.objects.size()); w.vars["$lights"] = float(w.lights.size());
        w.vars["$sounds"] = float(w.sounds.size());
    }

    void run(const Event& e) {
        refreshBuiltins();
        int skip = 0;
        for (const Line& L : e.lines) {
            std::string text = L.text;
            if (!subA.empty()) { replaceAll(text, "@a", subA); replaceAll(text, "@b", subB); }
            auto t = tokenize(text);
            if (t.empty()) continue;
            if (skip > 0) { if (t[0] == "if") ++skip; else if (t[0] == "endif") --skip; continue; }
            if (t[0] == "endif") continue;
            if (t[0] == "if") {
                if (!need(t, 4, L.no, "if a <op> b")) { skip = 1; continue; }
                float a = num(t[1], L.no), b = num(t[3], L.no);
                const std::string& op = t[2];
                bool ok = op == "<" ? a < b : op == ">" ? a > b : op == "<=" ? a <= b : op == ">=" ? a >= b : op == "==" ? a == b : op == "!=" ? a != b : false;
                if (!ok) skip = 1;
                continue;
            }
            command(t, L.no);
            if (L.no > 0) refreshBuiltins();          
        }
    }

    static bool isOn(const std::string& s) { return s == "on" || s == "1" || s == "true" || s == "yes"; }

    Object* findObj(const std::string& n) { for (auto& o : w.objects) if (o.name == n) return &o; return nullptr; }
    LightDef* findLight(const std::string& n) { for (auto& l : w.lights) if (l.name == n) return &l; return nullptr; }
    SoundDef* findSound(const std::string& n) { for (auto& s : w.sounds) if (s.name == n) return &s; return nullptr; }

    TextDef* findText(const std::string& n) { for (auto& x : w.texts) if (x.name == n) return &x; return nullptr; }

    bool materialOption(Material& m, const std::vector<std::string>& t, size_t& i, int ln) {
        const std::string& key = t[i];
        if (key == "color" && i + 3 < t.size()) {
            m.color = vec3(t, i + 1, ln);
            i += 4;
        } else if ((key == "texture" || key == "normal") && i + 1 < t.size()) {
            int* layer = key == "texture" ? &m.tex : &m.normal;
            if (t[i + 1] == "none") *layer = -1;
            else {
                auto it = w.texIds.find(t[i + 1]);
                if (it == w.texIds.end()) { err(ln, "unknown texture '" + t[i + 1] + "'"); return false; }
                *layer = it->second;
            }
            i += 2;
        } else if (key == "ssr_blur" && i + 1 < t.size()) {
            m.ssrBlur = std::clamp(num(t[i + 1], ln), 0.0f, 64.0f);
            i += 2;
        } else if ((key == "metallic" || key == "smoothness" || key == "reflectivity") && i + 1 < t.size()) {
            float value = std::clamp(num(t[i + 1], ln), 0.0f, 1.0f);
            if (key == "metallic") m.metallic = value;
            else if (key == "smoothness") m.smoothness = value;
            else m.reflectivity = value;
            i += 2;
        } else if (key == "tiling" && i + 1 < t.size()) {
            m.tiling = num(t[i + 1], ln);
            i += 2;
        } else if (key == "ssr" && i + 1 < t.size()) {
            if (t[i + 1] == "on" || t[i + 1] == "off") m.ssr = t[i + 1] == "on";
            else { err(ln, "ssr must be on or off"); return false; }
            i += 2;
        } else {
            err(ln, "bad material option '" + key + "'");
            return false;
        }
        return true;
    }

    void destroy(const std::string& pat) {
        bool prefix = !pat.empty() && pat.back() == '*';
        std::string base = prefix ? pat.substr(0, pat.size() - 1) : pat;
        auto match = [&](const std::string& n) { return prefix ? n.compare(0, base.size(), base) == 0 : n == base; };
        auto a = std::remove_if(w.objects.begin(), w.objects.end(), [&](const Object& o) { return match(o.name); });
        auto b = std::remove_if(w.lights.begin(), w.lights.end(), [&](const LightDef& l) { return match(l.name); });
        auto c = std::remove_if(w.sounds.begin(), w.sounds.end(), [&](const SoundDef& s) {
            if (!match(s.name)) return false;
            w.audio.unload(s.name);
            return true;
        });
        if (a != w.objects.end() || b != w.lights.end() || c != w.sounds.end()) w.dirty = true;
        w.texts.erase(std::remove_if(w.texts.begin(), w.texts.end(), [&](const TextDef& x) { return match(x.name); }), w.texts.end());
        w.objects.erase(a, w.objects.end());
        w.lights.erase(b, w.lights.end());
        w.sounds.erase(c, w.sounds.end());
    }

    void command(const std::vector<std::string>& t, int ln) {
        const std::string& c = t[0];
        if (c == "ui") {
            if (!need(t, 3, ln, "ui panel|text|stats|show|hide|remove ...")) return;
            if (t[1] == "panel") {
                if (!need(t, 10, ln, "ui panel <id> x y width height r g b [alpha]")) return;
                if (t.size() > 11) { err(ln, "usage: ui panel <id> x y width height r g b [alpha]"); return; }
                UiElement element;
                element.name = t[2];
                element.type = UiElementType::Panel;
                element.x = num(t[3], ln);
                element.y = num(t[4], ln);
                element.width = num(t[5], ln);
                element.height = num(t[6], ln);
                element.color = {std::clamp(num(t[7], ln), 0.0f, 1.0f),
                                 std::clamp(num(t[8], ln), 0.0f, 1.0f),
                                 std::clamp(num(t[9], ln), 0.0f, 1.0f)};
                if (t.size() == 11) element.alpha = std::clamp(num(t[10], ln), 0.0f, 1.0f);
                if (!(element.width > 0.0f && element.height > 0.0f)) {
                    err(ln, "UI panel width and height must be positive");
                    return;
                }
                auto it = std::find_if(w.ui.begin(), w.ui.end(), [&](const UiElement& e) { return e.name == element.name; });
                if (it == w.ui.end()) {
                    if (w.ui.size() >= MAX_UI_ELEMENTS) { err(ln, "too many UI elements (max 64)"); return; }
                    w.ui.push_back(std::move(element));
                } else *it = std::move(element);
            } else if (t[1] == "text") {
                if (!need(t, 10, ln, "ui text <id> x y height r g b \"text\"")) return;
                UiElement element;
                element.name = t[2];
                element.type = UiElementType::Text;
                element.x = num(t[3], ln);
                element.y = num(t[4], ln);
                element.height = num(t[5], ln);
                element.color = {std::clamp(num(t[6], ln), 0.0f, 1.0f),
                                 std::clamp(num(t[7], ln), 0.0f, 1.0f),
                                 std::clamp(num(t[8], ln), 0.0f, 1.0f)};
                for (size_t i = 9; i < t.size(); ++i) {
                    if (!element.text.empty()) element.text.push_back(' ');
                    element.text += t[i];
                }
                if (!(element.height > 0.0f)) { err(ln, "UI text height must be positive"); return; }
                if (element.text.size() > MAX_UI_TEXT_CHARS) { err(ln, "UI text is limited to 64 characters"); return; }
                auto it = std::find_if(w.ui.begin(), w.ui.end(), [&](const UiElement& e) { return e.name == element.name; });
                if (it == w.ui.end()) {
                    if (w.ui.size() >= MAX_UI_ELEMENTS) { err(ln, "too many UI elements (max 64)"); return; }
                    w.ui.push_back(std::move(element));
                } else *it = std::move(element);
            } else if (t[1] == "stats") {
                if (!need(t, 9, ln, "ui stats <id> x y height r g b")) return;
                UiElement element;
                element.name = t[2];
                element.type = UiElementType::GpuStats;
                element.x = num(t[3], ln);
                element.y = num(t[4], ln);
                element.height = num(t[5], ln);
                element.color = {std::clamp(num(t[6], ln), 0.0f, 1.0f),
                                 std::clamp(num(t[7], ln), 0.0f, 1.0f),
                                 std::clamp(num(t[8], ln), 0.0f, 1.0f)};
                if (!(element.height > 0.0f)) { err(ln, "UI stats height must be positive"); return; }
                auto it = std::find_if(w.ui.begin(), w.ui.end(), [&](const UiElement& e) { return e.name == element.name; });
                if (it == w.ui.end()) {
                    if (w.ui.size() >= MAX_UI_ELEMENTS) { err(ln, "too many UI elements (max 64)"); return; }
                    w.ui.push_back(std::move(element));
                } else *it = std::move(element);
            } else if (t[1] == "show" || t[1] == "hide" || t[1] == "remove") {
                if (!need(t, 3, ln, "ui show|hide|remove <id>")) return;
                auto it = std::find_if(w.ui.begin(), w.ui.end(), [&](const UiElement& e) { return e.name == t[2]; });
                if (it == w.ui.end()) { err(ln, "no UI element named '" + t[2] + "'"); return; }
                if (t[1] == "remove") w.ui.erase(it);
                else it->visible = t[1] == "show";
            } else {
                err(ln, "usage: ui panel|text|stats|show|hide|remove ...");
            }
        } else if (c == "text") {
            const char* usage = "text <id> x y z size r g b \"text\" [rot x y z] [emit v] [alpha v] [billboard] [ontop]";
            if (!need(t, 10, ln, usage)) return;
            TextDef x;
            x.name = t[1];
            if (!x.name.empty() && x.name.back() == '#') x.name = x.name.substr(0, x.name.size() - 1) + std::to_string(++w.spawnCounter);
            x.pos = vec3(t, 2, ln);
            x.size = num(t[5], ln);
            x.color = vec3(t, 6, ln);
            x.text = t[9];
            for (size_t i = 10; i < t.size(); ++i) {
                if (t[i] == "rot" && i + 3 < t.size()) { x.rot = vec3(t, i + 1, ln); i += 3; }
                else if (t[i] == "emit" && i + 1 < t.size()) x.emission = std::max(0.0f, num(t[++i], ln));
                else if (t[i] == "alpha" && i + 1 < t.size()) x.alpha = std::clamp(num(t[++i], ln), 0.0f, 1.0f);
                else if (t[i] == "billboard") x.billboard = true;
                else if (t[i] == "ontop") x.onTop = true;
                else { err(ln, std::string("usage: ") + usage); return; }
            }
            if (!(x.size > 0.0f)) { err(ln, "text size must be positive"); return; }
            if (x.text.size() > MAX_WORLD_TEXT_CHARS) { err(ln, "text is limited to 64 characters"); return; }
            if (TextDef* old = findText(x.name)) *old = std::move(x);
            else if (w.texts.size() < MAX_WORLD_TEXTS) w.texts.push_back(std::move(x));
            else err(ln, "too many text objects (max 64)");
        } else if (c == "texture") {
            if (!need(t, 3, ln, "texture <id> <image>")) return;
            std::string path = w.resolve(t[2]);
            auto it = w.texByPath.find(path);
            int layer;
            if (it != w.texByPath.end()) layer = it->second;
            else {
                if (w.texCount >= MAX_TEX_LAYERS) { err(ln, "too many textures (max 64)"); return; }
                TexUpload up; up.layer = (uint32_t)w.texCount;
                if (!loadTextureData(path, up.data)) { err(ln, "cannot load image '" + t[2] + "'"); return; }
                layer = w.texCount++;
                w.texByPath[path] = layer;
                w.pendingTex.push_back(std::move(up));
            }
            w.texIds[t[1]] = layer;
        } else if (c == "material") {
            if (!need(t, 2, ln, "material <id> [color r g b] [texture id|none] [normal id|none] [metallic v] [smoothness v] [reflectivity v] [tiling v] [ssr on|off] [ssr_blur 0..64]")) return;
            Material& material = w.materials[t[1]];
            for (size_t i = 2; i < t.size();) {
                if (!materialOption(material, t, i, ln)) return;
            }
            w.dirty = true;
        } else if (c == "model") {
            if (!need(t, 3, ln, "model <id> <file.obj|file.fbx> [raw] [animation clip|none]")) return;
            bool raw = false;
            std::string animationClip;
            for (size_t i = 3; i < t.size();) {
                if (t[i] == "raw") {
                    raw = true;
                    ++i;
                } else if (t[i] == "animation" && i + 1 < t.size()) {
                    animationClip = t[i + 1];
                    i += 2;
                } else {
                    err(ln, "bad model option '" + t[i] + "'");
                    return;
                }
            }
            std::string path = w.resolve(t[2]);
            std::string extension = std::filesystem::path(path).extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(),
                [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            std::string key = path + (raw ? "|raw" : "");
            auto it = w.modelByKey.find(key);
            if (it == w.modelByKey.end()) {
                Mesh m; m.name = t[1];
                std::string e;
                if (extension == ".fbx") {
                    if (!loadFBXModel(path, !raw, m.fbx, e)) {
                        err(ln, "model '" + t[2] + "': " + e);
                        return;
                    }
                    m.hasFBX = true;
                    for (FBXMaterial& material : m.fbx.materials) {
                        if (material.diffuseTexturePath.empty()) continue;
                        const std::string texturePath = w.resolve(material.diffuseTexturePath);
                        auto textureIt = w.texByPath.find(texturePath);
                        if (textureIt != w.texByPath.end()) {
                            material.textureLayer = textureIt->second;
                            continue;
                        }
                        if (w.texCount >= MAX_TEX_LAYERS) {
                            std::fprintf(stderr, "model '%s': texture limit reached; skipping FBX material texture '%s'\n",
                                         t[1].c_str(), texturePath.c_str());
                            continue;
                        }
                        TexUpload upload;
                        upload.layer = static_cast<uint32_t>(w.texCount);
                        if (!loadTextureData(texturePath, upload.data)) {
                            std::fprintf(stderr, "model '%s': cannot load FBX material texture '%s'\n",
                                         t[1].c_str(), texturePath.c_str());
                            continue;
                        }
                        material.textureLayer = w.texCount++;
                        w.texByPath[texturePath] = material.textureLayer;
                        w.pendingTex.push_back(std::move(upload));
                    }

                    std::vector<FBXTrianglePose> bindPose;
                    if (!evaluateFBXAnimation(m.fbx, 0.0, bindPose, true)) {
                        err(ln, "model '" + t[2] + "': could not evaluate FBX bind pose");
                        return;
                    }
                    m.tris.reserve(bindPose.size());
                    for (const FBXTrianglePose& source : bindPose) {
                        MTri triangle{};
                        for (int i = 0; i < 3; ++i) {
                            triangle.p[i] = {source.positions[i].x, source.positions[i].y,
                                             source.positions[i].z};
                            triangle.uv[i][0] = source.uv[i][0];
                            triangle.uv[i][1] = source.uv[i][1];
                        }
                        m.tris.push_back(triangle);
                    }
                } else if (extension != ".obj" || !loadObj(path, !raw, m, e)) {
                    if (e.empty()) e = "expected an OBJ or FBX file";
                    err(ln, "model '" + t[2] + "': " + e);
                    return;
                }
                std::printf("model %s: %zu triangles\n", t[1].c_str(), m.tris.size());
                w.modelByKey[key] = (int)w.meshes.size();
                w.meshes.push_back(std::move(m));
                it = w.modelByKey.find(key);
            }
            w.meshIndex[t[1]] = it->second;
            if (animationClip.empty() || animationClip == "none") {
                w.modelAnimationClips.erase(t[1]);
            } else {
                const Mesh& mesh = w.meshes[it->second];
                if (!mesh.hasFBX || selectedAnimationIndex(mesh.fbx, animationClip) < 0) {
                    err(ln, "unknown animation clip '" + animationClip + "'");
                    return;
                }
                w.modelAnimationClips[t[1]] = animationClip;
            }
        } else if (c == "collider") {
            if (!need(t, 2, ln, "collider <name> [pos x y z] [rot x y z] [size x y z] [body off|static|dynamic] [grabable on|off]")) return;
            Object o;
            o.mesh = w.meshIndex.at("cube");
            o.name = t[1];
            o.collisionOnly = true;
            o.physicsEnabled = true;
            bool valid = true;
            for (size_t i = 2; i < t.size();) {
                const std::string& k = t[i];
                if (k == "pos" && i + 3 < t.size()) { o.pos = vec3(t, i + 1, ln); i += 4; }
                else if (k == "rot" && i + 3 < t.size()) { o.rot = vec3(t, i + 1, ln); i += 4; }
                else if (k == "size" && i + 3 < t.size()) { o.size = vec3(t, i + 1, ln); i += 4; }
                else if (k == "body" && i + 1 < t.size()) {
                    if (t[i + 1] == "off") o.physicsEnabled = false;
                    else if (t[i + 1] == "static") { o.physicsEnabled = true; o.physicsDynamic = false; }
                    else if (t[i + 1] == "dynamic") { o.physicsEnabled = true; o.physicsDynamic = true; }
                    else { err(ln, "body must be off, static or dynamic"); valid = false; break; }
                    i += 2;
                }
                else if (k == "mass" && i + 1 < t.size()) { o.mass = num(t[i + 1], ln); i += 2; }
                else if (k == "friction" && i + 1 < t.size()) { o.friction = num(t[i + 1], ln); i += 2; }
                else if (k == "restitution" && i + 1 < t.size()) { o.restitution = num(t[i + 1], ln); i += 2; }
                else if (k == "grabable" && i + 1 < t.size()) { o.grabable = isOn(t[i + 1]); i += 2; }
                else if (k == "animation" && i + 1 < t.size()) {
                    const Mesh& mesh = w.meshes[o.mesh];
                    if (!mesh.hasFBX) {
                        err(ln, "animation is only supported by FBX models");
                    } else if (t[i + 1] == "none") {
                        o.animationClip.clear();
                    } else if (selectedAnimationIndex(mesh.fbx, t[i + 1]) < 0) {
                        err(ln, "unknown animation clip '" + t[i + 1] + "'");
                    } else {
                        o.animationClip = t[i + 1];
                    }
                    i += 2;
                }
                else { err(ln, "bad collider option '" + k + "'"); valid = false; break; }
            }
            if (!valid) return;
            destroy(o.name);
            w.objects.push_back(o);
            w.dirty = true;
        } else if (c == "spawn") {
            if (!need(t, 3, ln, "spawn <name> <mesh> [pos x y z] [rot x y z] [size x y z|scale s] [color r g b] [tex id] [material id] [mattex index textureId] [animation clip|none] [uvscale s] [wrap repeat|clamp] [filter linear|nearest] [emit r g b] [body off|static|dynamic] [grabable on|off] [mass m] [friction f] [restitution r]")) return;
            auto mi = w.meshIndex.find(t[2]);
            if (mi == w.meshIndex.end()) { err(ln, "unknown mesh '" + t[2] + "' (cube, quad, sphere, or a model id)"); return; }
            Object o;
            o.mesh = mi->second;
            o.name = t[1];
            if (w.meshes[o.mesh].hasFBX) o.modelId = t[2];
            if (!o.name.empty() && o.name.back() == '#') o.name = o.name.substr(0, o.name.size() - 1) + std::to_string(++w.spawnCounter);
            bool colorSet = false;
            for (size_t i = 3; i < t.size();) {
                const std::string& k = t[i];
                if (k == "pos" && i + 3 < t.size()) { o.pos = vec3(t, i + 1, ln); i += 4; }
                else if (k == "rot" && i + 3 < t.size()) { o.rot = vec3(t, i + 1, ln); i += 4; }
                else if (k == "size" && i + 3 < t.size()) { o.size = vec3(t, i + 1, ln); i += 4; }
                else if (k == "body" && i + 1 < t.size()) {
                    if (t[i + 1] == "off") o.physicsEnabled = false;
                    else if (t[i + 1] == "static") { o.physicsEnabled = true; o.physicsDynamic = false; }
                    else if (t[i + 1] == "dynamic") { o.physicsEnabled = true; o.physicsDynamic = true; }
                    else { err(ln, "body must be off, static or dynamic"); return; }
                    i += 2;
                }
                else if (k == "mass" && i + 1 < t.size()) { o.mass = num(t[i + 1], ln); i += 2; }
                else if (k == "friction" && i + 1 < t.size()) { o.friction = num(t[i + 1], ln); i += 2; }
                else if (k == "restitution" && i + 1 < t.size()) { o.restitution = num(t[i + 1], ln); i += 2; }
                else if (k == "grabable" && i + 1 < t.size()) { o.grabable = isOn(t[i + 1]); i += 2; }
                else if (k == "scale" && i + 1 < t.size()) { float s = num(t[i + 1], ln); o.size = {s, s, s}; i += 2; }
                else if (k == "color" && i + 3 < t.size()) { o.color = vec3(t, i + 1, ln); colorSet = true; i += 4; }
                else if (k == "emit" && i + 3 < t.size()) { o.emit = vec3(t, i + 1, ln); i += 4; }
                else if (k == "uvscale" && i + 1 < t.size()) { o.uvscale = num(t[i + 1], ln); i += 2; }
                else if (k == "wrap" && i + 1 < t.size()) {
                    if (t[i + 1] == "repeat") o.texClamp = false;
                    else if (t[i + 1] == "clamp") o.texClamp = true;
                    else err(ln, "texture wrap must be repeat or clamp");
                    i += 2;
                }
                else if (k == "filter" && i + 1 < t.size()) {
                    if (t[i + 1] == "linear") o.texNearest = false;
                    else if (t[i + 1] == "nearest") o.texNearest = true;
                    else err(ln, "texture filter must be linear or nearest");
                    i += 2;
                }
                else if (k == "collide" && i + 1 < t.size()) { o.collide = isOn(t[i + 1]); i += 2; }
                else if (k == "tex" && i + 1 < t.size()) {
                    auto ti = w.texIds.find(t[i + 1]);
                    if (ti == w.texIds.end()) err(ln, "unknown texture '" + t[i + 1] + "' (declare it with: texture <id> <file>)");
                    else o.tex = ti->second;
                    i += 2;
                } else if (k == "material" && i + 1 < t.size()) {
                    if (w.materials.find(t[i + 1]) == w.materials.end()) err(ln, "unknown material '" + t[i + 1] + "' (declare it with: material <id>)");
                    else o.material = t[i + 1];
                    i += 2;
                } else if (k == "mattex" && i + 2 < t.size()) {
                    float indexValue = num(t[i + 1], ln);
                    int materialIndex = static_cast<int>(indexValue);
                    if (indexValue < 0 || indexValue != std::floor(indexValue)) {
                        err(ln, "FBX material index must be a non-negative integer");
                        i += 3;
                        continue;
                    }
                    const Mesh& mesh = w.meshes[o.mesh];
                    if (!mesh.hasFBX) {
                        err(ln, "mattex is only supported by FBX models");
                    } else if (materialIndex >= static_cast<int>(mesh.fbx.materials.size())) {
                        err(ln, "FBX material index out of range");
                    } else {
                        const std::string& textureId = t[i + 2];
                        int textureLayer = -1;
                        if (textureId != "none") {
                            auto textureIt = w.texIds.find(textureId);
                            if (textureIt == w.texIds.end()) {
                                err(ln, "unknown texture '" + textureId + "' (declare it with: texture <id> <file>)");
                            } else {
                                textureLayer = textureIt->second;
                            }
                        }
                        if (o.materialTexIds.size() <= static_cast<size_t>(materialIndex))
                            o.materialTexIds.resize(static_cast<size_t>(materialIndex) + 1, -1);
                        o.materialTexIds[materialIndex] = textureLayer;
                    }
                    i += 3;
                } else { err(ln, "bad spawn option '" + k + "'"); ++i; }
            }
            if (!o.material.empty() && !colorSet) o.color = {1, 1, 1};
            if (o.tex >= 0 && !colorSet) o.color = {1, 1, 1};
            destroy(o.name);
            w.objects.push_back(o);
            w.dirty = true;
        } else if (c == "destroy") {
            if (!need(t, 2, ln, "destroy <name | prefix*>")) return;
            destroy(t[1]);
        } else if (c == "set") {
            if (!need(t, 4, ln, "set <name> <property> <values>")) return;
            const std::string& p = t[2];
            if (t[1] == "material") {
                auto it = w.materials.find(t[2]);
                if (it == w.materials.end()) { err(ln, "unknown material '" + t[2] + "'"); return; }
                if (t.size() < 5) { err(ln, "usage: set material <id> <property> <value>"); return; }
                Material updated = it->second;
                size_t i = 3;
                if (!materialOption(updated, t, i, ln)) return;
                if (i != t.size()) { err(ln, "unexpected value after material property"); return; }
                it->second = updated;
                w.dirty = true;
            } else if (TextDef* x = findText(t[1])) {
                if (p == "pos" && t.size() >= 6) x->pos = vec3(t, 3, ln);
                else if (p == "rot" && t.size() >= 6) x->rot = vec3(t, 3, ln);
                else if (p == "color" && t.size() >= 6) x->color = vec3(t, 3, ln);
                else if (p == "emit") x->emission = std::max(0.0f, num(t[3], ln));
                else if (p == "alpha") x->alpha = std::clamp(num(t[3], ln), 0.0f, 1.0f);
                else if (p == "size") x->size = std::max(0.001f, num(t[3], ln));
                else if (p == "text") x->text = t[3].substr(0, MAX_WORLD_TEXT_CHARS);
                else if (p == "billboard") x->billboard = isOn(t[3]);
                else if (p == "ontop") x->onTop = isOn(t[3]);
                else if (p == "visible") x->visible = isOn(t[3]);
                else err(ln, "bad property '" + p + "' for a text");
            } else if (Object* o = findObj(t[1])) {
                if (p == "pos" && t.size() >= 6) o->pos = vec3(t, 3, ln);
                else if (p == "rot" && t.size() >= 6) o->rot = vec3(t, 3, ln);
                else if (p == "size" && t.size() >= 6) o->size = vec3(t, 3, ln);
                else if (p == "scale") { float s = num(t[3], ln); o->size = {s, s, s}; }
                else if (p == "color" && t.size() >= 6) o->color = vec3(t, 3, ln);
                else if (p == "emit" && t.size() >= 6) o->emit = vec3(t, 3, ln);
                else if (p == "uvscale") o->uvscale = num(t[3], ln);
                else if (p == "wrap") {
                    if (t[3] == "repeat") o->texClamp = false;
                    else if (t[3] == "clamp") o->texClamp = true;
                    else err(ln, "texture wrap must be repeat or clamp");
                }
                else if (p == "filter") {
                    if (t[3] == "linear") o->texNearest = false;
                    else if (t[3] == "nearest") o->texNearest = true;
                    else err(ln, "texture filter must be linear or nearest");
                }
                else if (p == "collide") o->collide = isOn(t[3]);
                else if (p == "body") {
                    if (t[3] == "off") o->physicsEnabled = false;
                    else if (t[3] == "static") { o->physicsEnabled = true; o->physicsDynamic = false; }
                    else if (t[3] == "dynamic") { o->physicsEnabled = true; o->physicsDynamic = true; }
                    else { err(ln, "body must be off, static or dynamic"); return; }
                }
                else if (p == "mass") o->mass = num(t[3], ln);
                else if (p == "friction") o->friction = num(t[3], ln);
                else if (p == "restitution") o->restitution = num(t[3], ln);
                else if (p == "grabable") o->grabable = isOn(t[3]);
                else if (p == "animation") {
                    const Mesh& mesh = w.meshes[o->mesh];
                    if (!mesh.hasFBX) {
                        err(ln, "animation is only supported by FBX models");
                    } else if (t[3] == "none") {
                        const std::string previous = o->animationClip;
                        o->animationClip.clear();
                        o->animationTime = 0.0;
                        if (!previous.empty()) fireChange(o->name);
                    } else if (selectedAnimationIndex(mesh.fbx, t[3]) < 0) {
                        err(ln, "unknown animation clip '" + t[3] + "'");
                    } else {
                        const std::string previous = o->animationClip;
                        o->animationClip = t[3];
                        o->animationTime = 0.0;
                        if (previous != o->animationClip) fireChange(o->name);
                    }
                }
                else if (p == "tex") {
                    if (t[3] == "none") o->tex = -1;
                    else { auto ti = w.texIds.find(t[3]); if (ti == w.texIds.end()) err(ln, "unknown texture '" + t[3] + "'"); else o->tex = ti->second; }
                } else if (p == "material") {
                    if (t[3] == "none") { o->material.clear(); }
                    else if (w.materials.find(t[3]) == w.materials.end()) err(ln, "unknown material '" + t[3] + "'");
                    else o->material = t[3];
                } else err(ln, "bad property '" + p + "' for an object");
                w.dirty = true;
            } else if (LightDef* l = findLight(t[1])) {
                if (p == "pos" && t.size() >= 6) l->pos = vec3(t, 3, ln);
                else if (p == "dir" && t.size() >= 6) l->dir = vec3(t, 3, ln);
                else if (p == "color" && t.size() >= 6) l->color = vec3(t, 3, ln);
                else if (p == "intensity") l->intensity = std::max(0.0f, num(t[3], ln));
                else if (p == "range") l->range = num(t[3], ln);
                else if (p == "radius") l->radius = num(t[3], ln);
                else if (p == "strict" && l->type == LIGHT_POINT) {
                    if (t[3] != "on" && t[3] != "off") { err(ln, "light strict must be on or off"); return; }
                    l->strictAttenuation = isOn(t[3]);
                }
                else err(ln, "bad property '" + p + "' for a light");
                w.dirty = true;
            } else if (SoundDef* s = findSound(t[1])) {
                if (p == "pos" && t.size() >= 6) s->pos = vec3(t, 3, ln);
                else if (p == "volume") {
                    s->volume = std::clamp(num(t[3], ln), 0.0f, 1.0f);
                    w.audio.setVolume(s->name, s->volume);
                } else if (p == "pan") {
                    s->pan = std::clamp(num(t[3], ln), -1.0f, 1.0f);
                    w.audio.setPan(s->name, s->pan);
                } else if (p == "range") s->range = std::max(0.01f, num(t[3], ln));
                else if (p == "loop") {
                    if (t[3] != "on" && t[3] != "off") { err(ln, "sound loop must be on or off"); return; }
                    s->loop = isOn(t[3]);
                    w.audio.setLooping(s->name, s->loop);
                } else if (p == "autoplay") s->autoplay = isOn(t[3]);
                else if (p == "playing") {
                    if (isOn(t[3])) {
                        if (!w.audio.exists(s->name)) w.audio.load(s->name, s->path);
                        w.audio.play(s->name, s->loop, s->volume, s->pan);
                    } else {
                        w.audio.pause(s->name);
                    }
                } else err(ln, "bad property '" + p + "' for a sound");
            } else err(ln, "no object, light or sound named '" + t[1] + "'");
        } else if (c == "move" || c == "rotate") {
            if (!need(t, 5, ln, "move|rotate <name> dx dy dz")) return;
            V3 d = vec3(t, 2, ln);
            if (TextDef* x = findText(t[1])) { if (c == "move") x->pos = x->pos + d; else x->rot = x->rot + d; }
            else if (Object* o = findObj(t[1])) { if (c == "move") o->pos = o->pos + d; else o->rot = o->rot + d; w.dirty = true; }
            else if (LightDef* l = findLight(t[1])) { if (c == "move") l->pos = l->pos + d; else err(ln, "cannot rotate a light, use: set <name> dir x y z"); w.dirty = true; }
            else if (SoundDef* s = findSound(t[1])) { if (c == "move") s->pos = s->pos + d; else err(ln, "cannot rotate a sound"); }
            else err(ln, "no object or light named '" + t[1] + "'");
        } else if (c == "light") {
            if (!need(t, 3, ln, "light point|spot|sun <name> ...")) return;
            LightDef l;
            l.name = t[2];
            if (!l.name.empty() && l.name.back() == '#') l.name = l.name.substr(0, l.name.size() - 1) + std::to_string(++w.spawnCounter);
            if (t[1] == "point") {
                if (!need(t, 10, ln, "light point <name> x y z r g b range [radius] [strict] [intensity v]")) return;
                l.type = LIGHT_POINT; l.pos = vec3(t, 3, ln); l.color = vec3(t, 6, ln); l.range = num(t[9], ln);
                for (size_t i = 10; i < t.size(); ++i) {
                    if (t[i] == "strict") {
                        l.strictAttenuation = true;
                        if (i + 1 < t.size() && (t[i + 1] == "on" || t[i + 1] == "off"))
                            l.strictAttenuation = t[++i] == "on";
                    }
                    else if (t[i] == "intensity" && i + 1 < t.size()) l.intensity = std::max(0.0f, num(t[++i], ln));
                    else if (i == 10) l.radius = num(t[i], ln);
                    else { err(ln, "point light option must be a radius, strict, or intensity"); return; }
                }
            } else if (t[1] == "spot") {
                if (!need(t, 14, ln, "light spot <name> x y z dx dy dz r g b range outerDeg innerDeg [radius] [intensity v]")) return;
                l.type = LIGHT_SPOT; l.pos = vec3(t, 3, ln); l.dir = vec3(t, 6, ln); l.color = vec3(t, 9, ln);
                l.range = num(t[12], ln); l.outer = num(t[13], ln); l.inner = t.size() > 14 ? num(t[14], ln) : l.outer * 0.6f;
                for (size_t i = 15; i < t.size(); ++i) {
                    if (t[i] == "intensity" && i + 1 < t.size()) l.intensity = std::max(0.0f, num(t[++i], ln));
                    else if (i == 15) l.radius = num(t[i], ln);
                    else { err(ln, "spot light option must be a radius or intensity"); return; }
                }
            } else if (t[1] == "sun") {
                if (!need(t, 9, ln, "light sun <name> dx dy dz r g b [angularRadiusDeg] [intensity v]")) return;
                l.type = LIGHT_DIR; l.dir = vec3(t, 3, ln); l.color = vec3(t, 6, ln); l.outer = 0.5f;
                for (size_t i = 9; i < t.size(); ++i) {
                    if (t[i] == "intensity" && i + 1 < t.size()) l.intensity = std::max(0.0f, num(t[++i], ln));
                    else if (i == 9) l.outer = num(t[i], ln);
                    else { err(ln, "sun light option must be an angular radius or intensity"); return; }
                }
            } else { err(ln, "light type must be point, spot or sun"); return; }
            destroy(l.name);
            w.lights.push_back(l);
            w.dirty = true;
        } else if (c == "sound") {
            if (!need(t, 3, ln, "sound <name> <file> [pos x y z] [volume v] [pan p] [range r] [loop on|off] [autoplay] [spatial]")) return;
            SoundDef s;
            s.name = t[1];
            s.path = w.resolve(t[2]);
            auto flag = [&](bool& out, size_t& i) {
                if (i + 1 < t.size() && (t[i + 1] == "on" || t[i + 1] == "off")) {
                    out = t[i + 1] == "on";
                    i += 2;
                } else {
                    out = true;
                    ++i;
                }
            };
            for (size_t i = 3; i < t.size();) {
                const std::string& k = t[i];
                if (k == "pos" && i + 3 < t.size()) { s.pos = vec3(t, i + 1, ln); i += 4; }
                else if (k == "volume" && i + 1 < t.size()) { s.volume = std::clamp(num(t[i + 1], ln), 0.0f, 1.0f); i += 2; }
                else if (k == "pan" && i + 1 < t.size()) { s.pan = std::clamp(num(t[i + 1], ln), -1.0f, 1.0f); i += 2; }
                else if (k == "range" && i + 1 < t.size()) { s.range = std::max(0.01f, num(t[i + 1], ln)); i += 2; }
                else if (k == "loop") flag(s.loop, i);
                else if (k == "autoplay") flag(s.autoplay, i);
                else if (k == "spatial") flag(s.spatial, i);
                else { err(ln, "bad sound option '" + k + "'"); ++i; }
            }
            destroy(s.name);
            if (!w.audio.load(s.name, s.path)) { err(ln, "cannot load sound '" + t[2] + "'"); return; }
            w.sounds.push_back(s);
            if (s.autoplay) w.audio.play(s.name, s.loop, s.volume, s.pan);
        } else if (c == "play" || c == "pause" || c == "resume" || c == "stop") {
            if (!need(t, 2, ln, "play|pause|resume|stop <sound> [loop|once] [volume v] [pan p]")) return;
            SoundDef* s = findSound(t[1]);
            if (!s) { err(ln, "no sound named '" + t[1] + "'"); return; }
            if (!w.audio.exists(s->name)) w.audio.load(s->name, s->path);
            if (c == "play") {
                bool loop = s->loop;
                float volume = s->volume, pan = s->pan;
                for (size_t i = 2; i < t.size();) {
                    if (t[i] == "loop") { loop = true; ++i; }
                    else if (t[i] == "once") { loop = false; ++i; }
                    else if (t[i] == "volume" && i + 1 < t.size()) { volume = std::clamp(num(t[i + 1], ln), 0.0f, 1.0f); i += 2; }
                    else if (t[i] == "pan" && i + 1 < t.size()) { pan = std::clamp(num(t[i + 1], ln), -1.0f, 1.0f); i += 2; }
                    else { err(ln, "bad play option '" + t[i] + "'"); ++i; }
                }
                s->loop = loop; s->volume = volume; s->pan = pan;
                if (!w.audio.play(s->name, loop, volume, pan)) err(ln, "cannot play sound '" + s->name + "'");
            } else if (c == "pause") w.audio.pause(s->name);
            else if (c == "resume") w.audio.resume(s->name);
            else w.audio.stop(s->name);
        } else if (c == "audio") {
            if (!need(t, 2, ln, "audio master v | audio stopall | audio pauseall | audio resumeall")) return;
            if (t[1] == "master" && t.size() > 2) w.audio.setMasterVolume(std::clamp(num(t[2], ln), 0.0f, 1.0f));
            else if (t[1] == "stopall") w.audio.stopAll();
            else if (t[1] == "pauseall") w.audio.pauseAll();
            else if (t[1] == "resumeall") w.audio.resumeAll();
            else err(ln, "usage: audio master v | audio stopall | audio pauseall | audio resumeall");
        } else if (c == "camera") {
            if (!need(t, 3, ln, "camera pos x y z | camera look yaw pitch | camera lock on|off")) return;
            if (t[1] == "pos" && t.size() >= 5) {
                w.camPos = vec3(t, 2, ln);
                if (w.playerController) w.playerFeet = w.camPos - V3{0, w.playerEyeHeight, 0};
                w.camChanged = true;
            }
            else if (t[1] == "look" && t.size() >= 4) { w.camYaw = num(t[2], ln); w.camPitch = num(t[3], ln); w.camChanged = true; }
            else if (t[1] == "lock" && t.size() >= 3) { w.camLocked = isOn(t[2]); }
            else err(ln, "usage: camera pos x y z | camera look yaw pitch | camera lock on|off");
        } else if (c == "var") {
            if (!need(t, 3, ln, "var $name value")) return;
            if (t[1][0] != '$') { err(ln, "variable names start with $"); return; }
            w.vars[t[1]] = num(t[2], ln);
        } else if (c == "calc") {
            if (!need(t, 5, ln, "calc $name a <+ - * / min max> b")) return;
            if (t[1][0] != '$') { err(ln, "variable names start with $"); return; }
            float a = num(t[2], ln), b = num(t[4], ln), r = 0;
            const std::string& op = t[3];
            if (op == "+") r = a + b; else if (op == "-") r = a - b; else if (op == "*") r = a * b;
            else if (op == "/") r = b != 0 ? a / b : 0;
            else if (op == "min") r = std::min(a, b); else if (op == "max") r = std::max(a, b);
            else err(ln, "calc operator must be + - * / min max");
            w.vars[t[1]] = r;
        } else if (c == "rand") {
            if (!need(t, 4, ln, "rand $name min max")) return;
            float lo = num(t[2], ln), hi = num(t[3], ln);
            w.vars[t[1]] = lo + (hi - lo) * std::uniform_real_distribution<float>(0.0f, 1.0f)(w.rng);
        } else if (c == "print") {
            for (size_t i = 1; i < t.size(); ++i) std::printf("%s%s", i > 1 ? " " : "", t[i][0] == '$' ? std::to_string(num(t[i], ln)).c_str() : t[i].c_str());
            std::printf("\n");
        } else if (c == "area") {
            if (!need(t, 2, ln, "area on|off")) return;
            w.areaLights = (t[1] == "on" || t[1] == "1" || t[1] == "true");
            w.dirty = true;
        } else if (c == "culling") {
            if (!need(t, 2, ln, "culling on|off")) return;
            w.cullingEnabled = isOn(t[1]);
            w.dirty = true;
        } else if (c == "denoise") {
            if (!need(t, 2, ln, "denoise on|off|<value 0..4>")) return;
            if (t[1] == "on") w.denoise = 1.0f;
            else if (t[1] == "off") w.denoise = 0.0f;
            else w.denoise = std::clamp(num(t[1], ln), 0.0f, 4.0f);
        } else if (c == "motion_blur") {
            if (!need(t, 2, ln, "motion_blur on|off|<value 0..1>")) return;
            if (t[1] == "on") w.motionBlur = 1.0f;
            else if (t[1] == "off") w.motionBlur = 0.0f;
            else w.motionBlur = std::clamp(num(t[1], ln), 0.0f, 1.0f);
        } else if (c == "fog") {
            const char* use = "fog on|off | density v | color r g b | anisotropy g | height base falloff | distance d | steps n | intensity v | ambient v | temporal v";
            if (!need(t, 2, ln, use)) return;
            if (t[1] == "on") w.fogEnabled = true;
            else if (t[1] == "off") w.fogEnabled = false;
            else if (t[1] == "color" && t.size() >= 5) w.fogColor = vec3(t, 2, ln);
            else if (t[1] == "height" && t.size() >= 4) {
                w.fogBaseHeight = num(t[2], ln);
                w.fogHeightFalloff = std::max(0.0f, num(t[3], ln));
            } else if (t.size() >= 3 && t[1] == "density") w.fogDensity = std::clamp(num(t[2], ln), 0.0f, 2.0f);
            else if (t.size() >= 3 && t[1] == "anisotropy") w.fogAnisotropy = std::clamp(num(t[2], ln), -0.9f, 0.9f);
            else if (t.size() >= 3 && t[1] == "distance") w.fogDistance = std::clamp(num(t[2], ln), 1.0f, 1000.0f);
            else if (t.size() >= 3 && t[1] == "steps") w.fogSteps = static_cast<int>(std::clamp(num(t[2], ln), 4.0f, 64.0f));
            else if (t.size() >= 3 && t[1] == "intensity") w.fogIntensity = std::max(0.0f, num(t[2], ln));
            else if (t.size() >= 3 && t[1] == "ambient") w.fogAmbient = std::max(0.0f, num(t[2], ln));
            else if (t.size() >= 3 && t[1] == "temporal") w.fogTemporal = std::clamp(num(t[2], ln), 0.0f, 0.98f);
            else err(ln, std::string("usage: ") + use);
        } else if (c == "dlss") {
            if (!need(t, 2, ln, "dlss off|quality|balanced|performance|ultra-performance|ultra-quality")) return;
            if (t[1] == "off") w.dlssMode = 0;
            else if (t[1] == "quality") w.dlssMode = 1;
            else if (t[1] == "balanced") w.dlssMode = 2;
            else if (t[1] == "performance") w.dlssMode = 3;
            else if (t[1] == "ultra-performance") w.dlssMode = 4;
            else if (t[1] == "ultra-quality") w.dlssMode = 5;
            else err(ln, "usage: dlss off|quality|balanced|performance|ultra-performance|ultra-quality");
        } else if (c == "sky") {
            if (!need(t, 2, ln, "sky gradient <zr zg zb> <hr hg hb> | sky color r g b | sky intensity v | sky off")) return;
            if (t[1] == "gradient" && t.size() >= 8) {
                w.skyZenith  = vec3(t, 2, ln);
                w.skyHorizon = vec3(t, 5, ln);
            } else if (t[1] == "color" && t.size() >= 5) {
                V3 col = vec3(t, 2, ln);
                w.skyZenith  = col;
                w.skyHorizon = col;
            } else if (t[1] == "intensity" && t.size() >= 3) {
                w.skyIntensity = std::max(0.0f, num(t[2], ln));
            } else if (t[1] == "off") {
                w.skyIntensity = 0.0f;
            } else {
                err(ln, "usage: sky gradient <zr zg zb> <hr hg hb> | sky color r g b | sky intensity v | sky off");
            }
            
        } else if (c == "collision") {
            if (!need(t, 3, ln, "collision camera on|off [radius] | collision <name|prefix*> on|off")) return;
            if (t[1] == "camera") {
                w.camCollide = isOn(t[2]);
                if (t.size() > 3) w.camRadius = std::max(0.01f, num(t[3], ln));
            } else {
                bool on = isOn(t[2]), hit = false;
                for (auto& o : w.objects) if (nameMatch(t[1], o.name)) { o.collide = on; hit = true; }
                if (!hit) err(ln, "no object matches '" + t[1] + "'");
            }
        } else if (c == "gi") {
            if (!need(t, 2, ln, "gi path|cache|screen | gi rate 1|2 | gi offscreen n | gi cellsize v")) return;
            if (t[1] == "path") w.giMode = 0;
            else if (t[1] == "cache") w.giMode = 1;
            else if (t[1] == "screen") w.giMode = 2;
            else if (t[1] == "rate" && t.size() > 2) w.giRate = num(t[2], ln) >= 2 ? 2 : 1;
            else if (t[1] == "offscreen" && t.size() > 2)
                w.giOffscreenRate = static_cast<uint32_t>(std::clamp(num(t[2], ln), 1.0f, 64.0f) + 0.5f);
            else if (t[1] == "cellsize" && t.size() > 2) { w.cacheCellSize = std::max(0.05f, num(t[2], ln)); w.dirty = true; }
            else err(ln, "usage: gi path|cache|screen | gi rate 1|2 | gi offscreen n | gi cellsize v");
        } else if (c == "ssr_blur") {
            
            if (!need(t, 2, ln, "ssr_blur <value 0..64>")) return;
            w.ssrBlur = std::clamp(num(t[1], ln), 0.0f, 64.0f);
        } else if (c == "ssr_opacity") {
            
            if (!need(t, 2, ln, "ssr_opacity <value 0..1>")) return;
            w.ssrOpacity = std::clamp(num(t[1], ln), 0.0f, 1.0f);
        } else if (c == "ssr_edge_fade") {
            
            if (!need(t, 2, ln, "ssr_edge_fade <value 0..0.5>")) return;
            w.ssrEdgeFade = std::clamp(num(t[1], ln), 0.0f, 0.5f);
        } else if (c == "ssr_temporal") {
            
            if (!need(t, 2, ln, "ssr_temporal <value 0..0.98>")) return;
            w.ssrTemporal = std::clamp(num(t[1], ln), 0.0f, 0.98f);
        } else if (c == "ssr_rt") {
            
            
            if (!need(t, 2, ln, "ssr_rt <value 0..1>")) return;
            w.ssrRt = std::clamp(num(t[1], ln), 0.0f, 1.0f);
        } else if (c == "shader") {
    if (!need(t, 3, ln, "shader <id> <file> [stage gbuffer|post] [groups x y z] [manual] | shader <id> on|off|run | shader <id> param <slot> <value>")) return;
    CustomShader* s = nullptr;
    for (auto& x : w.shaders) if (x.id == t[1]) s = &x;
    const std::string& sub = t[2];
    if (sub == "on" || sub == "off" || sub == "run" || sub == "param") {
        if (!s) { err(ln, "no shader named '" + t[1] + "'"); return; }
        if (sub == "on") s->enabled = true;
        else if (sub == "off") s->enabled = false;
        else if (sub == "run") ++s->runOnce;
        else {
            if (!need(t, 5, ln, "shader <id> param <slot 0..15> <value>")) return;
            int slot = (int)num(t[3], ln);
            if (slot < 0 || slot > 15) { err(ln, "param slot must be 0..15"); return; }
            s->pc[slot] = num(t[4], ln);
        }
    } else {
        CustomShader d;
        d.id = t[1]; d.path = w.resolve(sub);
        if (!std::filesystem::exists(d.path)) { err(ln, "cannot find shader file '" + sub + "'"); return; }
        for (size_t i = 3; i < t.size();) {
            if (t[i] == "stage" && i + 1 < t.size()) { d.stage = t[i + 1] == "gbuffer" ? 0 : 1; i += 2; }
            else if (t[i] == "groups" && i + 3 < t.size()) { d.customGroups = true; for (int k = 0; k < 3; ++k) d.groups[k] = (uint32_t)std::max(1.0f, num(t[i + 1 + k], ln)); i += 4; }
            else if (t[i] == "manual") { d.enabled = false; ++i; }
            else { err(ln, "bad shader option '" + t[i] + "'"); ++i; }
        }
        if (s) { d.pc[0] = 0; *s = d; } else w.shaders.push_back(d);
    }
        } else if (c == "builtin") {
            if (!need(t, 2, ln, "builtin cornell|pointlights [N]|spots|sun|player [height] [gravity on|off]")) return;
            builtin(t, ln);
        } else {
            err(ln, "unknown command '" + c + "'");
        }
    }

    void builtin(const std::vector<std::string>& t, int ln) {
        if (t[1] == "player") {
            bool hasHeight = false;
            bool hasPosition = false;
            V3 startPosition{};
            for (size_t i = 2; i < t.size();) {
                if (t[i] == "gravity" && i + 1 < t.size()) {
                    if (t[i + 1] != "on" && t[i + 1] != "off") {
                        err(ln, "player gravity must be on or off");
                        return;
                    }
                    w.playerGravity = isOn(t[i + 1]);
                    w.playerVelocityY = 0.0f;
                    w.playerGrounded = false;
                    i += 2;
                } else if (t[i] == "pos" && i + 3 < t.size()) {
                    startPosition = {num(t[i + 1], ln), num(t[i + 2], ln), num(t[i + 3], ln)};
                    hasPosition = true;
                    i += 4;
                } else if (!hasHeight) {
                    float height = num(t[i], ln);
                    if (!(height > 2.0f * w.playerRadius)) {
                        err(ln, "player height must be greater than twice the player radius");
                        return;
                    }
                    w.playerHeight = height;
                    w.playerEyeHeight = height * 0.9f;
                    hasHeight = true;
                    ++i;
                } else {
                    err(ln, "usage: builtin player [height] [gravity on|off] [pos x y z]");
                    return;
                }
            }
            if (hasPosition) w.camPos = startPosition;
            w.enablePlayerController();
        } else if (t[1] == "cornell") {
            execLine("spawn cornell_floor quad pos 0 0 0 size 5 1 5");
            execLine("spawn cornell_ceiling quad pos 0 5 0 rot 180 0 0 size 5 1 5");
            execLine("spawn cornell_back quad pos 0 2.5 -2.5 rot 90 0 0 size 5 1 5");
            execLine("spawn cornell_left quad pos -2.5 2.5 0 rot 0 0 -90 size 5 1 5 color 0.65 0.06 0.05");
            execLine("spawn cornell_right quad pos 2.5 2.5 0 rot 0 0 90 size 5 1 5 color 0.12 0.45 0.15");
            execLine("spawn cornell_tall cube pos -0.9 1.5 -0.7 rot 0 20 0 size 1.4 3.0 1.4");
            execLine("spawn cornell_short cube pos 0.95 0.7 0.5 rot 0 -17 0 size 1.3 1.4 1.3");
            for (int i = 0; i < 4; ++i)                
                for (int j = 0; j < 4; ++j) {
                    bool cool = (i + j) & 1;
                    float k = 8.0f + 3.0f * float((i * 5 + j * 3) % 5);
                    char buf[256];
                    std::snprintf(buf, sizeof(buf), "spawn cornell_em_%d_%d quad pos %.2f 4.98 %.2f rot 180 0 0 size 0.44 1 0.44 emit %.3f %.3f %.3f",
                                  i, j, -1.5f + i, -1.5f + j, (cool ? 0.55f : 1.0f) * k, (cool ? 0.75f : 0.72f) * k, (cool ? 1.0f : 0.45f) * k);
                    execLine(buf);
                }
        } else if (t[1] == "pointlights") {
            int n = t.size() > 2 ? (int)num(t[2], ln) : 512;
            std::mt19937 rng(1234);
            std::uniform_real_distribution<float> U(0.0f, 1.0f);
            auto sat = [](float v) { return std::min(1.0f, std::max(0.0f, v)); };
            int placed = 0;
            for (int guard = 0; placed < n && guard < n * 50 + 100; ++guard) {
                float x = -2.2f + 4.4f * U(rng), y = 0.3f + 4.4f * U(rng), z = -2.2f + 4.4f * U(rng);
                auto inCyl = [&](float cx, float cz, float r, float h) { return (x - cx) * (x - cx) + (z - cz) * (z - cz) < r * r && y < h + 0.15f; };
                if (inCyl(-0.9f, -0.7f, 1.05f, 3.0f) || inCyl(0.95f, 0.5f, 0.95f, 1.4f)) continue;
                float h = U(rng);
                V3 col{sat(std::fabs(h * 6 - 3) - 1) * 0.7f + 0.3f, sat(2 - std::fabs(h * 6 - 2)) * 0.7f + 0.3f, sat(2 - std::fabs(h * 6 - 4)) * 0.7f + 0.3f};
                LightDef l;
                l.name = "pl" + std::to_string(placed);
                l.type = LIGHT_POINT; l.pos = {x, y, z}; l.color = col * (8.0f / float(n)); l.radius = 0.03f; l.range = 4.0f; l.intensity = 5.0f; l.strictAttenuation = false;
                w.lights.push_back(l);
                ++placed;
            }
            w.dirty = true;
        } else if (t[1] == "spots") {
            for (int k = 0; k < 8; ++k) {
                float a = 2 * kPi * float(k) / 8.0f;
                LightDef l;
                l.name = "spot" + std::to_string(k);
                l.type = LIGHT_SPOT; l.pos = {1.8f * std::cos(a), 4.85f, 1.8f * std::sin(a)};
                V3 target{0.6f * std::cos(a + 0.8f), 0.0f, 0.6f * std::sin(a + 0.8f)};
                l.dir = target - l.pos; l.color = V3{1.0f, 0.9f, 0.75f} * 4.0f; l.radius = 0.05f; l.range = 8.0f; l.outer = 35; l.inner = 20;
                w.lights.push_back(l);
            }
            w.dirty = true;
        } else if (t[1] == "sun") {
            execLine("light sun sun 0.25 -0.45 -1.0 2.0 1.9 1.7 0.5");
        } else err(ln, "builtin must be cornell, pointlights, spots, sun or player");
    }
};