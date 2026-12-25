#include "gl.hpp"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

#include "glmath.hpp"
#include "scene.hpp"
#include "renderer.hpp"
#include "audio.hpp"

#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <string>
#include <system_error>
#include <vector>
#include <iostream>
#include <cctype>
#include <iterator>
#include <unordered_map>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shlobj.h>

#ifndef GLFW_EXPOSE_NATIVE_WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#endif
#include <GLFW/glfw3native.h>
#endif

#include "texture.hpp"
#include "stb_image.h"


struct EditorIcons {
    GLuint logo = 0;
    GLuint play = 0;
    GLuint folder = 0;
    GLuint box = 0;
    GLuint plus = 0;
    GLuint hierarchy = 0;
    GLuint settings = 0;
    GLuint light = 0;
    GLuint material = 0;
    GLuint script = 0;
    GLuint move = 0;
    GLuint scale = 0;
    GLuint sound = 0;
};
static EditorIcons gIcons;



static ImFont* gFontBody = nullptr;
static ImFont* gFontSemibold = nullptr;
static ImFont* gFontWorld = nullptr;   // large raster for world text preview
static ImFont* gFontMono = nullptr;

bool LoadUIAsset(const std::string& filename, GLuint& outTex) {
    Texture tex;
    std::vector<std::string> paths = {
        "assets/" + filename,
        "../assets/" + filename,
        "../../assets/" + filename
    };
    for (const auto& p : paths) {
        if (loadTextureFile(p, tex)) {
            outTex = tex.id;
            return true;
        }
    }
    return false;
}



struct AssetThumbnail {
    GLuint tex = 0;
    int width = 0;
    int height = 0;
};
static std::unordered_map<std::string, AssetThumbnail> gThumbnails;

static GLuint ThumbnailForFile(const std::filesystem::path& path, int* outW = nullptr,
                               int* outH = nullptr) {
    const std::string key = path.string();
    auto cached = gThumbnails.find(key);
    if (cached != gThumbnails.end()) {
        if (outW) *outW = cached->second.width;
        if (outH) *outH = cached->second.height;
        return cached->second.tex;
    }

    AssetThumbnail thumbnail;
    int w = 0, h = 0, n = 0;
    unsigned char* data = stbi_load(key.c_str(), &w, &h, &n, 4);
    if (data && w > 0 && h > 0 && w * h <= 16 * 1024 * 1024) {
        glGenTextures(1, &thumbnail.tex);
        glBindTexture(GL_TEXTURE_2D, thumbnail.tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        thumbnail.width = w;
        thumbnail.height = h;
    }
    if (data) stbi_image_free(data);
    auto inserted = gThumbnails.emplace(key, thumbnail);
    if (outW) *outW = inserted.first->second.width;
    if (outH) *outH = inserted.first->second.height;
    return thumbnail.tex;
}

static void SetWindowIconFromFile(GLFWwindow* win, const std::string& filename) {
    const std::vector<std::string> paths = {
        "assets/" + filename,
        "../assets/" + filename,
        "../../assets/" + filename
    };
    for (const auto& p : paths) {
        int w = 0, h = 0, n = 0;
        unsigned char* data = stbi_load(p.c_str(), &w, &h, &n, 4);
        if (!data) continue;
        GLFWimage image;
        image.width = w;
        image.height = h;
        image.pixels = data;
        glfwSetWindowIcon(win, 1, &image);
        stbi_image_free(data);
        return;
    }
}

static std::filesystem::path FindAssetsDirectory() {
    const std::vector<std::filesystem::path> paths = {
        "assets",
        "../assets",
        "../../assets"
    };
    for (const auto& path : paths) {
        std::error_code ec;
        if (std::filesystem::is_directory(path, ec) && !ec) {
            std::filesystem::path absolutePath = std::filesystem::absolute(path, ec);
            return ec ? path : absolutePath.lexically_normal();
        }
    }
    return {};
}

std::string OpenFileDialog(const char* filter) {
#ifdef _WIN32
    OPENFILENAMEA ofn;
    CHAR szFile[260] = { 0 };
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = NULL;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = sizeof(szFile);
    ofn.lpstrFilter = filter;
    ofn.nFilterIndex = 1;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn) == TRUE) {
        return std::string(ofn.lpstrFile);
    }
#endif
    return "";
}


static std::string BrowseForFolderDialog(const char* title) {
#ifdef _WIN32
    BROWSEINFOA bi = {};
    bi.lpszTitle = title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
    if (!pidl) return "";
    CHAR path[MAX_PATH] = { 0 };
    std::string result;
    if (SHGetPathFromIDListA(pidl, path)) result = path;
    CoTaskMemFree(pidl);
    return result;
#else
    (void)title;
    return "";
#endif
}

static std::string MakeAssetId(const std::string& value) {
    std::string id;
    id.reserve(value.size());
    for (unsigned char c : value)
        id.push_back(std::isalnum(c) || c == '_' || c == '-' ? static_cast<char>(c) : '_');
    return id.empty() ? "asset" : id;
}

static std::string MakeUniqueTextureId(const Scene& scene, const std::string& requestedId) {
    const std::string base = MakeAssetId(requestedId);
    std::string id = base;
    for (unsigned int suffix = 2; scene.textures.count(id); ++suffix)
        id = base + "_" + std::to_string(suffix);
    return id;
}

static ImGuiKey scriptKeyToImGuiKey(std::string key) {
    for (char& c : key) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (key.size() == 1 && key[0] >= 'A' && key[0] <= 'Z')
        return static_cast<ImGuiKey>(ImGuiKey_A + key[0] - 'A');
    if (key.size() == 1 && key[0] >= '0' && key[0] <= '9')
        return static_cast<ImGuiKey>(ImGuiKey_0 + key[0] - '0');
    return ImGuiKey_None;
}

static Ray screenRay(float mx, float my, int w, int h, const Mat4& view, const Mat4& proj) {
    float nx = (2.0f * mx) / w - 1.0f;
    float ny = 1.0f - (2.0f * my) / h;
    float tanHalfFov = 1.0f / proj.m[5];
    float aspect     = proj.m[5] / proj.m[0];
    float vx = nx * tanHalfFov * aspect;
    float vy = ny * tanHalfFov;
    float vz = -1.0f;
    Vec3 dir(
        view.m[0]*vx + view.m[4]*vy + view.m[8]*vz,
        view.m[1]*vx + view.m[5]*vy + view.m[9]*vz,
        view.m[2]*vx + view.m[6]*vy + view.m[10]*vz);
    Vec3 pos(
        -(view.m[0]*view.m[12] + view.m[1]*view.m[13] + view.m[2]*view.m[14]),
        -(view.m[4]*view.m[12] + view.m[5]*view.m[13] + view.m[6]*view.m[14]),
        -(view.m[8]*view.m[12] + view.m[9]*view.m[13] + view.m[10]*view.m[14]));
    return { pos, normalize(dir) };
}

static bool rayPlaneY(const Ray& r, float py, Vec3& out) {
    if (std::fabs(r.dir.y) < 1e-6f) return false;
    float t = (py - r.origin.y) / r.dir.y;
    if (t < 0) return false;
    out = r.origin + r.dir * t;
    return true;
}

static bool rayAABB(const Ray& r, const Vec3& mn, const Vec3& mx, float& tOut) {
    float tmin = -1e30f, tmax = 1e30f;
    for (int i = 0; i < 3; ++i) {
        float o  = (i==0)?r.origin.x:(i==1)?r.origin.y:r.origin.z;
        float d  = (i==0)?r.dir.x   :(i==1)?r.dir.y   :r.dir.z;
        float lo = (i==0)?mn.x:(i==1)?mn.y:mn.z;
        float hi = (i==0)?mx.x:(i==1)?mx.y:mx.z;
        if (std::fabs(d) < 1e-8f) { if (o < lo || o > hi) return false; }
        else {
            float t1 = (lo - o) / d, t2 = (hi - o) / d;
            if (t1 > t2) std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax) return false;
        }
    }
    tOut = tmin;
    return tmax >= 0;
}

struct Camera {
    Vec3 pos{4.0f, 4.0f, 6.0f};
    float yaw = -33.7f;
    float pitch = -25.5f;
    float speed = 8.0f;

    Vec3 forward() const {
        float cy = std::cos(yaw * 3.14159265f / 180.0f);
        float sy = std::sin(yaw * 3.14159265f / 180.0f);
        float cp = std::cos(pitch * 3.14159265f / 180.0f);
        float sp = std::sin(pitch * 3.14159265f / 180.0f);
        return Vec3(sy * cp, sp, -cy * cp);
    }
    Vec3 right() const {
        return normalize(cross(forward(), Vec3(0, 1, 0)));
    }
    Vec3 up() const {
        return normalize(cross(right(), forward()));
    }
    Mat4 view() const {
        return Mat4::lookAt(pos, pos + forward(), Vec3(0, 1, 0));
    }
};

enum class PlaceMode { None, Cube, Sphere, Collider, PointLight, SpotLight, Sound, Text };
enum class GizmoMode { Move, Scale };
enum class GizmoAxis { None = -1, X = 0, Y = 1, Z = 2, Center = 3 };

struct GizmoDrag {
    bool      active = false;
    GizmoMode mode = GizmoMode::Move;
    int       axis = -1;              
    Vec3      startPos{0,0,0};
    Vec3      startSize{1,1,1};
    Vec3      planePoint{0,0,0};
    Vec3      planeNormal{0,0,1};
    Vec3      axisDir{1,0,0};
    Vec3      startHit{0,0,0};
    float     startAxisParam = 0.0f;
    ImVec2    startMouse{0,0};
    ImVec2    axisScreenDir{0,0};
    float     axisWorldPerPixel = 0.0f;
    bool      startHitValid = false;
    Vec3      gizmoRot{0,0,0};         
    bool      isLight = false;
    bool      isSound = false;
};

enum class ClipboardKind { None, Object, Light, Sound, Text };

struct Editor {
    Scene      scene;
    Camera     camera;
    Renderer   renderer;
    AudioSystem audio;

    PlaceMode   placeMode = PlaceMode::None;
    GizmoMode   gizmoMode = GizmoMode::Move;
    GizmoDrag   gizmoDrag;
    int         hoverAxis = -1;
    int         selectedObj   = -1;
    int         selectedLight = -1;
    int         selectedSound = -1;
    int         selectedText  = -1;
    std::string selectedMaterialId;

    std::string scriptText;
    bool        scriptRegen = false;
    std::vector<std::string> undoHistory;
    std::vector<std::string> redoHistory;
    std::string historySnapshot;
    bool historyInteractionActive = false;
    ClipboardKind clipboardKind = ClipboardKind::None;
    SceneObject clipboardObject;
    Light clipboardLight;
    SoundObject clipboardSound;
    TextObject clipboardText;
    int clipboardPasteCount = 0;

    void regenerate() { scriptText = scene.generateScript(); scriptRegen = true; }

    void resetHistory() {
        undoHistory.clear();
        redoHistory.clear();
        historySnapshot = scene.generateScript();
        historyInteractionActive = false;
    }

    void commitHistory() {
        const std::string current = scene.generateScript();
        if (current == historySnapshot) return;
        undoHistory.push_back(historySnapshot);
        if (undoHistory.size() > 128) undoHistory.erase(undoHistory.begin());
        redoHistory.clear();
        historySnapshot = current;
    }

    void updateHistory(bool interactionActive, bool recordChanges) {
        const std::string current = scene.generateScript();
        if (!interactionActive && !historyInteractionActive && !recordChanges) {
            historySnapshot = current;
            return;
        }
        if (interactionActive) {
            historyInteractionActive = true;
            return;
        }
        if (historyInteractionActive) {
            historyInteractionActive = false;
            commitHistory();
            return;
        }
        if (recordChanges) commitHistory();
    }

    void restoreHistory(const std::string& snapshot) {
        scene.loadScript(snapshot);
        renderer.reloadAssets(scene.models, scene.textures);
        selectedObj = -1;
        selectedLight = -1;
        selectedSound = -1; selectedText = -1;
        selectedMaterialId.clear();
        gizmoDrag.active = false;
        hoverAxis = -1;
        scriptText = snapshot;
        scriptRegen = true;
        historySnapshot = snapshot;
        historyInteractionActive = false;
    }

    void undo() {
        if (undoHistory.empty()) return;
        redoHistory.push_back(scene.generateScript());
        const std::string snapshot = undoHistory.back();
        undoHistory.pop_back();
        restoreHistory(snapshot);
    }

    void redo() {
        if (redoHistory.empty()) return;
        undoHistory.push_back(scene.generateScript());
        const std::string snapshot = redoHistory.back();
        redoHistory.pop_back();
        restoreHistory(snapshot);
    }
    
    void spawnAtCenter(PlaceMode mode) {
        Vec3 fwd = camera.forward();
        Vec3 spawnPos = camera.pos + fwd * 10.0f;
        if (fwd.y < -0.01f) {
            float t = -camera.pos.y / fwd.y;
            if (t > 0) spawnPos = camera.pos + fwd * t;
        }

        if (mode == PlaceMode::Cube) {
            spawnPos.y += 0.5f;
            selectedObj = scene.addObject(ObjType::Cube, spawnPos, {1,1,1}, {0.8f,0.6f,0.4f});
            selectedLight = -1;
            selectedSound = -1; selectedText = -1;
        } else if (mode == PlaceMode::Sphere) {
            spawnPos.y += 0.5f;
            selectedObj = scene.addObject(ObjType::Sphere, spawnPos, {1,1,1}, {0.4f,0.65f,0.9f});
            selectedLight = -1;
            selectedSound = -1; selectedText = -1;
        } else if (mode == PlaceMode::Collider) {
            selectedObj = scene.addObject(ObjType::Cube, spawnPos, {1,1,1}, {0.2f,0.8f,1.0f});
            scene.objects[selectedObj].collisionOnly = true;
            scene.objects[selectedObj].physicsEnabled = true;
            selectedLight = -1;
            selectedSound = -1; selectedText = -1;
        } else if (mode == PlaceMode::PointLight) {
            spawnPos.y += 2.5f;
            selectedLight = scene.addPointLight(spawnPos, {1,0.95f,0.85f}, 10.0f);
            selectedObj = -1;
            selectedSound = -1; selectedText = -1;
        } else if (mode == PlaceMode::SpotLight) {
            spawnPos.y += 3.5f;
            selectedLight = scene.addSpotLight(spawnPos, {0,-1,0}, {1,0.9f,0.7f}, 15.0f, 40.0f, 18.0f);
            selectedObj = -1;
            selectedSound = -1; selectedText = -1;
        } else if (mode == PlaceMode::Text) {
            spawnPos.y += 1.5f;
            const int added = scene.addText(spawnPos);
            if (added < 0) return;
            selectedText = added;
            selectedObj = -1;
            selectedLight = -1;
            selectedSound = -1;
        } else if (mode == PlaceMode::Sound) {
            const std::string path = OpenFileDialog(
                "Audio Files\0*.mp3;*.wav;*.ogg;*.flac\0MP3 Files\0*.mp3\0All Files\0*.*\0");
            if (!path.empty()) {
                selectedSound = scene.addSound(spawnPos, path);
                selectedObj = -1;
                selectedLight = -1;
                selectedText = -1;
                if (audio.ready()) audio.load(scene.sounds[selectedSound].name, path);
            }
        }
        regenerate();
    }
};

static std::string MakeUniqueMaterialId(const Scene& scene, const std::string& requestedId) {
    const std::string base = MakeAssetId(requestedId);
    std::string id = base;
    for (unsigned int suffix = 2; scene.materials.count(id); ++suffix)
        id = base + "_" + std::to_string(suffix);
    return id;
}


static bool MaterialTextureCombo(const char* label, std::string& textureId, const Scene& scene) {
    bool changed = false;
    const char* preview = textureId.empty() ? "<none>" : textureId.c_str();
    if (ImGui::BeginCombo(label, preview)) {
        if (ImGui::Selectable("<none>", textureId.empty())) {
            textureId.clear();
            changed = true;
        }
        for (const auto& [id, path] : scene.textures) {
            if (ImGui::Selectable(id.c_str(), textureId == id)) {
                textureId = id;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}


static bool ImportMaterialTexture(Scene& scene, Renderer& renderer, std::string& textureId,
                                  const std::string& suggestedName) {
    const std::string path =
        OpenFileDialog("Image Files\0*.png;*.jpg;*.jpeg;*.bmp;*.tga\0All Files\0*.*\0");
    if (path.empty()) return false;
    const std::string base = suggestedName.empty()
        ? std::filesystem::path(path).stem().string()
        : suggestedName;
    const std::string id = MakeUniqueTextureId(scene, base);
    if (!renderer.loadTextureFile(id, path)) return false;
    scene.textures[id] = path;
    textureId = id;
    return true;
}


static bool DrawMaterialEditor(Editor& ed, Material& material, const std::string& id) {
    bool changed = false;

    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        const float h = 28.0f;
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(32, 32, 36, 255), 4.0f);
        if (gIcons.material) {
            dl->AddImage((ImTextureID)(intptr_t)gIcons.material,
                         ImVec2(p.x + 9.0f, p.y + (h - 14.0f) * 0.5f),
                         ImVec2(p.x + 23.0f, p.y + (h + 14.0f) * 0.5f),
                         ImVec2(0, 0), ImVec2(1, 1), IM_COL32(208, 208, 214, 255));
        }
        if (gFontSemibold) ImGui::PushFont(gFontSemibold);
        dl->AddText(ImVec2(p.x + 30.0f, p.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
                    IM_COL32(228, 228, 233, 255), id.c_str());
        if (gFontSemibold) ImGui::PopFont();
        const ImVec2 swatchMin(p.x + w - 34.0f, p.y + 8.0f);
        const ImVec2 swatchMax(p.x + w - 10.0f, p.y + h - 8.0f);
        dl->AddRectFilled(swatchMin, swatchMax,
                          IM_COL32((int)(std::clamp(material.color.x, 0.0f, 1.0f) * 255.0f),
                                   (int)(std::clamp(material.color.y, 0.0f, 1.0f) * 255.0f),
                                   (int)(std::clamp(material.color.z, 0.0f, 1.0f) * 255.0f), 255),
                          2.0f);
        dl->AddRect(swatchMin, swatchMax, IM_COL32(220, 220, 226, 90), 2.0f);
        ImGui::Dummy(ImVec2(0, h + 2.0f));
    }

    changed |= ImGui::ColorEdit3("Base Color", &material.color.x);

    changed |= MaterialTextureCombo("Albedo Map", material.texId, ed.scene);
    if (ImGui::Button("Import Albedo Map", ImVec2(-1, 22))) {
        if (ImportMaterialTexture(ed.scene, ed.renderer, material.texId, id + "_albedo"))
            changed = true;
    }

    changed |= MaterialTextureCombo("Normal Map", material.normalTexId, ed.scene);
    if (ImGui::Button("Import Normal Map", ImVec2(-1, 22))) {
        if (ImportMaterialTexture(ed.scene, ed.renderer, material.normalTexId, id + "_normal"))
            changed = true;
    }

    changed |= ImGui::SliderFloat("Smoothness", &material.smoothness, 0.0f, 1.0f);
    changed |= ImGui::SliderFloat("Metallic", &material.metallic, 0.0f, 1.0f);
    changed |= ImGui::SliderFloat("Reflectivity", &material.reflectivity, 0.0f, 1.0f);
    changed |= ImGui::DragFloat("Tiling", &material.tiling, 0.05f, 0.0f, 64.0f, "%.2f");
    changed |= ImGui::Checkbox("Reflections", &material.ssr);
    return changed;
}



static constexpr float kLightGizmoIconHalf = 30.0f;


static Vec3 rotateEulerDeg(const Vec3& p, const Vec3& deg) {
    const float d2r = 3.14159265f / 180.0f;
    const float rx = deg.x * d2r, ry = deg.y * d2r, rz = deg.z * d2r;
    const float cx = std::cos(rx), sx = std::sin(rx);
    const float cy = std::cos(ry), sy = std::sin(ry);
    const float cz = std::cos(rz), sz = std::sin(rz);
    Vec3 r = p;
    r = Vec3(r.x, r.y * cx - r.z * sx, r.y * sx + r.z * cx);
    r = Vec3(r.x * cy + r.z * sy, r.y, -r.x * sy + r.z * cy);
    r = Vec3(r.x * cz - r.y * sz, r.x * sz + r.y * cz, r.z);
    return r;
}

static Vec3 gizmoAxisDir(int axis, const Vec3& rotation = Vec3(0, 0, 0)) {
    Vec3 dir = (axis == 0) ? Vec3(1, 0, 0) : (axis == 1) ? Vec3(0, 1, 0) : Vec3(0, 0, 1);
    if (rotation.x != 0.0f || rotation.y != 0.0f || rotation.z != 0.0f)
        dir = rotateEulerDeg(dir, rotation);
    return dir;
}

static Vec3 gizmoAxisColor(int axis) {
    if (axis == 0) return Vec3(0.93f, 0.28f, 0.32f);
    if (axis == 1) return Vec3(0.36f, 0.84f, 0.40f);
    return Vec3(0.28f, 0.56f, 0.98f);
}


static Mat4 alignYTo(const Vec3& dirIn) {
    Vec3 y = normalize(dirIn);
    if (length(y) < 1e-6f) y = Vec3(0, 1, 0);
    Vec3 reference = std::fabs(y.y) < 0.99f ? Vec3(0, 1, 0) : Vec3(1, 0, 0);
    Vec3 x = normalize(cross(reference, y));
    Vec3 z = cross(x, y);
    Mat4 r;
    r.m[0] = x.x; r.m[1] = x.y; r.m[2]  = x.z; r.m[3]  = 0;
    r.m[4] = y.x; r.m[5] = y.y; r.m[6]  = y.z; r.m[7]  = 0;
    r.m[8] = z.x; r.m[9] = z.y; r.m[10] = z.z; r.m[11] = 0;
    r.m[12] = 0;  r.m[13] = 0;  r.m[14] = 0;   r.m[15] = 1;
    return r;
}

static float gizmoWorldPerPixel(const Camera& camera, const Vec3& origin, const Mat4& proj, int viewportH) {
    const float dist = std::max(0.1f, length(origin - camera.pos));
    const float tanHalfFov = 1.0f / std::max(proj.m[5], 1e-5f);
    return (2.0f * tanHalfFov * dist) / (float)std::max(viewportH, 1);
}

static float gizmoLength(const Camera& camera, const Vec3& origin, const Mat4& proj, int viewportH) {
    return std::clamp(gizmoWorldPerPixel(camera, origin, proj, viewportH) * 92.0f, 0.05f, 2000.0f);
}

static bool projectToScreen(const Vec3& p, const Mat4& view, const Mat4& proj,
                            int w, int h, ImVec2& out) {
    const Vec4 clip = proj * (view * Vec4(p.x, p.y, p.z, 1.0f));
    if (clip.w <= 1e-4f) return false;
    const float inv = 1.0f / clip.w;
    out.x = (clip.x * inv * 0.5f + 0.5f) * (float)w;
    out.y = (1.0f - (clip.y * inv * 0.5f + 0.5f)) * (float)h;
    return true;
}

static ImFont* worldTextFont() { return gFontWorld ? gFontWorld : ImGui::GetFont(); }

// Axes and size of a text in world units. Matches the runtime: centred, one line.
static void worldTextFrame(const TextObject& t, const Camera& camera,
                           Vec3& right, Vec3& up, float& unit, float& width) {
    right = t.billboard ? camera.right() : rotateEulerDeg(Vec3(1, 0, 0), t.rot);
    up    = t.billboard ? camera.up()    : rotateEulerDeg(Vec3(0, 1, 0), t.rot);
    ImFont* font = worldTextFont();
    unit = t.size / font->FontSize;
    width = 0.0f;
    for (unsigned char c : t.text) width += font->GetCharAdvance(c < 127 ? c : '?');
}

static bool pickWorldText(const Ray& ray, const TextObject& t, const Camera& camera, float& dist) {
    if (!t.visible) return false;
    Vec3 right, up; float unit, width;
    worldTextFrame(t, camera, right, up, unit, width);
    const Vec3 n = cross(right, up);
    const float denom = dot(ray.dir, n);
    if (std::fabs(denom) < 1e-4f) return false;
    dist = dot(t.pos - ray.origin, n) / denom;
    if (dist <= 0.0f) return false;
    const Vec3 d = ray.origin + ray.dir * dist - t.pos;
    return std::fabs(dot(d, right)) <= width * unit * 0.5f && std::fabs(dot(d, up)) <= t.size * 0.5f;
}

// Overlay preview: each glyph is a textured quad projected into the viewport.
static void drawWorldTexts(const Scene& scene, const Camera& camera, int selected,
                           const Mat4& view, const Mat4& proj, ImVec2 origin, ImVec2 vpSize) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = worldTextFont();
    dl->PushClipRect(origin, ImVec2(origin.x + vpSize.x, origin.y + vpSize.y), true);
    std::vector<int> order;
    for (int i = 0; i < (int)scene.texts.size(); ++i) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        return length(scene.texts[a].pos - camera.pos) > length(scene.texts[b].pos - camera.pos);
    });
    for (int index : order) {
        const TextObject& t = scene.texts[index];
        if (!t.visible) continue;
        Vec3 right, up; float unit, width;
        worldTextFrame(t, camera, right, up, unit, width);
        if (!t.billboard && dot(camera.pos - t.pos, cross(right, up)) < 0.0f) right = right * -1.0f;

        auto project = [&](float x, float y, ImVec2& out) {
            const Vec3 p = t.pos + right * ((x - width * 0.5f) * unit)
                                 + up * ((font->FontSize * 0.5f - y) * unit);
            if (!projectToScreen(p, view, proj, (int)vpSize.x, (int)vpSize.y, out)) return false;
            out.x += origin.x; out.y += origin.y;
            return true;
        };
        // Same emission curve as composite.comp.
        const Vec3 glow = t.color * t.emission;
        const float hot = 0.2f * (std::max(glow.x - 1.0f, 0.0f) + std::max(glow.y - 1.0f, 0.0f) +
                                  std::max(glow.z - 1.0f, 0.0f));
        const ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(
            std::clamp(glow.x + hot, 0.0f, 1.0f), std::clamp(glow.y + hot, 0.0f, 1.0f),
            std::clamp(glow.z + hot, 0.0f, 1.0f), t.alpha));

        float pen = 0.0f;
        for (unsigned char c : t.text) {
            const ImFontGlyph* g = font->FindGlyph((ImWchar)(c < 127 ? c : '?'));
            if (!g) continue;
            ImVec2 a, b, cc, d;
            if (g->Visible &&
                project(pen + g->X0, g->Y0, a) && project(pen + g->X1, g->Y0, b) &&
                project(pen + g->X1, g->Y1, cc) && project(pen + g->X0, g->Y1, d))
                dl->AddImageQuad(ImGui::GetIO().Fonts->TexID, a, b, cc, d,
                                 ImVec2(g->U0, g->V0), ImVec2(g->U1, g->V0),
                                 ImVec2(g->U1, g->V1), ImVec2(g->U0, g->V1), col);
            pen += g->AdvanceX;
        }
        if (index == selected) {
            ImVec2 a, b, cc, d;
            if (project(0, 0, a) && project(width, 0, b) &&
                project(width, font->FontSize, cc) && project(0, font->FontSize, d))
                dl->AddQuad(a, b, cc, d, IM_COL32(255, 190, 60, 255), 1.5f);
        }
    }
    dl->PopClipRect();
}

static float distanceToSegment2D(const ImVec2& p, const ImVec2& a, const ImVec2& b) {
    const float abx = b.x - a.x, aby = b.y - a.y;
    const float len2 = abx*abx + aby*aby;
    float t = len2 > 1e-6f ? ((p.x - a.x)*abx + (p.y - a.y)*aby) / len2 : 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    const float cx = a.x + abx*t, cy = a.y + aby*t;
    const float dx = p.x - cx, dy = p.y - cy;
    return std::sqrt(dx*dx + dy*dy);
}

static bool rayPlanePoint(const Ray& r, const Vec3& planePoint, const Vec3& planeNormal, Vec3& out) {
    const float denom = dot(r.dir, planeNormal);
    if (std::fabs(denom) < 1e-6f) return false;
    const float t = dot(planePoint - r.origin, planeNormal) / denom;
    if (t < 0.0f) return false;
    out = r.origin + r.dir * t;
    return true;
}


static int pickGizmoAxis(const ImVec2& mouse, const Vec3& origin, GizmoMode mode,
                         const Camera& camera, const Mat4& view, const Mat4& proj,
                         int vpW, int vpH, const Vec3& rotation = Vec3(0, 0, 0)) {
    const float len = gizmoLength(camera, origin, proj, vpH);
    ImVec2 center;
    if (!projectToScreen(origin, view, proj, vpW, vpH, center)) return -1;

    const float centerRadius = 10.0f;
    if (std::fabs(mouse.x - center.x) < centerRadius &&
        std::fabs(mouse.y - center.y) < centerRadius)
        return (int)GizmoAxis::Center;

    int best = -1;
    float bestDist = 11.0f;
    for (int axis = 0; axis < 3; ++axis) {
        ImVec2 tip;
        if (!projectToScreen(origin + gizmoAxisDir(axis, rotation) * len, view, proj, vpW, vpH, tip))
            continue;
        const float d = distanceToSegment2D(mouse, center, tip);
        if (d < bestDist) { bestDist = d; best = axis; }
    }
    (void)mode;
    return best;
}

static void drawGizmo(Renderer& renderer, const Vec3& origin, GizmoMode mode,
                      int hoverAxis, int dragAxis, const Camera& camera,
                      const Mat4& proj, int vpH, const Vec3& rotation = Vec3(0, 0, 0)) {
    const float wpp = gizmoWorldPerPixel(camera, origin, proj, vpH);
    const float len = gizmoLength(camera, origin, proj, vpH);
    const float headLen = len * 0.22f;
    const float shaftLen = len - headLen;
    const float shaftRadius = std::max(wpp * 1.6f, len * 0.008f);
    const float headRadius = len * 0.055f;
    const float handleSize = std::max(wpp * 7.0f, len * 0.11f);

    renderer.setDepthTest(false);
    for (int axis = 0; axis < 3; ++axis) {
        const Vec3 dir = gizmoAxisDir(axis, rotation);
        const bool hot = (hoverAxis == axis || dragAxis == axis);
        Vec3 color = gizmoAxisColor(axis);
        if (hot) color = Vec3(std::min(1.0f, color.x + 0.35f),
                              std::min(1.0f, color.y + 0.35f),
                              std::min(1.0f, color.z + 0.35f));

        const Mat4 shaftModel = Mat4::translate(origin) * alignYTo(dir)
                              * Mat4::scale(Vec3(shaftRadius * 2.0f, shaftLen, shaftRadius * 2.0f));
        renderer.drawMeshUnlit("$gizmo_cylinder", shaftModel, color);

        if (mode == GizmoMode::Move) {
            const Mat4 coneModel = Mat4::translate(origin + dir * shaftLen) * alignYTo(dir)
                                 * Mat4::scale(Vec3(headRadius * 2.0f, headLen, headRadius * 2.0f));
            renderer.drawMeshUnlit("$gizmo_cone", coneModel, color);
        } else {
            const Mat4 handleModel = Mat4::translate(origin + dir * len)
                                   * Mat4::scale(Vec3(handleSize, handleSize, handleSize));
            renderer.drawMeshUnlit("cube", handleModel, color);
        }
    }

    
    const bool centerHot = (hoverAxis == (int)GizmoAxis::Center ||
                            dragAxis == (int)GizmoAxis::Center);
    const float centerSize = std::max(wpp * 4.5f, len * 0.075f);
    const Vec3 centerColor = centerHot ? Vec3(1.0f, 0.88f, 0.32f) : Vec3(0.82f, 0.85f, 0.92f);
    renderer.drawMeshUnlit("cube", Mat4::translate(origin) * Mat4::scale(Vec3(centerSize, centerSize, centerSize)), centerColor);
    renderer.setDepthTest(true);
}


static void objectLocalBounds(const Renderer& renderer, const SceneObject& o, Vec3& mn, Vec3& mx) {
    std::string meshId = "cube";
    if (!o.collisionOnly) {
        if (!o.modelId.empty()) meshId = o.modelId;
        else if (o.type == ObjType::Sphere) meshId = "sphere";
        else if (o.type == ObjType::Quad)   meshId = "quad";
    }
    if (!renderer.meshBounds(meshId, mn, mx)) {
        mn = Vec3(-0.5f, -0.5f, -0.5f);
        mx = Vec3( 0.5f,  0.5f,  0.5f);
    }
}


static void objectWorldAABB(const Renderer& renderer, const SceneObject& o, Vec3& mn, Vec3& mx) {
    const Mat4 model = modelMatrix(o);
    Vec3 localMin, localMax;
    objectLocalBounds(renderer, o, localMin, localMax);
    mn = Vec3( 1e30f,  1e30f,  1e30f);
    mx = Vec3(-1e30f, -1e30f, -1e30f);
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner((i & 1) ? localMax.x : localMin.x,
                          (i & 2) ? localMax.y : localMin.y,
                          (i & 4) ? localMax.z : localMin.z);
        const Vec3 p = transformPoint(model, corner);
        mn.x = std::min(mn.x, p.x); mn.y = std::min(mn.y, p.y); mn.z = std::min(mn.z, p.z);
        mx.x = std::max(mx.x, p.x); mx.y = std::max(mx.y, p.y); mx.z = std::max(mx.z, p.z);
    }
}


static void drawObjectOutline(Renderer& renderer, const SceneObject& o, const Vec3& color) {
    const Mat4 model = modelMatrix(o);
    Vec3 localMin, localMax;
    objectLocalBounds(renderer, o, localMin, localMax);
    Vec3 corners[8];
    for (int i = 0; i < 8; ++i) {
        corners[i] = transformPoint(model, Vec3((i & 1) ? localMax.x : localMin.x,
                                                (i & 2) ? localMax.y : localMin.y,
                                                (i & 4) ? localMax.z : localMin.z));
    }
    const int edges[12][2] = {{0,1},{1,3},{3,2},{2,0},{4,5},{5,7},{7,6},{6,4},
                              {0,4},{1,5},{2,6},{3,7}};
    std::vector<float> verts;
    verts.reserve(12 * 2 * 8);
    for (const auto& e : edges) {
        for (int k = 0; k < 2; ++k) {
            const Vec3& p = corners[e[k]];
            verts.insert(verts.end(), {p.x, p.y, p.z, 0, 1, 0, 0, 0});
        }
    }
    renderer.drawLineSegments(verts, color);
}

static const ImVec4 kAccent      = ImVec4(0.24f, 0.51f, 0.95f, 1.00f);
static const ImVec4 kAccentHover = ImVec4(0.33f, 0.60f, 1.00f, 1.00f);
static const ImVec4 kTextMuted   = ImVec4(0.55f, 0.55f, 0.55f, 1.00f);

static const ImU32 kAxisXCol = IM_COL32(198, 82, 114, 255);
static const ImU32 kAxisYCol = IM_COL32(122, 192, 74, 255);
static const ImU32 kAxisZCol = IM_COL32(74, 142, 220, 255);

static void ApplyLauraTheme() {
    ImGuiStyle& style = ImGui::GetStyle();
    ImVec4* c = style.Colors;

    c[ImGuiCol_Text]                  = ImVec4(0.87f, 0.87f, 0.88f, 1.00f);
    c[ImGuiCol_TextDisabled]          = ImVec4(0.48f, 0.48f, 0.50f, 1.00f);
    c[ImGuiCol_WindowBg]              = ImVec4(0.075f, 0.075f, 0.080f, 1.00f);
    c[ImGuiCol_ChildBg]               = ImVec4(0.106f, 0.106f, 0.112f, 1.00f);
    c[ImGuiCol_PopupBg]               = ImVec4(0.118f, 0.118f, 0.126f, 0.98f);
    c[ImGuiCol_Border]                = ImVec4(0.185f, 0.185f, 0.195f, 1.00f);
    c[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    c[ImGuiCol_FrameBg]               = ImVec4(0.142f, 0.142f, 0.150f, 1.00f);
    c[ImGuiCol_FrameBgHovered]        = ImVec4(0.180f, 0.180f, 0.190f, 1.00f);
    c[ImGuiCol_FrameBgActive]         = ImVec4(0.215f, 0.215f, 0.225f, 1.00f);
    c[ImGuiCol_TitleBg]               = ImVec4(0.065f, 0.065f, 0.070f, 1.00f);
    c[ImGuiCol_TitleBgActive]         = ImVec4(0.075f, 0.075f, 0.080f, 1.00f);
    c[ImGuiCol_MenuBarBg]             = ImVec4(0.075f, 0.075f, 0.080f, 1.00f);
    c[ImGuiCol_ScrollbarBg]           = ImVec4(0.090f, 0.090f, 0.096f, 1.00f);
    c[ImGuiCol_ScrollbarGrab]         = ImVec4(0.260f, 0.260f, 0.272f, 1.00f);
    c[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.330f, 0.330f, 0.345f, 1.00f);
    c[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.400f, 0.400f, 0.420f, 1.00f);
    c[ImGuiCol_Button]                = ImVec4(0.172f, 0.172f, 0.182f, 1.00f);
    c[ImGuiCol_ButtonHovered]         = ImVec4(0.225f, 0.225f, 0.238f, 1.00f);
    c[ImGuiCol_ButtonActive]          = ImVec4(0.270f, 0.270f, 0.285f, 1.00f);
    c[ImGuiCol_Header]                = ImVec4(0.205f, 0.205f, 0.218f, 1.00f);
    c[ImGuiCol_HeaderHovered]         = ImVec4(0.250f, 0.250f, 0.264f, 1.00f);
    c[ImGuiCol_HeaderActive]          = ImVec4(0.285f, 0.285f, 0.300f, 1.00f);
    c[ImGuiCol_Separator]             = ImVec4(0.185f, 0.185f, 0.195f, 1.00f);
    c[ImGuiCol_SeparatorHovered]      = kAccent;
    c[ImGuiCol_SeparatorActive]       = kAccentHover;
    c[ImGuiCol_Tab]                   = ImVec4(0.105f, 0.105f, 0.111f, 1.00f);
    c[ImGuiCol_TabHovered]            = ImVec4(0.160f, 0.160f, 0.170f, 1.00f);
    c[ImGuiCol_TabActive]             = ImVec4(0.140f, 0.140f, 0.148f, 1.00f);
    c[ImGuiCol_TabUnfocused]          = ImVec4(0.105f, 0.105f, 0.111f, 1.00f);
    c[ImGuiCol_TabUnfocusedActive]    = ImVec4(0.120f, 0.120f, 0.128f, 1.00f);
    c[ImGuiCol_TextSelectedBg]        = ImVec4(0.28f, 0.55f, 0.92f, 0.35f);
    c[ImGuiCol_DragDropTarget]        = kAccent;
    c[ImGuiCol_CheckMark]             = ImVec4(0.36f, 0.64f, 1.00f, 1.00f);
    c[ImGuiCol_SliderGrab]            = ImVec4(0.32f, 0.58f, 0.98f, 1.00f);
    c[ImGuiCol_SliderGrabActive]      = ImVec4(0.42f, 0.68f, 1.00f, 1.00f);
    c[ImGuiCol_NavHighlight]          = kAccent;

    style.WindowRounding    = 6.0f;
    style.ChildRounding     = 6.0f;
    style.FrameRounding     = 3.0f;
    style.PopupRounding     = 5.0f;
    style.ScrollbarRounding = 4.0f;
    style.GrabRounding      = 3.0f;
    style.TabRounding       = 0.0f;

    style.WindowBorderSize  = 0.0f;
    style.ChildBorderSize   = 1.0f;
    style.FrameBorderSize   = 0.0f;
    style.TabBorderSize     = 0.0f;
    style.PopupBorderSize   = 1.0f;

    style.WindowPadding     = ImVec2(10, 10);
    style.FramePadding      = ImVec2(8, 5);
    style.ItemSpacing       = ImVec2(8, 6);
    style.ItemInnerSpacing  = ImVec2(6, 4);
    style.CellPadding       = ImVec2(4, 3);
    style.IndentSpacing     = 18.0f;
    style.ScrollbarSize     = 10.0f;
    style.GrabMinSize       = 9.0f;
    style.WindowMenuButtonPosition = ImGuiDir_None;
}

static void DrawChevron(ImDrawList* dl, ImVec2 center, float size, bool down, ImU32 col) {
    if (down) {
        dl->AddTriangleFilled(ImVec2(center.x - size * 0.5f, center.y - size * 0.28f),
                              ImVec2(center.x + size * 0.5f, center.y - size * 0.28f),
                              ImVec2(center.x, center.y + size * 0.36f), col);
    } else {
        dl->AddTriangleFilled(ImVec2(center.x - size * 0.28f, center.y - size * 0.5f),
                              ImVec2(center.x - size * 0.28f, center.y + size * 0.5f),
                              ImVec2(center.x + size * 0.38f, center.y), col);
    }
}

static void DrawPlayGlyph(ImVec2 pos, float size, ImU32 col) {
    ImGui::GetWindowDrawList()->AddTriangleFilled(
        ImVec2(pos.x + size * 0.30f, pos.y + size * 0.22f),
        ImVec2(pos.x + size * 0.30f, pos.y + size * 0.78f),
        ImVec2(pos.x + size * 0.76f, pos.y + size * 0.50f), col);
}

static void DrawFolderIcon(ImDrawList* dl, ImVec2 pos, float size, ImU32 col) {
    dl->AddRectFilled(ImVec2(pos.x, pos.y + size * 0.2f), ImVec2(pos.x + size * 0.5f, pos.y + size * 0.4f), col, 1.0f);
    dl->AddRectFilled(ImVec2(pos.x, pos.y + size * 0.3f), ImVec2(pos.x + size, pos.y + size * 0.8f), col, 1.5f);
}

static void DrawTrashIcon(ImDrawList* dl, ImVec2 pos, float size, ImU32 col) {
    dl->AddRectFilled(ImVec2(pos.x + size * 0.16f, pos.y + size * 0.12f),
                      ImVec2(pos.x + size * 0.84f, pos.y + size * 0.25f), col, 1.0f);
    dl->AddRectFilled(ImVec2(pos.x + size * 0.38f, pos.y + size * 0.03f),
                      ImVec2(pos.x + size * 0.62f, pos.y + size * 0.12f), col, 1.0f);
    dl->AddRectFilled(ImVec2(pos.x + size * 0.23f, pos.y + size * 0.30f),
                      ImVec2(pos.x + size * 0.77f, pos.y + size * 0.93f), col, 1.0f);
    const ImU32 cut = IM_COL32(52, 52, 52, 255);
    dl->AddLine(ImVec2(pos.x + size * 0.42f, pos.y + size * 0.40f),
                ImVec2(pos.x + size * 0.42f, pos.y + size * 0.82f), cut, 1.2f);
    dl->AddLine(ImVec2(pos.x + size * 0.58f, pos.y + size * 0.40f),
                ImVec2(pos.x + size * 0.58f, pos.y + size * 0.82f), cut, 1.2f);
}

static void DrawComponentGlyph(ImDrawList* dl, ImVec2 c, int kind, ImU32 col) {
    if (kind == 0) {
        dl->AddLine(ImVec2(c.x - 5, c.y), ImVec2(c.x + 5, c.y), col, 1.3f);
        dl->AddLine(ImVec2(c.x, c.y - 5), ImVec2(c.x, c.y + 5), col, 1.3f);
        dl->AddTriangleFilled(ImVec2(c.x + 6, c.y), ImVec2(c.x + 3, c.y - 2), ImVec2(c.x + 3, c.y + 2), col);
        dl->AddTriangleFilled(ImVec2(c.x - 6, c.y), ImVec2(c.x - 3, c.y - 2), ImVec2(c.x - 3, c.y + 2), col);
        dl->AddTriangleFilled(ImVec2(c.x, c.y - 6), ImVec2(c.x - 2, c.y - 3), ImVec2(c.x + 2, c.y - 3), col);
        dl->AddTriangleFilled(ImVec2(c.x, c.y + 6), ImVec2(c.x - 2, c.y + 3), ImVec2(c.x + 2, c.y + 3), col);
    } else if (kind == 1) {
        dl->AddCircle(c, 5.0f, col, 14, 1.2f);
        dl->AddCircleFilled(ImVec2(c.x + 1.4f, c.y - 1.4f), 1.8f, col);
    } else if (kind == 2) {
        dl->AddCircle(c, 5.0f, col, 14, 1.2f);
        dl->AddLine(ImVec2(c.x - 4.3f, c.y + 1.6f), ImVec2(c.x + 4.3f, c.y + 1.6f), col, 1.0f);
    } else if (kind == 3) {
        dl->AddRect(ImVec2(c.x - 4.5f, c.y - 4.5f), ImVec2(c.x + 4.5f, c.y + 4.5f), col, 1.0f, 0, 1.2f);
        dl->AddCircleFilled(c, 1.9f, col);
    } else if (kind == 4) {
        dl->AddCircle(c, 3.6f, col, 12, 1.2f);
        for (int i = 0; i < 8; ++i) {
            const float a = (float)i * 3.14159265f * 0.25f;
            dl->AddLine(ImVec2(c.x + std::cos(a) * 5.2f, c.y + std::sin(a) * 5.2f),
                        ImVec2(c.x + std::cos(a) * 6.6f, c.y + std::sin(a) * 6.6f), col, 1.1f);
        }
    } else {
        dl->AddRect(ImVec2(c.x - 4.5f, c.y - 4.5f), ImVec2(c.x + 4.5f, c.y + 4.5f), col, 1.0f, 0, 1.2f);
    }
}

static void DrawAssetGlyph(ImDrawList* dl, ImVec2 c, float size, bool folder,
                           const std::string& ext, ImU32 col) {
    const bool image = (ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
                        ext == ".bmp" || ext == ".tga" || ext == ".hdr");
    const bool model = (ext == ".obj" || ext == ".fbx");
    if (folder) {
        dl->AddRectFilled(ImVec2(c.x - size * 0.5f, c.y - size * 0.32f),
                          ImVec2(c.x - size * 0.05f, c.y - size * 0.14f), col, 1.0f);
        dl->AddRectFilled(ImVec2(c.x - size * 0.5f, c.y - size * 0.20f),
                          ImVec2(c.x + size * 0.5f, c.y + size * 0.38f), col, 2.0f);
    } else if (image) {
        dl->AddRect(ImVec2(c.x - size * 0.42f, c.y - size * 0.32f),
                    ImVec2(c.x + size * 0.42f, c.y + size * 0.32f), col, 2.0f, 0, 1.4f);
        dl->AddCircleFilled(ImVec2(c.x + size * 0.15f, c.y - size * 0.12f), size * 0.075f, col);
        dl->AddTriangleFilled(ImVec2(c.x - size * 0.34f, c.y + size * 0.26f),
                              ImVec2(c.x - size * 0.02f, c.y - size * 0.05f),
                              ImVec2(c.x + size * 0.30f, c.y + size * 0.26f), col);
    } else if (model) {
        dl->AddRect(ImVec2(c.x - size * 0.34f, c.y - size * 0.30f),
                    ImVec2(c.x + size * 0.34f, c.y + size * 0.34f), col, 1.5f, 0, 1.4f);
        dl->AddLine(ImVec2(c.x - size * 0.34f, c.y - size * 0.30f), ImVec2(c.x, c.y - size * 0.06f), col, 1.2f);
        dl->AddLine(ImVec2(c.x + size * 0.34f, c.y - size * 0.30f), ImVec2(c.x, c.y - size * 0.06f), col, 1.2f);
        dl->AddLine(ImVec2(c.x, c.y - size * 0.06f), ImVec2(c.x, c.y + size * 0.34f), col, 1.0f);
    } else {
        dl->AddRect(ImVec2(c.x - size * 0.32f, c.y - size * 0.36f),
                    ImVec2(c.x + size * 0.32f, c.y + size * 0.36f), col, 2.0f, 0, 1.3f);
        dl->AddLine(ImVec2(c.x - size * 0.18f, c.y - size * 0.08f),
                    ImVec2(c.x + size * 0.18f, c.y - size * 0.08f), col, 1.2f);
        dl->AddLine(ImVec2(c.x - size * 0.18f, c.y + size * 0.08f),
                    ImVec2(c.x + size * 0.18f, c.y + size * 0.08f), col, 1.2f);
    }
}

static std::string EllipsizeText(const std::string& text, float maxWidth) {
    if (ImGui::CalcTextSize(text.c_str()).x <= maxWidth) return text;
    std::string result = text;
    const char* suffix = "...";
    while (!result.empty() && ImGui::CalcTextSize((result + suffix).c_str()).x > maxWidth)
        result.pop_back();
    return result + suffix;
}

static const float kTitleBarHeight = 32.0f;
static const ImVec4 kTitleBarBg = ImVec4(0.075f, 0.075f, 0.075f, 1.0f);

static void DrawMinimizeGlyph(ImDrawList* dl, ImVec2 c, ImU32 col) {
    dl->AddLine(ImVec2(c.x - 5.0f, c.y + 0.5f), ImVec2(c.x + 5.0f, c.y + 0.5f), col, 1.0f);
}

static void DrawMaximizeGlyph(ImDrawList* dl, ImVec2 c, ImU32 col, bool restore, ImU32 bg) {
    if (!restore) {
        dl->AddRect(ImVec2(c.x - 5.0f, c.y - 5.0f), ImVec2(c.x + 5.0f, c.y + 5.0f),
                    col, 0.0f, 0, 1.0f);
    } else {
        dl->AddRect(ImVec2(c.x - 1.5f, c.y - 5.5f), ImVec2(c.x + 5.5f, c.y + 1.5f),
                    col, 0.0f, 0, 1.0f);
        dl->AddRectFilled(ImVec2(c.x - 5.0f, c.y - 1.5f), ImVec2(c.x + 2.0f, c.y + 5.5f), bg);
        dl->AddRect(ImVec2(c.x - 5.5f, c.y - 1.0f), ImVec2(c.x + 1.5f, c.y + 5.5f),
                    col, 0.0f, 0, 1.0f);
    }
}

static void DrawCloseGlyph(ImDrawList* dl, ImVec2 c, ImU32 col) {
    dl->AddLine(ImVec2(c.x - 4.5f, c.y - 4.5f), ImVec2(c.x + 4.5f, c.y + 4.5f), col, 1.1f);
    dl->AddLine(ImVec2(c.x + 4.5f, c.y - 4.5f), ImVec2(c.x - 4.5f, c.y + 4.5f), col, 1.1f);
}

static bool TitleBarButton(const char* id, float w, float h, bool closeStyle) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          closeStyle ? ImVec4(0.72f, 0.18f, 0.18f, 1.0f) : ImVec4(1, 1, 1, 0.08f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                          closeStyle ? ImVec4(0.60f, 0.12f, 0.12f, 1.0f) : ImVec4(1, 1, 1, 0.14f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    const bool pressed = ImGui::Button(id, ImVec2(w, h));
    ImGui::PopStyleColor(4);
    return pressed;
}




template <typename MenuFn>
static void DrawAppTitleBar(GLFWwindow* win, GLuint iconTex, const std::string& projectName,
                            bool showPerf, MenuFn&& drawMenus) {
    ImGuiIO& io = ImGui::GetIO();
    const float barH = kTitleBarHeight;
    const float padY = std::max(0.0f, (barH - ImGui::GetFontSize()) * 0.5f);

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, barH));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kTitleBarBg);
    ImGui::PushStyleColor(ImGuiCol_MenuBarBg, kTitleBarBg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(9.0f, padY));
    ImGui::Begin("##appTitleBar", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                 ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_MenuBar);

    const ImVec2 barPos = ImGui::GetWindowPos();
    const float barW = ImGui::GetWindowWidth();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float btnW = 46.0f;
    const bool maximized = glfwGetWindowAttrib(win, GLFW_MAXIMIZED) != 0;

    char fpsLabel[32];
    std::snprintf(fpsLabel, sizeof(fpsLabel), "%.0f FPS", io.Framerate);
    const float fpsW = ImGui::CalcTextSize(fpsLabel).x;

    const float rightClusterW = btnW * 3.0f;
    const float fpsPillW = fpsW + 26.0f;
    const float fpsX = barW - rightClusterW - 12.0f - fpsPillW;
    const float playW = 26.0f;
    const float playX = fpsX - 10.0f - playW;
    const float rightStart = showPerf ? playX : (barW - rightClusterW);

    float menuRight = 0.0f;

    if (ImGui::BeginMenuBar()) {
        const float iconSize = 18.0f;
        const ImVec2 iconMin(barPos.x + 12.0f, barPos.y + (barH - iconSize) * 0.5f);
        if (iconTex) {
            dl->AddImage((ImTextureID)(intptr_t)iconTex, iconMin,
                         ImVec2(iconMin.x + iconSize, iconMin.y + iconSize),
                         ImVec2(0, 0), ImVec2(1, 1), IM_COL32(220, 220, 220, 255));
        } else {
            dl->AddCircleFilled(ImVec2(iconMin.x + iconSize * 0.5f, iconMin.y + iconSize * 0.5f),
                                iconSize * 0.34f, IM_COL32(210, 210, 210, 255), 12);
        }

        ImGui::SetCursorPosX(iconMin.x - barPos.x + iconSize + 14.0f);
        drawMenus();
        menuRight = ImGui::GetCursorScreenPos().x - barPos.x;

        const float maxLabelW = std::min(barW * 0.40f, rightStart - menuRight - 24.0f);
        if (maxLabelW > 24.0f) {
            const std::string label = EllipsizeText(projectName, maxLabelW);
            const ImVec2 labelSize = ImGui::CalcTextSize(label.c_str());
            float labelX = std::floor((barW - labelSize.x) * 0.5f);
            labelX = std::max(labelX, menuRight + 10.0f);
            ImGui::SetCursorScreenPos(ImVec2(barPos.x + labelX,
                                             barPos.y + (barH - labelSize.y) * 0.5f - padY));
            if (gFontSemibold) ImGui::PushFont(gFontSemibold);
            ImGui::TextColored(ImVec4(0.80f, 0.80f, 0.82f, 1.0f), "%s", label.c_str());
            if (gFontSemibold) ImGui::PopFont();
        }

        if (showPerf) {
            ImGui::SetCursorScreenPos(ImVec2(barPos.x + playX,
                                             barPos.y + (barH - playW) * 0.5f));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
            ImGui::InvisibleButton("##simulate", ImVec2(playW, playW));
            const ImVec2 pmin = ImGui::GetItemRectMin();
            const ImVec2 pmax = ImGui::GetItemRectMax();
            const ImVec2 pc((pmin.x + pmax.x) * 0.5f, (pmin.y + pmax.y) * 0.5f);
            if (ImGui::IsItemHovered()) {
                dl->AddCircleFilled(pc, playW * 0.5f, IM_COL32(255, 255, 255, 18), 20);
                ImGui::SetTooltip("Simulate scene");
            }
            const float iconSize = 16.0f;
            if (gIcons.play) {
                dl->AddImage((ImTextureID)(intptr_t)gIcons.play,
                             ImVec2(pc.x - iconSize * 0.5f, pc.y - iconSize * 0.5f),
                             ImVec2(pc.x + iconSize * 0.5f, pc.y + iconSize * 0.5f),
                             ImVec2(0, 0), ImVec2(1, 1), IM_COL32(224, 224, 228, 255));
            } else {
                DrawPlayGlyph(ImVec2(pc.x - iconSize * 0.5f, pc.y - iconSize * 0.5f),
                              iconSize, IM_COL32(224, 224, 228, 255));
            }
            ImGui::PopStyleVar();

            const float pillH = 18.0f;
            const ImVec2 pillMin(barPos.x + fpsX, barPos.y + (barH - pillH) * 0.5f);
            dl->AddRectFilled(pillMin, ImVec2(pillMin.x + fpsPillW, pillMin.y + pillH),
                              IM_COL32(255, 255, 255, 14), 9.0f);
            dl->AddCircleFilled(ImVec2(pillMin.x + 10.0f, pillMin.y + pillH * 0.5f), 2.6f,
                                IM_COL32(118, 196, 120, 255), 12);
            ImGui::SetCursorScreenPos(ImVec2(pillMin.x + 17.0f,
                                             pillMin.y + (pillH - ImGui::GetTextLineHeight()) * 0.5f - padY));
            ImGui::TextColored(ImVec4(0.66f, 0.66f, 0.70f, 1.0f), "%s", fpsLabel);
        }

        ImGui::SetCursorScreenPos(ImVec2(barPos.x + barW - btnW * 3.0f, barPos.y));
        if (TitleBarButton("##minimize", btnW, barH, false)) glfwIconifyWindow(win);
        {
            const ImVec2 a = ImGui::GetItemRectMin();
            const ImVec2 b = ImGui::GetItemRectMax();
            DrawMinimizeGlyph(dl, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f),
                              IM_COL32(205, 205, 205, 255));
        }

        ImGui::SetCursorScreenPos(ImVec2(barPos.x + barW - btnW * 2.0f, barPos.y));
        if (TitleBarButton("##maximize", btnW, barH, false)) {
            if (maximized) glfwRestoreWindow(win);
            else glfwMaximizeWindow(win);
        }
        {
            const ImVec2 a = ImGui::GetItemRectMin();
            const ImVec2 b = ImGui::GetItemRectMax();
            DrawMaximizeGlyph(dl, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f),
                              IM_COL32(205, 205, 205, 255), maximized,
                              IM_COL32(19, 19, 19, 255));
        }

        ImGui::SetCursorScreenPos(ImVec2(barPos.x + barW - btnW, barPos.y));
        if (TitleBarButton("##close", btnW, barH, true)) glfwSetWindowShouldClose(win, GLFW_TRUE);
        {
            const ImVec2 a = ImGui::GetItemRectMin();
            const ImVec2 b = ImGui::GetItemRectMax();
            DrawCloseGlyph(dl, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f),
                           IM_COL32(225, 225, 225, 255));
        }

        dl->AddLine(ImVec2(barPos.x, barPos.y + barH - 0.5f),
                    ImVec2(barPos.x + barW, barPos.y + barH - 0.5f),
                    IM_COL32(0, 0, 0, 255), 1.0f);

        ImGui::EndMenuBar();
    }

    static bool dragging = false;
    static ImVec2 dragStartCursor;
    static ImVec2 dragStartWindow;

    const ImVec2 barMax(barPos.x + barW, barPos.y + barH);
    const ImVec2 mouse = io.MousePos;
    const bool inResizeBorder = mouse.y < barPos.y + 5.0f ||
                                mouse.x < barPos.x + 5.0f ||
                                mouse.x > barMax.x - 5.0f;
    const bool barHovered = ImGui::IsMouseHoveringRect(barPos, barMax, false) &&
                            !ImGui::IsAnyItemHovered() && !inResizeBorder;


    if (!dragging && barHovered && ImGui::IsMouseClicked(0)) {
        if (ImGui::IsMouseDoubleClicked(0)) {
            if (maximized) glfwRestoreWindow(win);
            else glfwMaximizeWindow(win);
        } else if (!maximized) {
            double cx = 0.0, cy = 0.0;
            glfwGetCursorPos(win, &cx, &cy);
            int wx = 0, wy = 0;
            glfwGetWindowPos(win, &wx, &wy);
            dragging = true;
            dragStartCursor = ImVec2((float)(wx + cx), (float)(wy + cy));
            dragStartWindow = ImVec2((float)wx, (float)wy);
        }
    }

    if (dragging) {
        if (!ImGui::IsMouseDown(0)) {
            dragging = false;
        } else {
            double cx = 0.0, cy = 0.0;
            glfwGetCursorPos(win, &cx, &cy);
            int wx = 0, wy = 0;
            glfwGetWindowPos(win, &wx, &wy);
            const float dx = (float)(wx + cx) - dragStartCursor.x;
            const float dy = (float)(wy + cy) - dragStartCursor.y;
            glfwSetWindowPos(win, (int)(dragStartWindow.x + dx),
                             (int)(dragStartWindow.y + dy));
        }
    }

    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
}


static void HandleWindowBorderResize(GLFWwindow* win) {
    static bool active = false;
    static int activeEdge = 0;
    static int startX = 0, startY = 0, startW = 0, startH = 0;
    static double startCursorX = 0.0, startCursorY = 0.0;

    if (glfwGetWindowAttrib(win, GLFW_MAXIMIZED) != 0) {
        active = false;
        return;
    }

    int ww = 0, wh = 0, wx = 0, wy = 0;
    glfwGetWindowSize(win, &ww, &wh);
    glfwGetWindowPos(win, &wx, &wy);
    double cx = 0.0, cy = 0.0;
    glfwGetCursorPos(win, &cx, &cy);

    const float edgeSize = 5.0f;
    int edge = 0;
    if (cx >= 0.0 && cy >= 0.0 && cx < (double)ww && cy < (double)wh) {
        if (cx <= edgeSize) edge |= 1;
        if (cx >= (double)ww - edgeSize) edge |= 2;
        if (cy <= edgeSize) edge |= 4;
        if (cy >= (double)wh - edgeSize) edge |= 8;
    }

    if (!active) {
        const bool popupOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId |
                                                     ImGuiPopupFlags_AnyPopupLevel);
        if (edge != 0 && ImGui::IsMouseClicked(0) && !ImGui::IsAnyItemHovered() && !popupOpen) {
            active = true;
            activeEdge = edge;
            startX = wx;
            startY = wy;
            startW = ww;
            startH = wh;
            startCursorX = wx + cx;
            startCursorY = wy + cy;
        }
    }

    if (active) {
        if (!ImGui::IsMouseDown(0)) {
            active = false;
        } else {
            const int dx = (int)std::lround((wx + cx) - startCursorX);
            const int dy = (int)std::lround((wy + cy) - startCursorY);
            const int minW = 720, minH = 480;
            int nx = startX, ny = startY, nw = startW, nh = startH;

            if (activeEdge & 2) nw = startW + dx;
            if (activeEdge & 1) { nw = startW - dx; nx = startX + dx; }
            if (activeEdge & 8) nh = startH + dy;
            if (activeEdge & 4) { nh = startH - dy; ny = startY + dy; }
            if (nw < minW) { if (activeEdge & 1) nx = startX + (startW - minW); nw = minW; }
            if (nh < minH) { if (activeEdge & 4) ny = startY + (startH - minH); nh = minH; }

            glfwSetWindowSize(win, nw, nh);
            glfwSetWindowPos(win, nx, ny);
        }
    }

    if (!active && edge != 0) {
        const bool left = (edge & 1) != 0, right = (edge & 2) != 0;
        const bool top = (edge & 4) != 0, bottom = (edge & 8) != 0;
        ImGuiMouseCursor cursor = ImGuiMouseCursor_ResizeEW;
        if ((left && top) || (right && bottom)) cursor = ImGuiMouseCursor_ResizeNWSE;
        else if ((right && top) || (left && bottom)) cursor = ImGuiMouseCursor_ResizeNESW;
        else if (top || bottom) cursor = ImGuiMouseCursor_ResizeNS;
        ImGui::SetMouseCursor(cursor);
    }
}

struct PanelTabDef {
    const char* label;
    GLuint icon;
};

static int PanelHeader(const PanelTabDef* tabs, int count, int active) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wp = ImGui::GetWindowPos();
    const float ww = ImGui::GetWindowWidth();
    const float h = 32.0f;

    dl->AddRectFilled(wp, ImVec2(wp.x + ww, wp.y + h), IM_COL32(24, 24, 26, 255),
                      6.0f, ImDrawFlags_RoundCornersTop);
    dl->AddLine(ImVec2(wp.x, wp.y + h - 0.5f), ImVec2(wp.x + ww, wp.y + h - 0.5f),
                IM_COL32(14, 14, 15, 255), 1.0f);

    int clickedTab = -1;
    float x = wp.x + 6.0f;
    for (int i = 0; i < count; ++i) {
        const float textW = ImGui::CalcTextSize(tabs[i].label).x;
        const float tabW = 13.0f + (tabs[i].icon ? 20.0f : 0.0f) + textW + 13.0f;
        const ImVec2 tmin(x, wp.y);
        const ImVec2 tmax(x + tabW, wp.y + h);
        const bool hovered = ImGui::IsMouseHoveringRect(tmin, tmax) && ImGui::IsWindowHovered();
        const bool isActive = (i == active);

        if (isActive) {
            dl->AddRectFilled(ImVec2(tmin.x + 2.0f, wp.y + 6.0f),
                              ImVec2(tmax.x - 2.0f, wp.y + h),
                              IM_COL32(34, 34, 37, 255), 5.0f, ImDrawFlags_RoundCornersTop);
            dl->AddRectFilled(ImVec2(tmin.x + 11.0f, wp.y + h - 2.0f),
                              ImVec2(tmax.x - 11.0f, wp.y + h),
                              ImGui::GetColorU32(kAccent), 1.0f);
        } else if (hovered) {
            dl->AddRectFilled(ImVec2(tmin.x + 2.0f, wp.y + 6.0f),
                              ImVec2(tmax.x - 2.0f, wp.y + h),
                              IM_COL32(29, 29, 32, 255), 5.0f, ImDrawFlags_RoundCornersTop);
        }

        const float iconSize = 14.0f;
        float textX = tmin.x + 13.0f;
        if (tabs[i].icon) {
            const float iy = wp.y + (h - iconSize) * 0.5f;
            dl->AddImage((ImTextureID)(intptr_t)tabs[i].icon,
                         ImVec2(textX, iy), ImVec2(textX + iconSize, iy + iconSize),
                         ImVec2(0, 0), ImVec2(1, 1),
                         isActive ? IM_COL32(232, 232, 236, 255)
                                  : IM_COL32(148, 148, 154, 255));
            textX += iconSize + 6.0f;
        }
        if (gFontSemibold) ImGui::PushFont(gFontSemibold);
        const ImU32 textCol = isActive ? IM_COL32(233, 233, 237, 255)
                                       : IM_COL32(142, 142, 148, 255);
        dl->AddText(ImVec2(textX, wp.y + (h - ImGui::GetTextLineHeight()) * 0.5f + 1.0f),
                    textCol, tabs[i].label);
        if (gFontSemibold) ImGui::PopFont();

        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            clickedTab = i;
        x += tabW;
    }

    ImGui::SetCursorScreenPos(ImVec2(wp.x, wp.y + h));
    return clickedTab;
}

static bool ComponentHeader(const char* label, bool* open, int glyph, GLuint icon = 0) {
    ImGui::PushID(label);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = 26.0f;

    ImGui::InvisibleButton("##comp", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked()) *open = !*open;

    const ImU32 bg = hovered ? IM_COL32(48, 48, 52, 255) : IM_COL32(40, 40, 44, 255);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), bg, 4.0f);
    dl->AddRectFilled(p, ImVec2(p.x + 2.0f, p.y + h),
                      *open ? ImGui::GetColorU32(kAccent) : IM_COL32(70, 70, 76, 255), 1.0f);

    DrawChevron(dl, ImVec2(p.x + 14.0f, p.y + h * 0.5f), 8.0f, *open,
                IM_COL32(178, 178, 184, 255));

    const float iconSize = 14.0f;
    const float iconX = p.x + 25.0f;
    const float iconY = p.y + (h - iconSize) * 0.5f;
    if (icon) {
        dl->AddImage((ImTextureID)(intptr_t)icon, ImVec2(iconX, iconY),
                     ImVec2(iconX + iconSize, iconY + iconSize), ImVec2(0, 0), ImVec2(1, 1),
                     IM_COL32(206, 206, 212, 255));
    } else {
        DrawComponentGlyph(dl, ImVec2(iconX + iconSize * 0.5f, p.y + h * 0.5f), glyph,
                           IM_COL32(201, 201, 207, 255));
    }

    if (gFontSemibold) ImGui::PushFont(gFontSemibold);
    dl->AddText(ImVec2(iconX + iconSize + 8.0f, p.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
                IM_COL32(228, 228, 233, 255), label);
    if (gFontSemibold) ImGui::PopFont();

    ImGui::PopID();
    return *open;
}



static bool IconTextButton(const char* id, GLuint icon, const char* label, ImVec2 size,
                           bool accent = false) {
    ImGui::PushID(id);
    const bool pressed = ImGui::InvisibleButton("##iconBtn", size);
    const ImVec2 p = ImGui::GetItemRectMin();
    const ImVec2 pMax = ImGui::GetItemRectMax();
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    ImU32 bg = accent
        ? (held ? IM_COL32(31, 82, 158, 255) : hovered ? IM_COL32(51, 107, 194, 255)
                                                       : IM_COL32(43, 94, 172, 255))
        : (held ? IM_COL32(78, 78, 84, 255) : hovered ? IM_COL32(64, 64, 70, 255)
                                                      : IM_COL32(50, 50, 55, 255));
    dl->AddRectFilled(p, pMax, bg, 4.0f);
    if (accent && hovered)
        dl->AddRect(p, pMax, IM_COL32(110, 160, 235, 255), 4.0f);

    const float width = pMax.x - p.x;
    const float height = pMax.y - p.y;
    const float iconSize = icon ? 13.0f : 0.0f;
    const float gap = icon ? 7.0f : 0.0f;
    const float textW = ImGui::CalcTextSize(label).x;
    const float contentW = iconSize + gap + textW;
    const float startX = p.x + std::max(8.0f, (width - contentW) * 0.5f);
    const float midY = p.y + height * 0.5f;
    if (icon) {
        const ImU32 iconCol = accent ? IM_COL32(255, 255, 255, 245)
                                     : IM_COL32(212, 212, 218, 255);
        const ImVec2 iconCenter(startX + iconSize * 0.5f, midY);
        if (icon == gIcons.plus && gIcons.plus) {
            dl->AddLine(ImVec2(iconCenter.x - 4.5f, iconCenter.y),
                        ImVec2(iconCenter.x + 4.5f, iconCenter.y), iconCol, 1.5f);
            dl->AddLine(ImVec2(iconCenter.x, iconCenter.y - 4.5f),
                        ImVec2(iconCenter.x, iconCenter.y + 4.5f), iconCol, 1.5f);
        } else {
            dl->AddImage((ImTextureID)(intptr_t)icon,
                         ImVec2(startX, midY - iconSize * 0.5f),
                         ImVec2(startX + iconSize, midY + iconSize * 0.5f),
                         ImVec2(0, 0), ImVec2(1, 1), iconCol);
        }
    }
    dl->AddText(ImVec2(startX + iconSize + gap, midY - ImGui::GetTextLineHeight() * 0.5f),
                accent ? IM_COL32(255, 255, 255, 255) : IM_COL32(216, 216, 222, 255), label);

    ImGui::PopID();
    return pressed;
}

static void DrawSpeakerIcon(ImDrawList* dl, ImVec2 c, float size, ImU32 col) {
    const float s = size * 0.5f;
    ImVec2 body[4] = {
        ImVec2(c.x - s * 0.82f, c.y - s * 0.24f),
        ImVec2(c.x - s * 0.46f, c.y - s * 0.24f),
        ImVec2(c.x - s * 0.04f, c.y - s * 0.68f),
        ImVec2(c.x - s * 0.04f, c.y + s * 0.68f),
    };
    dl->AddConvexPolyFilled(body, 4, col);
    dl->AddLine(ImVec2(c.x - s * 0.46f, c.y + s * 0.24f),
                ImVec2(c.x - s * 0.04f, c.y + s * 0.68f), col, 1.4f);
    dl->AddBezierCubic(ImVec2(c.x + s * 0.18f, c.y - s * 0.34f),
                       ImVec2(c.x + s * 0.62f, c.y - s * 0.12f),
                       ImVec2(c.x + s * 0.62f, c.y + s * 0.12f),
                       ImVec2(c.x + s * 0.18f, c.y + s * 0.34f), col, 1.4f);
    dl->AddBezierCubic(ImVec2(c.x + s * 0.30f, c.y - s * 0.60f),
                       ImVec2(c.x + s * 0.90f, c.y - s * 0.20f),
                       ImVec2(c.x + s * 0.90f, c.y + s * 0.20f),
                       ImVec2(c.x + s * 0.30f, c.y + s * 0.60f), col, 1.4f);
}


static bool DrawVector3Row(const char* label, float* v, float speed, const char* fmt) {
    bool changed = false;
    ImGui::PushID(label);
    const float rowH = ImGui::GetFrameHeight();

    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(kTextMuted, "%s", label);
    ImGui::SameLine(64.0f);

    const float avail = ImGui::GetContentRegionAvail().x;
    const float gap = 4.0f;
    const float fieldW = (avail - gap * 2.0f) / 3.0f;
    static const ImU32 axisCols[3] = { kAxisXCol, kAxisYCol, kAxisZCol };
    static const char* axisNames[3] = { "X", "Y", "Z" };

    for (int i = 0; i < 3; ++i) {
        ImGui::PushID(i);
        ImDrawList* dl = ImGui::GetWindowDrawList();

        const ImVec2 blockMin = ImGui::GetCursorScreenPos();
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
        ImGui::InvisibleButton("##axis", ImVec2(16.0f, rowH));
        ImGui::PopStyleVar();
        const ImVec2 blockMax = ImGui::GetItemRectMax();
        dl->AddRectFilled(blockMin, blockMax, axisCols[i], 2.0f, ImDrawFlags_RoundCornersLeft);
        dl->AddText(ImVec2(blockMin.x + 6.0f,
                           blockMin.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f),
                    IM_COL32(245, 245, 245, 240), axisNames[i]);

        ImGui::SameLine(0, 0);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.145f, 0.145f, 0.145f, 1.0f));
        ImGui::SetNextItemWidth(fieldW - 16.0f);
        changed |= ImGui::DragFloat("##v", &v[i], speed, 0.0f, 0.0f, fmt);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        ImGui::PopID();

        if (i < 2) ImGui::SameLine(0, gap);
    }

    ImGui::PopID();
    return changed;
}


static bool ViewportModeButton(const char* id, GLuint icon, const char* label, bool active) {
    ImGui::PushID(id);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 size(74.0f, 24.0f);
    const bool pressed = ImGui::InvisibleButton("##mode", size);
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();

    ImU32 bg = active
        ? (held ? IM_COL32(31, 82, 158, 255) : hovered ? IM_COL32(51, 107, 194, 255)
                                                       : IM_COL32(43, 94, 172, 255))
        : (held ? IM_COL32(74, 74, 80, 255) : hovered ? IM_COL32(60, 60, 66, 255)
                                                      : IM_COL32(40, 40, 45, 210));
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), bg, 4.0f);

    const ImU32 col = active ? IM_COL32(255, 255, 255, 255) : IM_COL32(190, 190, 198, 255);
    const ImU32 iconCol = active ? IM_COL32(255, 255, 255, 255) : IM_COL32(196, 198, 206, 255);
    const float iconSize = 15.0f;
    const float iconX = p.x + 9.0f;
    const float iconY = p.y + (size.y - iconSize) * 0.5f;
    if (icon) {
        dl->AddImage((ImTextureID)(intptr_t)icon, ImVec2(iconX, iconY),
                     ImVec2(iconX + iconSize, iconY + iconSize),
                     ImVec2(0, 0), ImVec2(1, 1), iconCol);
    }
    dl->AddText(ImVec2(p.x + 9.0f + (icon ? iconSize + 6.0f : 0.0f),
                       p.y + (size.y - ImGui::GetTextLineHeight()) * 0.5f),
                col, label);

    ImGui::PopID();
    return pressed;
}

static std::string ModelIdForPath(Editor& ed, const std::filesystem::path& modelPath) {
    const std::string base = MakeAssetId(modelPath.stem().string());
    std::string id = base;
    for (unsigned int suffix = 2; ed.scene.models.count(id); ++suffix)
        id = base + "_" + std::to_string(suffix);
    return id;
}

static bool LoadModelFile(Editor& ed, const std::string& path) {
    const std::filesystem::path modelPath(path);
    std::string extension = modelPath.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    const std::string id = ModelIdForPath(ed, modelPath);
    const bool isFBX = extension == ".fbx";
    const bool loaded = isFBX
        ? ed.renderer.loadModelFBX(id, path)
        : extension == ".obj" && ed.renderer.loadModelOBJ(id, path, false);
    if (!loaded) {
        std::fprintf(stderr, "[model] unsupported or failed to load: %s\n", path.c_str());
        return false;
    }

    ed.scene.models[id] = {path, false, ""};

    Vec3 fwd = ed.camera.forward();
    Vec3 spawnPos = ed.camera.pos + fwd * 10.0f;
    if (fwd.y < -0.01f) {
        float t = -ed.camera.pos.y / fwd.y;
        if (t > 0) spawnPos = ed.camera.pos + fwd * t;
    }
    spawnPos.y += 0.5f;

    ed.selectedObj = ed.scene.addObject(ObjType::Cube, spawnPos, {1,1,1}, {0.8f,0.8f,0.8f}, id);
    ed.selectedLight = -1;
    if (isFBX) {
        const std::vector<FBXMaterialInfo>* materials = ed.renderer.fbxMaterials(id);
        if (materials) {
            auto& materialTexIds = ed.scene.objects[ed.selectedObj].materialTexIds;
            materialTexIds.resize(materials->size());
            for (size_t i = 0; i < materials->size(); ++i) {
                const std::string& texturePath = (*materials)[i].diffuseTexturePath;
                if (texturePath.empty()) continue;
                const std::string textureId = MakeUniqueTextureId(ed.scene, id + "_mat" + std::to_string(i + 1));
                if (ed.renderer.loadTextureFile(textureId, texturePath)) {
                    ed.scene.textures[textureId] = texturePath;
                    materialTexIds[i] = textureId;
                }
            }
        }
    }
    ed.regenerate();
    return true;
}

static bool RegisterTextureFile(Editor& ed, const std::string& path) {
    const std::string id = MakeUniqueTextureId(ed.scene,
        std::filesystem::path(path).stem().string());
    if (!ed.renderer.loadTextureFile(id, path)) return false;
    ed.scene.textures[id] = path;
    ed.regenerate();
    return true;
}

static void ImportModelDialog(Editor& ed) {
    const std::string path = OpenFileDialog(
        "Model Files\0*.obj;*.fbx\0OBJ Files\0*.obj\0FBX Files\0*.fbx\0All Files\0*.*\0");
    if (!path.empty()) LoadModelFile(ed, path);
}

static void ImportTextureDialog(Editor& ed) {
    const std::string path = OpenFileDialog(
        "Image Files\0*.png;*.jpg;*.jpeg;*.bmp;*.tga\0All Files\0*.*\0");
    if (!path.empty()) RegisterTextureFile(ed, path);
}

static Vec3 CameraSpawnPosition(const Camera& camera) {
    Vec3 fwd = camera.forward();
    Vec3 spawnPos = camera.pos + fwd * 10.0f;
    if (fwd.y < -0.01f) {
        float t = -camera.pos.y / fwd.y;
        if (t > 0) spawnPos = camera.pos + fwd * t;
    }
    return spawnPos;
}

static bool RegisterSoundFile(Editor& ed, const std::string& path) {
    if (path.empty()) return false;
    Vec3 spawnPos = CameraSpawnPosition(ed.camera);
    spawnPos.y += 1.0f;
    ed.selectedSound = ed.scene.addSound(spawnPos, path);
    ed.selectedObj = -1;
    ed.selectedLight = -1;
    if (ed.audio.ready()) ed.audio.load(ed.scene.sounds[ed.selectedSound].name, path);
    ed.regenerate();
    return true;
}

static void ImportSoundDialog(Editor& ed) {
    const std::string path = OpenFileDialog(
        "Audio Files\0*.mp3;*.wav;*.ogg;*.flac\0MP3 Files\0*.mp3\0All Files\0*.*\0");
    if (!path.empty()) RegisterSoundFile(ed, path);
}

static std::string ObjectKindLabel(const SceneObject& o, const Renderer& renderer) {
    if (o.collisionOnly) return "collider";
    if (!o.modelId.empty())
        return o.modelId + (renderer.hasFBXAnimation(o.modelId) ? " (Anim)" : "");
    return objTypeName(o.type);
}

static void DrawInspectorObject(Editor& ed) {
    auto& o = ed.scene.objects[ed.selectedObj];
    static bool openTransform = true;
    static bool openAppearance = true;
    static bool openFBXOptions = true;
    static bool openMaterial = false;
    static bool openPhysics = false;

    ImGui::TextColored(kTextMuted, "Name:");
    ImGui::SameLine(64.0f);
    char nameBuf[160];
    std::snprintf(nameBuf, sizeof(nameBuf), "%s", o.name.c_str());
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.12f, 0.12f, 0.12f, 1.0f));
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("##objName", nameBuf, sizeof(nameBuf))) {
        o.name = nameBuf;
        ed.regenerate();
    }
    ImGui::PopStyleColor();

    ImGui::TextColored(kTextMuted, "Type: %s", ObjectKindLabel(o, ed.renderer).c_str());
    ImGui::Dummy(ImVec2(0, 3));

    if (ComponentHeader("Transform", &openTransform, 0)) {
        ImGui::Dummy(ImVec2(0, 2));
        bool changed = false;
        changed |= DrawVector3Row("Position", &o.pos.x, 0.02f, "%.3f");
        changed |= DrawVector3Row("Rotation", &o.rot.x, 0.5f, "%.1f");
        changed |= DrawVector3Row("Scale", &o.size.x, 0.02f, "%.3f");
        if (changed) ed.regenerate();
        ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::Dummy(ImVec2(0, 3));

    if (ComponentHeader("Appearance", &openAppearance, 1)) {
        ImGui::PushItemWidth(-92.0f);
        if (ImGui::ColorEdit3("Color", &o.color.x)) ed.regenerate();
        ImGui::PopItemWidth();
        ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::Dummy(ImVec2(0, 3));

    if (!o.modelId.empty()) {
        if (ComponentHeader("FBX Options", &openFBXOptions, 2)) {
            const std::vector<std::string>* animationNames =
                ed.renderer.fbxAnimationNames(o.modelId);
            auto modelIt = ed.scene.models.find(o.modelId);
            if (animationNames && !animationNames->empty()) {
                const char* preview = modelIt == ed.scene.models.end() ||
                                      modelIt->second.animationClip.empty()
                    ? "<default>"
                    : modelIt->second.animationClip.c_str();
                ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("Autostart Clip", preview)) {
                    if (modelIt != ed.scene.models.end() &&
                        ImGui::Selectable("<default>",
                                          modelIt->second.animationClip.empty()) &&
                        !modelIt->second.animationClip.empty()) {
                        modelIt->second.animationClip.clear();
                        o.animationClip.clear();
                        ed.regenerate();
                    }
                    for (const std::string& clip : *animationNames) {
                        if (modelIt != ed.scene.models.end() &&
                            ImGui::Selectable(clip.c_str(),
                                              modelIt->second.animationClip == clip) &&
                            modelIt->second.animationClip != clip) {
                            modelIt->second.animationClip = clip;
                            o.animationClip.clear();
                            ed.regenerate();
                        }
                    }
                    ImGui::EndCombo();
                }
            } else {
                ImGui::TextDisabled("No animation clips");
            }
            ImGui::Dummy(ImVec2(0, 4));
        }
        ImGui::Dummy(ImVec2(0, 3));
    }

    if (ComponentHeader("Material", &openMaterial, 2, gIcons.material)) {
        ImGui::Dummy(ImVec2(0, 2));
        const char* currentMaterial = o.materialId.empty() ? "<none>" : o.materialId.c_str();
        ImGui::TextColored(kTextMuted, "Assigned material");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##material", currentMaterial)) {
            if (ImGui::Selectable("<none>", o.materialId.empty())) {
                o.materialId.clear();
                ed.regenerate();
            }
            for (const auto& [id, material] : ed.scene.materials) {
                if (ImGui::Selectable(id.c_str(), o.materialId == id)) {
                    o.materialId = id;
                    ed.selectedMaterialId = id;
                    ed.regenerate();
                }
            }
            ImGui::EndCombo();
        }
        if (IconTextButton("##newObjectMaterial", gIcons.plus, "New Material", ImVec2(-1, 26))) {
            const std::string id = MakeUniqueMaterialId(ed.scene, o.name + "_mat");
            Material newMaterial;
            newMaterial.name = id;
            ed.scene.materials[id] = newMaterial;
            o.materialId = id;
            ed.selectedMaterialId = id;
            ed.regenerate();
        }
        if (!o.materialId.empty()) {
            auto materialIt = ed.scene.materials.find(o.materialId);
            if (materialIt != ed.scene.materials.end()) {
                ImGui::Dummy(ImVec2(0, 4));
                ImGui::PushItemWidth(-92.0f);
                if (DrawMaterialEditor(ed, materialIt->second, materialIt->first))
                    ed.regenerate();
                ImGui::PopItemWidth();
            } else {
                ImGui::TextDisabled("Missing material '%s'", o.materialId.c_str());
            }
        }

        const std::vector<FBXMaterialInfo>* fbxMaterials = ed.renderer.fbxMaterials(o.modelId);
        if (fbxMaterials) {
            o.materialTexIds.resize(fbxMaterials->size());
            ImGui::Dummy(ImVec2(0, 4));
            ImGui::TextColored(kTextMuted, "FBX Material Textures");
            for (size_t materialIndex = 0; materialIndex < fbxMaterials->size(); ++materialIndex) {
                const FBXMaterialInfo& fbxMaterial = (*fbxMaterials)[materialIndex];
                ImGui::PushID(static_cast<int>(materialIndex));
                ImGui::TextUnformatted(fbxMaterial.name.c_str());
                const std::string& assignedTexture = o.materialTexIds[materialIndex];
                const char* currentTex = assignedTexture.empty() ? "<none>" : assignedTexture.c_str();
                ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##tex", currentTex)) {
                    if (ImGui::Selectable("<none>", assignedTexture.empty())) {
                        o.materialTexIds[materialIndex].clear();
                        ed.regenerate();
                    }
                    for (const auto& [id, texture] : ed.renderer.textures()) {
                        if (ImGui::Selectable(id.c_str(), assignedTexture == id)) {
                            o.materialTexIds[materialIndex] = id;
                            ed.regenerate();
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::PopID();
            }
        }

        ImGui::PushItemWidth(-112.0f);
        const char* wrapModes[] = {"Repeat", "Clamp to Edge"};
        int wrapMode = o.textureWrap == TextureWrapMode::Clamp ? 1 : 0;
        if (ImGui::Combo("Texture Wrap", &wrapMode, wrapModes, 2)) {
            o.textureWrap = wrapMode == 1 ? TextureWrapMode::Clamp : TextureWrapMode::Repeat;
            ed.regenerate();
        }
        const char* filterModes[] = {"Linear", "Nearest"};
        int filterMode = o.textureFilter == TextureFilterMode::Nearest ? 1 : 0;
        if (ImGui::Combo("Texture Filter", &filterMode, filterModes, 2)) {
            o.textureFilter = filterMode == 1 ? TextureFilterMode::Nearest : TextureFilterMode::Linear;
            ed.regenerate();
        }
        ImGui::PopItemWidth();
        ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::Dummy(ImVec2(0, 3));

    if (ComponentHeader("Physics", &openPhysics, 3)) {
        ImGui::PushItemWidth(-112.0f);
        bool physicsChanged = ImGui::Checkbox("Physics Body", &o.physicsEnabled);
        if (o.physicsEnabled) {
            const char* bodyTypes[] = {"Static", "Dynamic"};
            int bodyType = o.physicsDynamic ? 1 : 0;
            if (ImGui::Combo("Body Type", &bodyType, bodyTypes, 2)) {
                o.physicsDynamic = bodyType == 1;
                physicsChanged = true;
            }
            if (o.physicsDynamic)
                physicsChanged |= ImGui::DragFloat("Mass", &o.mass, 0.05f, 0.01f, 1000.0f);
            physicsChanged |= ImGui::DragFloat("Friction", &o.friction, 0.01f, 0.0f, 2.0f);
            physicsChanged |= ImGui::DragFloat("Restitution", &o.restitution, 0.01f, 0.0f, 1.0f);
        }
        ImGui::PopItemWidth();
        if (physicsChanged) ed.regenerate();
        ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::Dummy(ImVec2(0, 4));

    const float addW = 150.0f;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         (ImGui::GetContentRegionAvail().x - addW) * 0.5f);
    if (IconTextButton("##addComponent", gIcons.plus, "Add Component", ImVec2(addW, 26)))
        ImGui::OpenPopup("##addComponent");
    if (ImGui::BeginPopup("##addComponent")) {
        if (ImGui::MenuItem("Material")) {
            const std::string id = MakeUniqueMaterialId(ed.scene, o.name + "_mat");
            Material material;
            material.name = id;
            ed.scene.materials[id] = material;
            o.materialId = id;
            ed.selectedMaterialId = id;
            openMaterial = true;
            ed.regenerate();
        }
        if (ImGui::MenuItem("Physics Body")) {
            o.physicsEnabled = true;
            openPhysics = true;
            ed.regenerate();
        }
        ImGui::EndPopup();
    }

    ImGui::Dummy(ImVec2(0, 8));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.26f, 0.13f, 0.14f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.42f, 0.16f, 0.18f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.50f, 0.19f, 0.21f, 1.0f));
    if (ImGui::Button("Delete Object", ImVec2(-1, 26))) {
        ed.scene.removeObject(ed.selectedObj);
        ed.selectedObj = -1;
        ed.gizmoDrag.active = false;
        ed.hoverAxis = -1;
        ed.regenerate();
    }
    ImGui::PopStyleColor(3);
}

static void DrawInspectorLight(Editor& ed) {
    auto& l = ed.scene.lights[ed.selectedLight];
    static bool openTransform = true;
    static bool openLight = true;

    ImGui::TextColored(kTextMuted, "Name:");
    ImGui::SameLine(64.0f);
    char nameBuf[160];
    std::snprintf(nameBuf, sizeof(nameBuf), "%s", l.name.c_str());
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.12f, 0.12f, 0.12f, 1.0f));
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("##lightName", nameBuf, sizeof(nameBuf))) {
        l.name = nameBuf;
        ed.regenerate();
    }
    ImGui::PopStyleColor();

    const char* typeName = (l.type == LightType::Spot) ? "spot" : (l.type == LightType::Sun) ? "sun" : "point";
    ImGui::TextColored(kTextMuted, "Type: %s light", typeName);
    ImGui::Dummy(ImVec2(0, 3));

    if (ComponentHeader("Transform", &openTransform, 0)) {
        ImGui::Dummy(ImVec2(0, 2));
        bool changed = false;
        changed |= DrawVector3Row("Position", &l.pos.x, 0.02f, "%.3f");
        if (l.type == LightType::Spot)
            changed |= DrawVector3Row("Direction", &l.dir.x, 0.02f, "%.3f");
        if (changed) ed.regenerate();
        ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::Dummy(ImVec2(0, 3));

    if (ComponentHeader("Light", &openLight, 4, gIcons.light)) {
        ImGui::PushItemWidth(-112.0f);
        bool lightChanged = ImGui::ColorEdit3("Color", &l.color.x);
        lightChanged |= ImGui::DragFloat("Intensity", &l.intensity, 0.01f, 0.0f, 100.0f, "%.3f");
        const char* rangeLabel = l.type == LightType::Point ? "Radius" : "Range";
        lightChanged |= ImGui::DragFloat(rangeLabel, &l.range, 0.1f, 0.1f, 100.0f);
        if (l.type == LightType::Point)
            lightChanged |= ImGui::Checkbox("Strict Attenuation", &l.strictAttenuation);
        if (l.type == LightType::Spot) {
            lightChanged |= ImGui::DragFloat("Outer Angle", &l.outerDeg, 0.5f, 1.0f, 89.0f);
            lightChanged |= ImGui::DragFloat("Inner Angle", &l.innerDeg, 0.5f, 0.5f, 88.0f);
            if (l.innerDeg >= l.outerDeg) l.innerDeg = l.outerDeg - 0.5f;
        }
        ImGui::PopItemWidth();
        if (lightChanged) ed.regenerate();
        ImGui::Dummy(ImVec2(0, 4));
    }

    ImGui::Dummy(ImVec2(0, 8));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.26f, 0.13f, 0.14f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.42f, 0.16f, 0.18f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.50f, 0.19f, 0.21f, 1.0f));
    if (ImGui::Button("Delete Light", ImVec2(-1, 26))) {
        ed.scene.removeLight(ed.selectedLight);
        ed.selectedLight = -1;
        ed.gizmoDrag.active = false;
        ed.hoverAxis = -1;
        ed.regenerate();
    }
    ImGui::PopStyleColor(3);
}

static void DrawInspectorSound(Editor& ed) {
    auto& s = ed.scene.sounds[ed.selectedSound];
    static bool openTransform = true;
    static bool openSound = true;

    ImGui::TextColored(kTextMuted, "Name:");
    ImGui::SameLine(64.0f);
    char nameBuf[160];
    std::snprintf(nameBuf, sizeof(nameBuf), "%s", s.name.c_str());
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.12f, 0.12f, 0.12f, 1.0f));
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("##soundName", nameBuf, sizeof(nameBuf))) {
        if (ed.audio.exists(s.name)) {
            ed.audio.stop(s.name);
            ed.audio.unload(s.name);
        }
        s.name = nameBuf;
        ed.regenerate();
    }
    ImGui::PopStyleColor();

    ImGui::TextColored(kTextMuted, "Type: sound");
    ImGui::Dummy(ImVec2(0, 3));

    if (ComponentHeader("Transform", &openTransform, 0)) {
        ImGui::Dummy(ImVec2(0, 2));
        if (DrawVector3Row("Position", &s.pos.x, 0.02f, "%.3f")) ed.regenerate();
        ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::Dummy(ImVec2(0, 3));

    if (ComponentHeader("Sound", &openSound, 6, gIcons.sound)) {
        ImGui::TextColored(kTextMuted, "File:");
        ImGui::TextWrapped("%s", s.path.empty() ? "<none>" : s.path.c_str());
        if (ImGui::Button("Import / Replace Audio...", ImVec2(-1, 22))) {
            const std::string path = OpenFileDialog(
                "Audio Files\0*.mp3;*.wav;*.ogg;*.flac\0MP3 Files\0*.mp3\0All Files\0*.*\0");
            if (!path.empty()) {
                ed.audio.stop(s.name);
                ed.audio.unload(s.name);
                s.path = path;
                if (ed.audio.ready()) ed.audio.load(s.name, path);
                ed.regenerate();
            }
        }

        ImGui::Dummy(ImVec2(0, 3));
        ImGui::PushItemWidth(-112.0f);
        bool changed = false;
        changed |= ImGui::SliderFloat("Volume", &s.volume, 0.0f, 1.0f);
        changed |= ImGui::SliderFloat("Pan", &s.pan, -1.0f, 1.0f);
        changed |= ImGui::DragFloat("Range", &s.range, 0.1f, 0.1f, 1000.0f);
        changed |= ImGui::Checkbox("Loop", &s.loop);
        changed |= ImGui::Checkbox("Autoplay", &s.autoplay);
        changed |= ImGui::Checkbox("Spatial (distance / pan)", &s.spatial);
        ImGui::PopItemWidth();
        if (changed) {
            ed.audio.setVolume(s.name, s.volume);
            ed.audio.setPan(s.name, s.pan);
            ed.audio.setLooping(s.name, s.loop);
            ed.regenerate();
        }

        ImGui::Dummy(ImVec2(0, 4));
        const float bw = (ImGui::GetContentRegionAvail().x - 12.0f) / 3.0f;
        if (ImGui::Button("Play", ImVec2(bw, 24))) {
            if (!s.path.empty()) {
                if (!ed.audio.exists(s.name)) ed.audio.load(s.name, s.path);
                ed.audio.play(s.name, s.loop, s.volume, s.pan);
            }
        }
        ImGui::SameLine(0, 6);
        if (ImGui::Button("Pause", ImVec2(bw, 24))) ed.audio.pause(s.name);
        ImGui::SameLine(0, 6);
        if (ImGui::Button("Stop", ImVec2(bw, 24))) ed.audio.stop(s.name);
        if (ImGui::Button("Resume", ImVec2(-1, 22))) ed.audio.resume(s.name);

        const bool playing = ed.audio.isPlaying(s.name);
        const bool paused = ed.audio.isPaused(s.name);
        ImGui::TextColored(playing ? ImVec4(0.35f, 0.85f, 0.45f, 1.0f)
                                   : paused ? ImVec4(0.95f, 0.75f, 0.30f, 1.0f)
                                            : ImVec4(0.55f, 0.55f, 0.55f, 1.0f),
                           "%s", playing ? "Playing" : paused ? "Paused" : "Stopped");
        ImGui::Dummy(ImVec2(0, 4));
    }

    ImGui::Dummy(ImVec2(0, 8));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.26f, 0.13f, 0.14f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.42f, 0.16f, 0.18f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.50f, 0.19f, 0.21f, 1.0f));
    if (ImGui::Button("Delete Sound", ImVec2(-1, 26))) {
        ed.scene.removeSound(ed.selectedSound);
        ed.selectedSound = -1; ed.selectedText = -1;
        ed.gizmoDrag.active = false;
        ed.hoverAxis = -1;
        ed.regenerate();
    }
    ImGui::PopStyleColor(3);
}

static void DrawInspectorText(Editor& ed) {
    auto& t = ed.scene.texts[ed.selectedText];
    static bool openTransform = true;
    static bool openText = true;
    bool changed = false;

    ImGui::TextColored(kTextMuted, "Name:");
    ImGui::SameLine(64.0f);
    char nameBuf[160];
    std::snprintf(nameBuf, sizeof(nameBuf), "%s", t.name.c_str());
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("##textName", nameBuf, sizeof(nameBuf), ImGuiInputTextFlags_CharsNoBlank)) {
        t.name = nameBuf;
        changed = true;
    }
    ImGui::TextColored(kTextMuted, "Type: text render");
    ImGui::Dummy(ImVec2(0, 3));

    if (ComponentHeader("Transform", &openTransform, 0)) {
        changed |= DrawVector3Row("Position", &t.pos.x, 0.02f, "%.3f");
        if (!t.billboard) changed |= DrawVector3Row("Rotation", &t.rot.x, 0.5f, "%.1f");
        ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::Dummy(ImVec2(0, 3));

    if (ComponentHeader("Text", &openText, 2)) {
        ImGui::PushItemWidth(-92.0f);
        char textBuf[MAX_TEXT_CHARS + 1];
        std::snprintf(textBuf, sizeof(textBuf), "%s", t.text.c_str());
        if (ImGui::InputText("Text", textBuf, sizeof(textBuf))) { t.text = textBuf; changed = true; }
        changed |= ImGui::DragFloat("Size", &t.size, 0.01f, 0.01f, 100.0f, "%.3f");
        changed |= ImGui::ColorEdit3("Color", &t.color.x);
        changed |= ImGui::DragFloat("Emission", &t.emission, 0.05f, 0.0f, 20.0f, "%.2f");
        changed |= ImGui::SliderFloat("Alpha", &t.alpha, 0.0f, 1.0f, "%.2f");
        changed |= ImGui::Checkbox("Billboard", &t.billboard);
        changed |= ImGui::Checkbox("On Top", &t.onTop);
        ImGui::PopItemWidth();
        ImGui::TextColored(kTextMuted, "Runtime supports ASCII only.");
    }
    if (changed) ed.regenerate();

    ImGui::Dummy(ImVec2(0, 8));
    if (ImGui::Button("Delete Text", ImVec2(-1, 26))) {
        ed.scene.removeText(ed.selectedText);
        ed.selectedText = -1;
        ed.gizmoDrag.active = false;
        ed.hoverAxis = -1;
        ed.regenerate();
    }
}

static void DrawInspectorEmpty(Editor& ed) {
    static bool openScene = true;
    static bool openPlayerController = true;
    static bool openMaterials = true;

    if (gFontSemibold) ImGui::PushFont(gFontSemibold);
    ImGui::TextColored(ImVec4(0.82f, 0.82f, 0.85f, 1.0f), "Nothing selected");
    if (gFontSemibold) ImGui::PopFont();
    ImGui::TextColored(kTextMuted, "Pick an object, light or sound in the scene to edit it.");
    ImGui::Dummy(ImVec2(0, 7));

    if (ComponentHeader("Scene", &openScene, 5, gIcons.hierarchy)) {
        ImGui::TextColored(kTextMuted, "Name:");
        ImGui::SameLine(64.0f);
        ImGui::TextUnformatted("scene");
        ImGui::TextColored(kTextMuted, "Objects:");
        ImGui::SameLine(64.0f);
        ImGui::TextUnformatted(std::to_string(ed.scene.objects.size()).c_str());
        ImGui::TextColored(kTextMuted, "Lights:");
        ImGui::SameLine(64.0f);
        ImGui::TextUnformatted(std::to_string(ed.scene.lights.size()).c_str());
        ImGui::TextColored(kTextMuted, "Sounds:");
        ImGui::SameLine(64.0f);
        ImGui::TextUnformatted(std::to_string(ed.scene.sounds.size()).c_str());
        ImGui::TextColored(kTextMuted, "Textures:");
        ImGui::SameLine(64.0f);
        ImGui::TextUnformatted(std::to_string(ed.scene.textures.size()).c_str());
        ImGui::Dummy(ImVec2(0, 4));
        ImGui::TextColored(kTextMuted, "Use File or the Assets bar to import models and textures.");
        ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::Dummy(ImVec2(0, 3));

    if (ComponentHeader("Player Controller", &openPlayerController, 0, gIcons.move)) {
        bool changed = ImGui::Checkbox("Enabled", &ed.scene.playerController);
        if (ed.scene.playerController) {
            changed |= DrawVector3Row("Start Position", &ed.scene.playerStartPos.x, 0.02f, "%.3f");
            changed |= ImGui::Checkbox("Gravity", &ed.scene.playerGravity);
        }
        if (changed) ed.regenerate();
        ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::Dummy(ImVec2(0, 3));

    if (ComponentHeader("Materials", &openMaterials, 2, gIcons.material)) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 4));
        ImGui::BeginChild("##materialList", ImVec2(-1, 96), true);
        ImGui::PopStyleVar();
        if (ed.scene.materials.empty()) {
            ImGui::TextDisabled("No materials yet. Create one below.");
        } else {
            for (const auto& [id, material] : ed.scene.materials) {
                ImGui::PushID(id.c_str());
                ImDrawList* dl = ImGui::GetWindowDrawList();
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float w = ImGui::GetContentRegionAvail().x;
                const float rowH = 24.0f;
                const bool selected = ed.selectedMaterialId == id;
                ImGui::InvisibleButton("##matRow", ImVec2(w, rowH));
                const bool hovered = ImGui::IsItemHovered();
                if (selected)
                    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + rowH),
                                      IM_COL32(44, 48, 56, 255), 4.0f);
                else if (hovered)
                    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + rowH),
                                      IM_COL32(36, 36, 40, 255), 4.0f);
                const ImU32 matCol = IM_COL32(
                    (int)(std::clamp(material.color.x, 0.0f, 1.0f) * 190.0f) + 40,
                    (int)(std::clamp(material.color.y, 0.0f, 1.0f) * 190.0f) + 40,
                    (int)(std::clamp(material.color.z, 0.0f, 1.0f) * 190.0f) + 40, 255);
                const float iconSize = 15.0f;
                if (gIcons.material) {
                    dl->AddImage((ImTextureID)(intptr_t)gIcons.material,
                                 ImVec2(p.x + 8.0f, p.y + (rowH - iconSize) * 0.5f),
                                 ImVec2(p.x + 8.0f + iconSize, p.y + (rowH + iconSize) * 0.5f),
                                 ImVec2(0, 0), ImVec2(1, 1), matCol);
                }
                dl->AddText(ImVec2(p.x + 31.0f, p.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f),
                            selected ? IM_COL32(238, 238, 242, 255)
                                     : IM_COL32(204, 204, 210, 255), id.c_str());
                if (ImGui::IsItemClicked()) ed.selectedMaterialId = id;
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        if (IconTextButton("##newMaterial", gIcons.plus, "New Material", ImVec2(-1, 26))) {
            const std::string id = ed.scene.makeUniqueMaterialName("material");
            Material material;
            material.name = id;
            ed.scene.materials[id] = material;
            ed.selectedMaterialId = id;
            ed.regenerate();
        }
        auto materialIt = ed.scene.materials.find(ed.selectedMaterialId);
        if (materialIt != ed.scene.materials.end()) {
            const std::string materialId = materialIt->first;
            ImGui::Dummy(ImVec2(0, 4));
            ImGui::PushItemWidth(-92.0f);
            if (DrawMaterialEditor(ed, materialIt->second, materialId))
                ed.regenerate();
            ImGui::PopItemWidth();
            ImGui::Dummy(ImVec2(0, 4));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.26f, 0.13f, 0.14f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.42f, 0.16f, 0.18f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.50f, 0.19f, 0.21f, 1.0f));
            if (ImGui::Button("Delete Material", ImVec2(-1, 24))) {
                for (auto& object : ed.scene.objects)
                    if (object.materialId == materialId) object.materialId.clear();
                ed.scene.materials.erase(materialId);
                ed.selectedMaterialId.clear();
                ed.regenerate();
            }
            ImGui::PopStyleColor(3);
        }
    }
}

static void DrawInspectorBody(Editor& ed) {
    if (ed.selectedObj >= 0 && ed.selectedObj < (int)ed.scene.objects.size())
        DrawInspectorObject(ed);
    else if (ed.selectedLight >= 0 && ed.selectedLight < (int)ed.scene.lights.size())
        DrawInspectorLight(ed);
    else if (ed.selectedSound >= 0 && ed.selectedSound < (int)ed.scene.sounds.size())
        DrawInspectorSound(ed);
    else if (ed.selectedText >= 0 && ed.selectedText < (int)ed.scene.texts.size())
        DrawInspectorText(ed);
    else
        DrawInspectorEmpty(ed);
}

static void DrawHierarchyBody(Editor& ed) {
    if (IconTextButton("##addSceneItem", gIcons.plus, "Add", ImVec2(-1, 26)))
        ImGui::OpenPopup("##addSceneItem");
    {
        const ImVec2 amin = ImGui::GetItemRectMin();
        const ImVec2 amax = ImGui::GetItemRectMax();
        DrawChevron(ImGui::GetWindowDrawList(),
                    ImVec2(amax.x - 14.0f, (amin.y + amax.y) * 0.5f), 8.0f, true,
                    IM_COL32(170, 170, 176, 255));
    }
    if (ImGui::BeginPopup("##addSceneItem")) {
        if (ImGui::MenuItem("Cube"))        ed.spawnAtCenter(PlaceMode::Cube);
        if (ImGui::MenuItem("Sphere"))      ed.spawnAtCenter(PlaceMode::Sphere);
        if (ImGui::MenuItem("Collider"))    ed.spawnAtCenter(PlaceMode::Collider);
        if (ImGui::MenuItem("Text"))        ed.spawnAtCenter(PlaceMode::Text);
        ImGui::Separator();
        if (ImGui::MenuItem("Point Light")) ed.spawnAtCenter(PlaceMode::PointLight);
        if (ImGui::MenuItem("Spot Light"))  ed.spawnAtCenter(PlaceMode::SpotLight);
        ImGui::Separator();
        if (ImGui::MenuItem("Sound"))       ed.spawnAtCenter(PlaceMode::Sound);
        ImGui::EndPopup();
    }

    ImGui::Dummy(ImVec2(0, 3));

    int deleteObj = -1;
    int deleteLight = -1;
    int deleteSound = -1;
    int deleteText = -1;
    const float rowH = 24.0f;

    auto drawRow = [&](int id, const char* name, const std::string& kind,
                       bool selected, bool isLight, bool isSound, int index) {
        ImGui::PushID(id);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;

        ImGui::InvisibleButton("##row", ImVec2(w, rowH));
        const bool hovered = ImGui::IsItemHovered();
        const bool clicked = ImGui::IsItemClicked();

        if (selected)
            dl->AddRectFilled(p, ImVec2(p.x + w, p.y + rowH), IM_COL32(44, 48, 56, 255), 4.0f);
        else if (hovered)
            dl->AddRectFilled(p, ImVec2(p.x + w, p.y + rowH), IM_COL32(36, 36, 40, 255), 4.0f);
        if (selected)
            dl->AddRectFilled(ImVec2(p.x, p.y + 4.0f), ImVec2(p.x + 2.5f, p.y + rowH - 4.0f),
                              ImGui::GetColorU32(kAccent), 1.0f);

        const float iconSize = 14.0f;
        const float iconY = p.y + (rowH - iconSize) * 0.5f;
        const ImU32 iconCol = selected ? IM_COL32(214, 220, 232, 255)
                                       : IM_COL32(158, 160, 168, 255);
        if (isLight && gIcons.light) {
            dl->AddImage((ImTextureID)(intptr_t)gIcons.light, ImVec2(p.x + 10.0f, iconY),
                         ImVec2(p.x + 10.0f + iconSize, iconY + iconSize),
                         ImVec2(0, 0), ImVec2(1, 1), iconCol);
        } else if (isSound) {
            if (gIcons.sound) {
                dl->AddImage((ImTextureID)(intptr_t)gIcons.sound, ImVec2(p.x + 10.0f, iconY),
                             ImVec2(p.x + 10.0f + iconSize, iconY + iconSize),
                             ImVec2(0, 0), ImVec2(1, 1), iconCol);
            } else {
                DrawSpeakerIcon(dl, ImVec2(p.x + 10.0f + iconSize * 0.5f, p.y + rowH * 0.5f),
                                iconSize, iconCol);
            }
        } else if (kind == "text") {
            dl->AddText(ImVec2(p.x + 13.0f, p.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f), iconCol, "T");
        } else if (kind == "sphere") {
            DrawComponentGlyph(dl, ImVec2(p.x + 10.0f + iconSize * 0.5f, p.y + rowH * 0.5f),
                               1, iconCol);
        } else if (gIcons.box) {
            dl->AddImage((ImTextureID)(intptr_t)gIcons.box, ImVec2(p.x + 10.0f, iconY),
                         ImVec2(p.x + 10.0f + iconSize, iconY + iconSize),
                         ImVec2(0, 0), ImVec2(1, 1), iconCol);
        } else {
            DrawComponentGlyph(dl, ImVec2(p.x + 10.0f + iconSize * 0.5f, p.y + rowH * 0.5f),
                               3, iconCol);
        }

        const float textY = p.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
        dl->AddText(ImVec2(p.x + 32.0f, textY),
                    selected ? IM_COL32(238, 238, 242, 255) : IM_COL32(203, 203, 210, 255),
                    name);
        const float nameW = ImGui::CalcTextSize(name).x;
        dl->AddText(ImVec2(p.x + 38.0f + nameW, textY),
                    IM_COL32(122, 122, 130, 255), kind.c_str());

        const ImVec2 trashMin(p.x + w - 24.0f, p.y + 4.0f);
        const bool trashHovered = (selected || hovered) &&
            ImGui::IsMouseHoveringRect(trashMin, ImVec2(trashMin.x + 18.0f, trashMin.y + 16.0f));
        if (selected || hovered) {
            if (trashHovered)
                dl->AddRectFilled(ImVec2(trashMin.x - 2, trashMin.y - 2),
                                  ImVec2(trashMin.x + 18, trashMin.y + 18),
                                  IM_COL32(70, 44, 46, 255), 3.0f);
            DrawTrashIcon(dl, ImVec2(trashMin.x + 1.0f, trashMin.y + 2.0f), 12.0f,
                          trashHovered ? IM_COL32(240, 140, 140, 255)
                                       : IM_COL32(140, 140, 146, 255));
        }

        if (clicked && kind == "text") {
            if (trashHovered) deleteText = index;
            else { ed.selectedText = index; ed.selectedObj = -1; ed.selectedLight = -1; ed.selectedSound = -1; }
        } else if (clicked) {
            if (trashHovered) {
                if (isLight) deleteLight = index;
                else if (isSound) deleteSound = index;
                else         deleteObj = index;
            } else {
                if (isLight) { ed.selectedText = -1; ed.selectedLight = index; ed.selectedObj = -1; ed.selectedSound = -1; ed.selectedText = -1; }
                else if (isSound) { ed.selectedText = -1; ed.selectedSound = index; ed.selectedObj = -1; ed.selectedLight = -1; }
                else         { ed.selectedText = -1; ed.selectedObj = index; ed.selectedLight = -1; ed.selectedSound = -1; ed.selectedText = -1; }
            }
        }
        ImGui::PopID();
    };

    for (int i = 0; i < (int)ed.scene.objects.size(); ++i) {
        const auto& o = ed.scene.objects[i];
        drawRow(i, o.name.c_str(), ObjectKindLabel(o, ed.renderer), ed.selectedObj == i, false, false, i);
    }
    for (int i = 0; i < (int)ed.scene.lights.size(); ++i) {
        const auto& l = ed.scene.lights[i];
        const char* typeName = (l.type == LightType::Spot) ? "spot"
                             : (l.type == LightType::Sun) ? "sun" : "point";
        drawRow(10000 + i, l.name.c_str(), typeName, ed.selectedLight == i, true, false, i);
    }
    for (int i = 0; i < (int)ed.scene.sounds.size(); ++i) {
        const auto& s = ed.scene.sounds[i];
        drawRow(20000 + i, s.name.c_str(), "sound", ed.selectedSound == i, false, true, i);
    }

    for (int i = 0; i < (int)ed.scene.texts.size(); ++i)
        drawRow(30000 + i, ed.scene.texts[i].name.c_str(), "text", ed.selectedText == i, false, false, i);

    if (ed.scene.objects.empty() && ed.scene.lights.empty() && ed.scene.sounds.empty() && ed.scene.texts.empty())
        ImGui::TextColored(kTextMuted, "  Scene is empty. Use Add.");

    if (deleteText >= 0) {
        ed.scene.removeText(deleteText);
        if (ed.selectedText == deleteText) ed.selectedText = -1;
        else if (ed.selectedText > deleteText) ed.selectedText--;
        ed.gizmoDrag.active = false;
        ed.hoverAxis = -1;
        ed.regenerate();
    }
    if (deleteObj >= 0) {
        ed.scene.removeObject(deleteObj);
        if (ed.selectedObj == deleteObj) ed.selectedObj = -1;
        else if (ed.selectedObj > deleteObj) ed.selectedObj--;
        ed.gizmoDrag.active = false;
        ed.hoverAxis = -1;
        ed.regenerate();
    }
    if (deleteLight >= 0) {
        ed.scene.removeLight(deleteLight);
        if (ed.selectedLight == deleteLight) ed.selectedLight = -1;
        else if (ed.selectedLight > deleteLight) ed.selectedLight--;
        ed.gizmoDrag.active = false;
        ed.hoverAxis = -1;
        ed.regenerate();
    }
    if (deleteSound >= 0) {
        ed.scene.removeSound(deleteSound);
        if (ed.selectedSound == deleteSound) ed.selectedSound = -1;
        else if (ed.selectedSound > deleteSound) ed.selectedSound--;
        ed.gizmoDrag.active = false;
        ed.hoverAxis = -1;
        ed.regenerate();
    }
}

static void DrawAssetsBody(Editor& ed, const std::filesystem::path& assetRoot,
                           std::filesystem::path& browserPath,
                           std::filesystem::path& selectedPath) {
    const bool canUp = !assetRoot.empty() && browserPath != assetRoot &&
                       !browserPath.parent_path().empty();
    ImGui::BeginDisabled(!canUp);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, 3));
    if (ImGui::Button("Up", ImVec2(42, 23)) && canUp) {
        browserPath = browserPath.parent_path();
        selectedPath.clear();
    }
    ImGui::PopStyleVar();
    ImGui::EndDisabled();

    ImGui::SameLine(0, 8);
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const std::string fullPath = browserPath.empty() ? "assets" : browserPath.string();
        const float maxW = std::max(60.0f, ImGui::GetContentRegionAvail().x - 4.0f);
        const std::string pathLabel = EllipsizeText(fullPath, maxW - 42.0f);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float pillH = 23.0f;
        const float pillW = std::min(maxW, ImGui::CalcTextSize(pathLabel.c_str()).x + 42.0f);
        dl->AddRectFilled(p, ImVec2(p.x + pillW, p.y + pillH), IM_COL32(24, 24, 27, 255), 4.0f);
        const float iconSize = 14.0f;
        if (gIcons.folder) {
            dl->AddImage((ImTextureID)(intptr_t)gIcons.folder,
                         ImVec2(p.x + 8.0f, p.y + (pillH - iconSize) * 0.5f),
                         ImVec2(p.x + 8.0f + iconSize, p.y + (pillH + iconSize) * 0.5f),
                         ImVec2(0, 0), ImVec2(1, 1), IM_COL32(198, 170, 112, 255));
        }
        dl->AddText(ImVec2(p.x + 28.0f, p.y + (pillH - ImGui::GetTextLineHeight()) * 0.5f),
                    IM_COL32(166, 166, 174, 255), pathLabel.c_str());
        ImGui::Dummy(ImVec2(pillW, pillH));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", fullPath.c_str());
    }

    ImGui::Dummy(ImVec2(0, 2));

    if (IconTextButton("##assetAdd", gIcons.plus, "Add", ImVec2(-1, 25)))
        ImGui::OpenPopup("##assetAdd");
    {
        const ImVec2 amin = ImGui::GetItemRectMin();
        const ImVec2 amax = ImGui::GetItemRectMax();
        DrawChevron(ImGui::GetWindowDrawList(),
                    ImVec2(amax.x - 14.0f, (amin.y + amax.y) * 0.5f), 8.0f, true,
                    IM_COL32(170, 170, 176, 255));
    }
    if (ImGui::BeginPopup("##assetAdd")) {
        if (ImGui::MenuItem("Import Model  (.obj / .fbx)")) ImportModelDialog(ed);
        if (ImGui::MenuItem("Import Texture")) ImportTextureDialog(ed);
        if (ImGui::MenuItem("Import Sound  (.mp3 / .wav / .ogg)")) ImportSoundDialog(ed);
        ImGui::EndPopup();
    }

    ImGui::Dummy(ImVec2(0, 3));

    ImGui::BeginChild("##assetTiles", ImVec2(0, 0), false);
    if (browserPath.empty()) {
        ImGui::TextDisabled("Assets folder not found.");
        ImGui::EndChild();
        return;
    }

    std::vector<std::pair<std::filesystem::path, bool>> entries;
    std::error_code ec;
    std::filesystem::directory_iterator it(browserPath, ec);
    const std::filesystem::directory_iterator end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code typeError;
        const bool isDirectory = it->is_directory(typeError);
        if (typeError) { ec = typeError; break; }
        entries.emplace_back(it->path(), isDirectory);
    }
    std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
        if (left.second != right.second) return left.second > right.second;
        return left.first.filename().string() < right.first.filename().string();
    });

    if (ec) {
        ImGui::TextDisabled("Unable to read folder: %s", ec.message().c_str());
    } else if (entries.empty()) {
        ImGui::TextDisabled("This folder is empty.");
    } else {
        const float tileW = 108.0f;
        const float tileH = 96.0f;
        const float gap = 7.0f;
        const float availW = ImGui::GetContentRegionAvail().x;
        int perRow = (int)((availW + gap) / (tileW + gap));
        if (perRow < 1) perRow = 1;

        for (int i = 0; i < (int)entries.size(); ++i) {
            const auto& entry = entries[i];
            const std::string name = entry.first.filename().string();
            const bool isDir = entry.second;
            std::string ext = entry.first.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            const bool isImage = (ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
                                  ext == ".bmp" || ext == ".tga" || ext == ".hdr");
            const bool isSelected = selectedPath == entry.first;

            ImGui::PushID(entry.first.string().c_str());
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 p = ImGui::GetCursorScreenPos();

            ImGui::InvisibleButton("##tile", ImVec2(tileW, tileH));
            const bool hovered = ImGui::IsItemHovered();
            const bool clicked = ImGui::IsItemClicked();
            const bool doubleClicked = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);

            ImU32 bg = isSelected ? IM_COL32(45, 52, 62, 255)
                                  : (hovered ? IM_COL32(38, 38, 42, 255)
                                             : IM_COL32(31, 31, 35, 255));
            dl->AddRectFilled(p, ImVec2(p.x + tileW, p.y + tileH), bg, 5.0f);
            if (isSelected)
                dl->AddRect(p, ImVec2(p.x + tileW, p.y + tileH),
                            ImGui::GetColorU32(kAccent), 5.0f, 0, 1.4f);

            const ImVec2 wellMin(p.x + 5.0f, p.y + 5.0f);
            const ImVec2 wellMax(p.x + tileW - 5.0f, p.y + 61.0f);
            dl->AddRectFilled(wellMin, wellMax, IM_COL32(22, 22, 25, 255), 4.0f);

            int thumbW = 0, thumbH = 0;
            const GLuint thumb = isImage ? ThumbnailForFile(entry.first, &thumbW, &thumbH) : 0;
            if (thumb) {
                
                ImVec2 imgMin = wellMin;
                ImVec2 imgMax = wellMax;
                if (thumbW > 0 && thumbH > 0) {
                    const float wellW = wellMax.x - wellMin.x;
                    const float wellH = wellMax.y - wellMin.y;
                    const float fit = std::min(wellW / (float)thumbW, wellH / (float)thumbH);
                    const float drawW = std::max(1.0f, thumbW * fit);
                    const float drawH = std::max(1.0f, thumbH * fit);
                    const ImVec2 center((wellMin.x + wellMax.x) * 0.5f,
                                        (wellMin.y + wellMax.y) * 0.5f);
                    imgMin = ImVec2(center.x - drawW * 0.5f, center.y - drawH * 0.5f);
                    imgMax = ImVec2(center.x + drawW * 0.5f, center.y + drawH * 0.5f);
                }
                dl->AddImageRounded((ImTextureID)(intptr_t)thumb, imgMin, imgMax,
                                    ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, 255), 4.0f);
            } else {
                const ImU32 iconCol = isDir ? IM_COL32(209, 180, 121, 255)
                                            : IM_COL32(164, 169, 180, 255);
                const ImVec2 center((wellMin.x + wellMax.x) * 0.5f,
                                    (wellMin.y + wellMax.y) * 0.5f);
                if (isDir && gIcons.folder) {
                    const float iconSize = 34.0f;
                    dl->AddImage((ImTextureID)(intptr_t)gIcons.folder,
                                 ImVec2(center.x - iconSize * 0.5f, center.y - iconSize * 0.5f),
                                 ImVec2(center.x + iconSize * 0.5f, center.y + iconSize * 0.5f),
                                 ImVec2(0, 0), ImVec2(1, 1), iconCol);
                } else if (ext == ".scr" && gIcons.script) {
                    const float iconSize = 30.0f;
                    dl->AddImage((ImTextureID)(intptr_t)gIcons.script,
                                 ImVec2(center.x - iconSize * 0.5f, center.y - iconSize * 0.5f),
                                 ImVec2(center.x + iconSize * 0.5f, center.y + iconSize * 0.5f),
                                 ImVec2(0, 0), ImVec2(1, 1), iconCol);
                } else if ((ext == ".mp3" || ext == ".wav" || ext == ".ogg" || ext == ".flac") &&
                           gIcons.sound) {
                    const float iconSize = 32.0f;
                    dl->AddImage((ImTextureID)(intptr_t)gIcons.sound,
                                 ImVec2(center.x - iconSize * 0.5f, center.y - iconSize * 0.5f),
                                 ImVec2(center.x + iconSize * 0.5f, center.y + iconSize * 0.5f),
                                 ImVec2(0, 0), ImVec2(1, 1), iconCol);
                } else {
                    DrawAssetGlyph(dl, center, 32.0f, isDir, ext, iconCol);
                }
            }

            const std::string label = EllipsizeText(name, tileW - 12.0f);
            const float labelW = ImGui::CalcTextSize(label.c_str()).x;
            dl->AddText(ImVec2(p.x + (tileW - labelW) * 0.5f, p.y + tileH - 24.0f),
                        isSelected ? IM_COL32(240, 240, 244, 255) : IM_COL32(198, 198, 204, 255),
                        label.c_str());

            if (hovered) ImGui::SetTooltip("%s", entry.first.string().c_str());

            if (clicked) selectedPath = entry.first;

            if (doubleClicked) {
                if (isDir) {
                    browserPath = entry.first;
                    selectedPath.clear();
                } else if (ext == ".obj" || ext == ".fbx") {
                    LoadModelFile(ed, entry.first.string());
                } else if (isImage) {
                    RegisterTextureFile(ed, entry.first.string());
                } else if (ext == ".mp3" || ext == ".wav" || ext == ".ogg" || ext == ".flac") {
                    RegisterSoundFile(ed, entry.first.string());
                }
            }

            ImGui::PopID();
            if ((i + 1) % perRow != 0 && i + 1 < (int)entries.size())
                ImGui::SameLine(0, gap);
        }
    }
    ImGui::EndChild();
}

static std::filesystem::path ProjectManifestPath(const std::filesystem::path& root) {
    return root / "project.vek";
}

static bool HasProjectManifest(const std::filesystem::path& root) {
    std::error_code ec;
    return std::filesystem::is_regular_file(ProjectManifestPath(root), ec) && !ec;
}

static bool ReadProjectManifest(const std::filesystem::path& root,
                                std::filesystem::path& scenePath,
                                std::string& error) {
    std::ifstream manifest(ProjectManifestPath(root));
    if (!manifest) {
        error = "Unable to open project.vek.";
        return false;
    }

    std::string header;
    int version = 0;
    if (!(manifest >> header >> version) || header != "vek" || version != 1) {
        error = "Unsupported or invalid project.vek format.";
        return false;
    }

    std::string sceneName;
    std::string key;
    while (manifest >> key) {
        if (key != "scene" || !(manifest >> std::quoted(sceneName))) {
            error = "Invalid project.vek entry.";
            return false;
        }
    }
    if (sceneName.empty()) {
        error = "project.vek does not specify a scene.";
        return false;
    }

    const std::filesystem::path relativeScene(sceneName);
    if (relativeScene.is_absolute() || relativeScene.has_root_name()) {
        error = "The project scene path must be relative to the project folder.";
        return false;
    }
    for (const auto& part : relativeScene.lexically_normal()) {
        if (part == "..") {
            error = "The project scene path cannot leave the project folder.";
            return false;
        }
    }

    scenePath = root / relativeScene;
    std::ifstream sceneFile(scenePath, std::ios::binary);
    if (!sceneFile) {
        error = "Unable to open the scene file specified by project.vek.";
        return false;
    }
    error.clear();
    return true;
}

static std::filesystem::path LastProjectSettingsPath() {
    const char* appData = std::getenv("APPDATA");
    if (appData && *appData) return std::filesystem::path(appData) / "Vektor Engine" / "last_project.txt";
    const char* home = std::getenv("HOME");
    if (home && *home) return std::filesystem::path(home) / ".vektor_engine" / "last_project.txt";
    return std::filesystem::current_path() / "last_project.txt";
}

static std::filesystem::path LoadLastProjectDirectory() {
    std::ifstream settings(LastProjectSettingsPath());
    std::string savedPath;
    if (!settings || !std::getline(settings, savedPath) || savedPath.empty()) return {};

    std::filesystem::path root(savedPath);
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec) || ec || !HasProjectManifest(root)) return {};
    return std::filesystem::absolute(root, ec).lexically_normal();
}

static bool StoreLastProjectDirectory(const std::filesystem::path& root) {
    const std::filesystem::path settingsPath = LastProjectSettingsPath();
    std::error_code ec;
    std::filesystem::create_directories(settingsPath.parent_path(), ec);
    if (ec) return false;
    std::ofstream settings(settingsPath, std::ios::trunc);
    if (!settings) return false;
    settings << root.string() << '\n';
    return static_cast<bool>(settings);
}

static bool LoadProjectDirectory(Editor& ed, const std::filesystem::path& root,
                                 std::string& error) {
    if (!HasProjectManifest(root)) {
        error.clear();
        return true;
    }

    std::filesystem::path scenePath;
    if (!ReadProjectManifest(root, scenePath, error)) return false;
    std::ifstream sceneFile(scenePath, std::ios::binary);
    if (!sceneFile) {
        error = "Unable to read the scene file specified by project.vek.";
        return false;
    }

    const std::string script((std::istreambuf_iterator<char>(sceneFile)),
                             std::istreambuf_iterator<char>());
    ed.scene.loadScript(script);
    ed.renderer.reloadAssets(ed.scene.models, ed.scene.textures);
    ed.selectedObj = -1;
    ed.selectedLight = -1;
    ed.selectedSound = -1; ed.selectedText = -1;
    ed.scriptText = script;
    ed.scriptRegen = true;
    ed.resetHistory();
    error.clear();
    return true;
}

static std::string UniqueNamePrefix(std::string name) {
    while (!name.empty() && std::isdigit(static_cast<unsigned char>(name.back())))
        name.pop_back();
    return name.empty() ? "item" : name;
}

static bool CopySelection(Editor& ed) {
    if (ed.selectedObj >= 0 && ed.selectedObj < static_cast<int>(ed.scene.objects.size())) {
        ed.clipboardObject = ed.scene.objects[ed.selectedObj];
        ed.clipboardKind = ClipboardKind::Object;
    } else if (ed.selectedLight >= 0 && ed.selectedLight < static_cast<int>(ed.scene.lights.size())) {
        ed.clipboardLight = ed.scene.lights[ed.selectedLight];
        ed.clipboardKind = ClipboardKind::Light;
    } else if (ed.selectedSound >= 0 && ed.selectedSound < static_cast<int>(ed.scene.sounds.size())) {
        ed.clipboardSound = ed.scene.sounds[ed.selectedSound];
        ed.clipboardKind = ClipboardKind::Sound;
    } else if (ed.selectedText >= 0 && ed.selectedText < static_cast<int>(ed.scene.texts.size())) {
        ed.clipboardText = ed.scene.texts[ed.selectedText];
        ed.clipboardKind = ClipboardKind::Text;
    } else {
        return false;
    }
    ed.clipboardPasteCount = 0;
    return true;
}

static bool PasteSelection(Editor& ed) {
    const float offset = static_cast<float>(++ed.clipboardPasteCount);
    if (ed.clipboardKind != ClipboardKind::None) ed.selectedText = -1;
    if (ed.clipboardKind == ClipboardKind::Object) {
        SceneObject object = ed.clipboardObject;
        object.name = ed.scene.makeUniqueName(UniqueNamePrefix(object.name));
        object.pos.x += offset;
        ed.scene.objects.push_back(object);
        ed.selectedObj = static_cast<int>(ed.scene.objects.size()) - 1;
        ed.selectedLight = -1;
        ed.selectedSound = -1; ed.selectedText = -1;
    } else if (ed.clipboardKind == ClipboardKind::Light) {
        Light light = ed.clipboardLight;
        light.name = ed.scene.makeUniqueName(UniqueNamePrefix(light.name));
        light.pos.x += offset;
        ed.scene.lights.push_back(light);
        ed.selectedLight = static_cast<int>(ed.scene.lights.size()) - 1;
        ed.selectedObj = -1;
        ed.selectedSound = -1; ed.selectedText = -1;
    } else if (ed.clipboardKind == ClipboardKind::Sound) {
        SoundObject sound = ed.clipboardSound;
        sound.name = ed.scene.makeUniqueName(UniqueNamePrefix(sound.name));
        sound.pos.x += offset;
        ed.scene.sounds.push_back(sound);
        ed.selectedSound = static_cast<int>(ed.scene.sounds.size()) - 1;
        ed.selectedObj = -1;
        ed.selectedLight = -1;
        if (ed.audio.ready() && !sound.path.empty())
            ed.audio.load(sound.name, sound.path);
    } else if (ed.clipboardKind == ClipboardKind::Text &&
               static_cast<int>(ed.scene.texts.size()) < MAX_SCENE_TEXTS) {
        TextObject text = ed.clipboardText;
        text.name = ed.scene.makeUniqueName(UniqueNamePrefix(text.name));
        text.pos.x += offset;
        ed.scene.texts.push_back(text);
        ed.selectedText = static_cast<int>(ed.scene.texts.size()) - 1;
        ed.selectedObj = -1;
        ed.selectedLight = -1;
        ed.selectedSound = -1;
    } else {
        --ed.clipboardPasteCount;
        return false;
    }
    ed.regenerate();
    return true;
}

static bool DeleteSelection(Editor& ed) {
    if (ed.selectedObj >= 0 && ed.selectedObj < static_cast<int>(ed.scene.objects.size())) {
        ed.scene.removeObject(ed.selectedObj);
    } else if (ed.selectedLight >= 0 && ed.selectedLight < static_cast<int>(ed.scene.lights.size())) {
        ed.scene.removeLight(ed.selectedLight);
    } else if (ed.selectedSound >= 0 && ed.selectedSound < static_cast<int>(ed.scene.sounds.size())) {
        ed.scene.removeSound(ed.selectedSound);
    } else if (ed.selectedText >= 0 && ed.selectedText < static_cast<int>(ed.scene.texts.size())) {
        ed.scene.removeText(ed.selectedText);
    } else {
        return false;
    }
    ed.selectedObj = -1;
    ed.selectedLight = -1;
    ed.selectedSound = -1; ed.selectedText = -1;
    ed.gizmoDrag.active = false;
    ed.hoverAxis = -1;
    ed.regenerate();
    return true;
}

int main() {
    if (!glfwInit()) return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif

    glfwWindowHint(GLFW_DECORATED, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(1400, 800, "Vektor Engine", nullptr, nullptr);
    if (!win) return 1;
    glfwSetWindowSizeLimits(win, 720, 480, GLFW_DONT_CARE, GLFW_DONT_CARE);
    SetWindowIconFromFile(win, "logo.png");
#ifdef _WIN32
    {
        HWND hwnd = glfwGetWin32Window(win);
        BOOL useDarkTitle = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE,
                              &useDarkTitle, sizeof(useDarkTitle));
    }
#endif
    glfwMakeContextCurrent(win);
    glfwSwapInterval(1);
#ifdef _WIN32
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
#endif

    glewExperimental = GL_TRUE;
    if (glewInit() != GLEW_OK) return 1;
    glGetError();

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    gFontBody = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 15.0f);
    if (!gFontBody) gFontBody = io.Fonts->AddFontDefault();
    gFontSemibold = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\seguisb.ttf", 15.0f);
    if (!gFontSemibold) gFontSemibold = gFontBody;
    gFontWorld = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 48.0f);
    gFontMono = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\consola.ttf", 14.0f);
    if (!gFontMono) gFontMono = gFontBody;
    io.FontDefault = gFontBody;

    ApplyLauraTheme();
    ImGui_ImplGlfw_InitForOpenGL(win, true);
    ImGui_ImplOpenGL3_Init("#version 330 core");

    Editor ed;
    ed.renderer.init();
    if (!ed.audio.init())
        std::fprintf(stderr, "[audio] continuing without sound\n");
    ed.scene.audio = &ed.audio;

    LoadUIAsset("logo.png", gIcons.logo);
    LoadUIAsset("play.png", gIcons.play);
    LoadUIAsset("folder.png", gIcons.folder);
    LoadUIAsset("box.png", gIcons.box);
    LoadUIAsset("plus.png", gIcons.plus);
    LoadUIAsset("hirearchy.png", gIcons.hierarchy);
    LoadUIAsset("settings.png", gIcons.settings);
    LoadUIAsset("light.png", gIcons.light);
    LoadUIAsset("material.png", gIcons.material);
    LoadUIAsset("script.png", gIcons.script);
    LoadUIAsset("move.png", gIcons.move);
    LoadUIAsset("scale.png", gIcons.scale);
    LoadUIAsset("sound.png", gIcons.sound);

    std::filesystem::path assetRoot = FindAssetsDirectory();
    std::filesystem::path assetBrowserPath = assetRoot;
    std::filesystem::path selectedAssetPath;

    bool projectChosen = false;
    std::string projectError;
    std::string projectStatus;
    char projectPathBuf[1024] = {0};
    {
        const std::filesystem::path lastProject = LoadLastProjectDirectory();
        const std::string initialProject = !lastProject.empty()
            ? lastProject.string()
            : assetRoot.empty() ? std::filesystem::current_path().string() : assetRoot.string();
        std::snprintf(projectPathBuf, sizeof(projectPathBuf), "%s", initialProject.c_str());
    }
    bool focusProjectPath = true;

    auto acceptProject = [&]() {
        std::error_code ec;
        std::filesystem::path path(projectPathBuf);
        if (path.empty() || !std::filesystem::is_directory(path, ec) || ec) {
            projectError = "Folder not found. Please check the path.";
            return false;
        }
        const std::filesystem::path absolute = std::filesystem::absolute(path, ec);
        const std::filesystem::path projectRoot = (ec ? path : absolute).lexically_normal();
        std::string loadError;
        if (!LoadProjectDirectory(ed, projectRoot, loadError)) {
            projectError = loadError;
            return false;
        }
        assetRoot = projectRoot;
        assetBrowserPath = assetRoot;
        selectedAssetPath.clear();
        projectError.clear();
        projectStatus.clear();
        projectChosen = true;
        if (HasProjectManifest(assetRoot) && !StoreLastProjectDirectory(assetRoot))
            std::fprintf(stderr, "[project] unable to save last project location\n");
        const std::string title = "Vektor Engine  -  " + assetRoot.filename().string();
        glfwSetWindowTitle(win, title.c_str());
        return true;
    };

    ed.scene.addObject(ObjType::Cube, Vec3(0, 0.5f, 0), {1,1,1}, {0.85f,0.55f,0.35f});
    ed.scene.addObject(ObjType::Sphere, Vec3(2, 0.5f, 0), {1,1,1}, {0.40f,0.65f,0.90f});
    ed.scene.addPointLight(Vec3(-2, 3, 2), {1.0f,0.95f,0.85f}, 12.0f);
    ed.regenerate();
    ed.resetHistory();

    char scriptBuf[16384] = {0};
    double lastTime = glfwGetTime();
    int rightTab = 0;

    auto applyScript = [&]() {
        ed.scene.loadScript(scriptBuf);
        ed.renderer.reloadAssets(ed.scene.models, ed.scene.textures);
        ed.selectedObj = -1;
        ed.selectedLight = -1;
        ed.gizmoDrag.active = false;
        ed.hoverAxis = -1;
        ed.scriptText = scriptBuf;
        ed.commitHistory();
    };

    auto saveProject = [&]() {
        if (assetRoot.empty()) {
            projectStatus = "No project folder is open.";
            return false;
        }
        std::error_code ec;
        std::filesystem::create_directories(assetRoot, ec);
        if (ec) {
            projectStatus = "Unable to create the project folder: " + ec.message();
            return false;
        }

        const std::filesystem::path scenePath = assetRoot / "scene.scr";
        std::ofstream sceneFile(scenePath, std::ios::binary | std::ios::trunc);
        if (!sceneFile) {
            projectStatus = "Unable to write scene.scr.";
            return false;
        }
        sceneFile.write(scriptBuf, static_cast<std::streamsize>(std::strlen(scriptBuf)));
        sceneFile.close();
        if (!sceneFile) {
            projectStatus = "Unable to finish writing scene.scr.";
            return false;
        }

        std::ofstream manifest(ProjectManifestPath(assetRoot), std::ios::trunc);
        if (!manifest) {
            projectStatus = "Unable to write project.vek.";
            return false;
        }
        manifest << "vek 1\nscene \"scene.scr\"\n";
        manifest.close();
        if (!manifest) {
            projectStatus = "Unable to finish writing project.vek.";
            return false;
        }

        if (!StoreLastProjectDirectory(assetRoot)) {
            projectStatus = "Project saved, but the last project location could not be saved.";
            return true;
        }
        projectStatus = "Project saved.";
        return true;
    };

    auto focusSelection = [&]() {
        Vec3 target{0,0,0};
        bool hasTarget = false;
        if (ed.selectedObj >= 0 && ed.selectedObj < (int)ed.scene.objects.size()) {
            target = ed.scene.objects[ed.selectedObj].pos;
            hasTarget = true;
        } else if (ed.selectedLight >= 0 && ed.selectedLight < (int)ed.scene.lights.size()) {
            target = ed.scene.lights[ed.selectedLight].pos;
            hasTarget = true;
        } else if (ed.selectedSound >= 0 && ed.selectedSound < (int)ed.scene.sounds.size()) {
            target = ed.scene.sounds[ed.selectedSound].pos;
            hasTarget = true;
        } else if (ed.selectedText >= 0 && ed.selectedText < (int)ed.scene.texts.size()) {
            target = ed.scene.texts[ed.selectedText].pos;
            hasTarget = true;
        }
        if (!hasTarget) return;
        Vec3 dir = normalize(target - ed.camera.pos);
        ed.camera.yaw = std::atan2(dir.x, -dir.z) * 180.0f / 3.14159265f;
        ed.camera.pitch = std::asin(std::clamp(dir.y, -1.0f, 1.0f)) * 180.0f / 3.14159265f;
        ed.camera.pos = target - dir * 5.0f;
    };

    while (!glfwWindowShouldClose(win)) {
        glfwPollEvents();
        double now = glfwGetTime();
        float dt = (float)(now - lastTime);
        if (dt > 0.1f) dt = 0.1f;
        lastTime = now;

        int winW, winH;
        glfwGetFramebufferSize(win, &winW, &winH);

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        if (ed.scriptRegen) {
            std::strncpy(scriptBuf, ed.scriptText.c_str(), sizeof(scriptBuf)-1);
            scriptBuf[sizeof(scriptBuf)-1] = '\0';
            ed.scriptRegen = false;
        }

        if (!projectChosen) {
            DrawAppTitleBar(win, gIcons.logo, "Open Project", false, []() {});

            ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                                    ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(ImVec2(520, 0), ImGuiCond_Always);
            ImGui::Begin("Open Project", nullptr,
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);

            ImGui::TextColored(kTextMuted, "Choose the project folder to open.");
            ImGui::Dummy(ImVec2(0, 6));
            ImGui::TextUnformatted("Project folder");
            ImGui::Dummy(ImVec2(0, 2));

            if (focusProjectPath) {
                ImGui::SetKeyboardFocusHere();
                focusProjectPath = false;
            }
            ImGui::SetNextItemWidth(-1);
            bool open = ImGui::InputText("##projectPath", projectPathBuf, sizeof(projectPathBuf),
                                         ImGuiInputTextFlags_EnterReturnsTrue);

            ImGui::Dummy(ImVec2(0, 2));
            if (ImGui::Button("Browse...", ImVec2(96, 26))) {
                const std::string chosen = BrowseForFolderDialog("Select project folder");
                if (!chosen.empty()) {
                    std::snprintf(projectPathBuf, sizeof(projectPathBuf), "%s", chosen.c_str());
                    projectError.clear();
                }
            }
            ImGui::SameLine(0, 6);
            ImGui::PushStyleColor(ImGuiCol_Button, kAccent);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kAccentHover);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.18f, 0.42f, 0.80f, 1.0f));
            if (ImGui::Button("Open", ImVec2(96, 26))) open = true;
            ImGui::PopStyleColor(3);
            ImGui::SameLine(0, 6);
            if (ImGui::Button("Cancel", ImVec2(96, 26)))
                glfwSetWindowShouldClose(win, GLFW_TRUE);

            if (!projectError.empty()) {
                ImGui::Dummy(ImVec2(0, 2));
                ImGui::TextColored(ImVec4(0.90f, 0.36f, 0.36f, 1.0f), "%s", projectError.c_str());
            }
            ImGui::Dummy(ImVec2(0, 4));
            ImGui::Separator();
            ImGui::TextColored(kTextMuted, "The Assets panel will show the files in this folder.");
            ImGui::End();

            if (open) acceptProject();

            HandleWindowBorderResize(win);

            ImGui::Render();
            glViewport(0, 0, winW, winH);
            glClearColor(0.09f, 0.09f, 0.09f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            glfwSwapBuffers(win);
            continue;
        }

        const std::string projectLabel = assetRoot.empty()
            ? std::string("No Project")
            : assetRoot.filename().string();
        DrawAppTitleBar(win, gIcons.logo, projectLabel, true, [&]() {
            if (ImGui::BeginMenu("File")) {
                if (ImGui::MenuItem("Import Model...")) ImportModelDialog(ed);
                if (ImGui::MenuItem("Import Texture...")) ImportTextureDialog(ed);
                if (ImGui::MenuItem("Import Sound...")) ImportSoundDialog(ed);
                ImGui::Separator();
                if (ImGui::MenuItem("Save Project", "Ctrl+S")) saveProject();
                if (ImGui::MenuItem("Apply & Recompile")) applyScript();
                ImGui::Separator();
                if (!projectStatus.empty())
                    ImGui::TextColored(projectStatus == "Project saved." ? kTextMuted
                                      : ImVec4(0.90f, 0.36f, 0.36f, 1.0f), "%s",
                                      projectStatus.c_str());
                if (ImGui::MenuItem("Exit")) glfwSetWindowShouldClose(win, GLFW_TRUE);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Edit")) {
                ImGui::BeginDisabled(ed.undoHistory.empty());
                if (ImGui::MenuItem("Undo", "Ctrl+Z")) ed.undo();
                ImGui::EndDisabled();
                ImGui::BeginDisabled(ed.redoHistory.empty());
                if (ImGui::MenuItem("Redo", "Ctrl+Y")) ed.redo();
                ImGui::EndDisabled();
                ImGui::Separator();
                if (ImGui::MenuItem("Cut", "Ctrl+X")) {
                    if (CopySelection(ed)) DeleteSelection(ed);
                }
                if (ImGui::MenuItem("Copy", "Ctrl+C")) CopySelection(ed);
                ImGui::BeginDisabled(ed.clipboardKind == ClipboardKind::None);
                if (ImGui::MenuItem("Paste", "Ctrl+V")) PasteSelection(ed);
                ImGui::EndDisabled();
                if (ImGui::MenuItem("Duplicate", "Ctrl+D")) {
                    if (CopySelection(ed)) PasteSelection(ed);
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("View")) {
                if (ImGui::MenuItem("Reset Camera")) {
                    ed.camera.pos = Vec3(4.0f, 4.0f, 6.0f);
                    ed.camera.yaw = -33.7f;
                    ed.camera.pitch = -25.5f;
                    ed.camera.speed = 8.0f;
                }
                if (ImGui::MenuItem("Focus Selection", "F")) focusSelection();
                ImGui::Separator();
                if (ImGui::MenuItem("Move Gizmo", "1", ed.gizmoMode == GizmoMode::Move))
                    ed.gizmoMode = GizmoMode::Move;
                if (ImGui::MenuItem("Scale Gizmo", "2", ed.gizmoMode == GizmoMode::Scale))
                    ed.gizmoMode = GizmoMode::Scale;
                ImGui::EndMenu();
            }
        });

        ImGui::SetNextWindowPos(ImVec2(0, kTitleBarHeight));
        ImGui::SetNextWindowSize(ImVec2(ImGui::GetIO().DisplaySize.x,
                                       ImGui::GetIO().DisplaySize.y - kTitleBarHeight));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.058f, 0.058f, 0.062f, 1.0f));
        ImGui::Begin("Host", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();

        const float leftW = 250.0f;
        const float rightW = 306.0f;
        const float bottomH = 200.0f;
        const float gap = 6.0f;

        const ImVec2 root = ImGui::GetCursorScreenPos();
        const float availW = ImGui::GetContentRegionAvail().x;
        const float availH = ImGui::GetContentRegionAvail().y;
        const float topH = std::max(180.0f, availH - bottomH - gap);
        const float bottomActualH = std::max(120.0f, availH - topH - gap);
        const float centerW = std::max(220.0f, availW - leftW - rightW - gap * 2.0f);
        const float bottomW = std::max(260.0f, availW - rightW - gap);

        ImGui::SetCursorScreenPos(root);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::BeginChild("##panelHierarchy", ImVec2(leftW, topH), true);
        ImGui::PopStyleVar();
        {
            PanelTabDef tabs[] = {{"Scene Hierarchy", gIcons.hierarchy}};
            PanelHeader(tabs, 1, 0);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10, 8));
            ImGui::BeginChild("##hierpBody", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
            ImGui::PopStyleVar();
            DrawHierarchyBody(ed);
            ImGui::EndChild();
        }
        ImGui::EndChild();

        ImGui::SetCursorScreenPos(ImVec2(root.x + leftW + gap, root.y));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::BeginChild("##panelViewport", ImVec2(centerW, topH), true);
        ImGui::PopStyleVar();
        {
            PanelTabDef tabs[] = {{"Viewport", gIcons.box}};
            PanelHeader(tabs, 1, 0);

            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
            ImGui::BeginChild("##vpBody", ImVec2(0, 0), false);
            ImGui::PopStyleVar();

            const ImVec2 vpSize = ImGui::GetContentRegionAvail();
            const int vpW = (int)vpSize.x;
            const int vpH = (int)vpSize.y;

            if (vpW > 4 && vpH > 4) {
                ed.renderer.resizeFBO(vpW, vpH);
                bool hovered = ImGui::IsWindowHovered();
                ImGuiIO& gio = ImGui::GetIO();

                if (!gio.WantCaptureKeyboard && !gio.WantTextInput && gio.KeyCtrl) {
                    if (ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
                        if (gio.KeyShift) ed.redo();
                        else ed.undo();
                    } else if (ImGui::IsKeyPressed(ImGuiKey_Y, false)) {
                        ed.redo();
                    } else if (ImGui::IsKeyPressed(ImGuiKey_C, false)) {
                        CopySelection(ed);
                    } else if (ImGui::IsKeyPressed(ImGuiKey_X, false)) {
                        if (CopySelection(ed)) DeleteSelection(ed);
                    } else if (ImGui::IsKeyPressed(ImGuiKey_V, false)) {
                        PasteSelection(ed);
                    } else if (ImGui::IsKeyPressed(ImGuiKey_D, false)) {
                        if (CopySelection(ed)) PasteSelection(ed);
                    } else if (ImGui::IsKeyPressed(ImGuiKey_S, false)) {
                        saveProject();
                    }
                }

                if (hovered && !gio.WantCaptureKeyboard && !gio.KeyCtrl) {
                    std::vector<std::string> triggeredKeys;
                    for (const auto& event : ed.scene.scriptEvents) {
                        if (event.type != "key" ||
                            std::find(triggeredKeys.begin(), triggeredKeys.end(), event.key) != triggeredKeys.end())
                            continue;
                        const ImGuiKey key = scriptKeyToImGuiKey(event.key);
                        if (key != ImGuiKey_None && ImGui::IsKeyPressed(key, false)) {
                            triggeredKeys.push_back(event.key);
                            ed.scene.runKeyEvent(event.key);
                        }
                    }
                }
                ed.scene.runFrameEvents(dt);

                if (hovered) {
                    if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
                        ed.camera.yaw += gio.MouseDelta.x * 0.15f;
                        ed.camera.pitch -= gio.MouseDelta.y * 0.15f;
                        ed.camera.pitch = std::clamp(ed.camera.pitch, -89.0f, 89.0f);
                    }
                    if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
                        ImVec2 d = ImGui::GetMouseDragDelta(ImGuiMouseButton_Middle);
                        float panSpeed = ed.camera.speed * 0.005f;
                        ed.camera.pos -= ed.camera.right() * (d.x * panSpeed);
                        ed.camera.pos += ed.camera.up() * (d.y * panSpeed);
                        ImGui::ResetMouseDragDelta(ImGuiMouseButton_Middle);
                    }
                    if (gio.MouseWheel != 0.0f) {
                        ed.camera.speed *= std::pow(1.2f, gio.MouseWheel);
                        ed.camera.speed = std::clamp(ed.camera.speed, 0.1f, 100.0f);
                    }
                }

                bool rightMouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Right);
                if ((hovered || rightMouseDown) && !gio.WantTextInput && !gio.KeyCtrl) {
                    float moveSpeed = ed.camera.speed * dt;
                    if (ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift))
                        moveSpeed *= 4.0f;
                    if (ImGui::IsKeyDown(ImGuiKey_W)) ed.camera.pos += ed.camera.forward() * moveSpeed;
                    if (ImGui::IsKeyDown(ImGuiKey_S)) ed.camera.pos -= ed.camera.forward() * moveSpeed;
                    if (ImGui::IsKeyDown(ImGuiKey_A)) ed.camera.pos -= ed.camera.right() * moveSpeed;
                    if (ImGui::IsKeyDown(ImGuiKey_D)) ed.camera.pos += ed.camera.right() * moveSpeed;
                    if (ImGui::IsKeyDown(ImGuiKey_E)) ed.camera.pos += ed.camera.up() * moveSpeed;
                    if (ImGui::IsKeyDown(ImGuiKey_Q)) ed.camera.pos -= ed.camera.up() * moveSpeed;
                }

                if (!gio.WantCaptureKeyboard && ImGui::IsKeyPressed(ImGuiKey_F))
                    focusSelection();

                if (!gio.WantCaptureKeyboard && !gio.WantTextInput) {
                    if (ImGui::IsKeyPressed(ImGuiKey_1, false)) ed.gizmoMode = GizmoMode::Move;
                    if (ImGui::IsKeyPressed(ImGuiKey_2, false)) ed.gizmoMode = GizmoMode::Scale;
                }

                float aspect = (float)vpW / (float)vpH;
                Mat4 proj = Mat4::perspective(60.0f * 3.14159265f / 180.0f, aspect, 0.05f, 500.0f);
                Mat4 view = ed.camera.view();
                Vec3 camPos = ed.camera.pos;

                ed.renderer.setLights(ed.scene.lights);
                ed.renderer.bindFBO();
                ed.renderer.beginFrame(view, proj, camPos);
                glClearColor(0.08f, 0.08f, 0.08f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

                ed.renderer.drawGrid();
                for (auto& o : ed.scene.objects) {
                    if (o.collisionOnly) {
                        ed.renderer.drawWireAABB(o.pos - o.size*0.5f, o.pos + o.size*0.5f, Vec3(0.2f,0.8f,1.0f));
                        continue;
                    }
                    Mat4 M = modelMatrix(o);
                    const char* prim = o.modelId.empty() ? ((o.type == ObjType::Sphere) ? "sphere" : (o.type == ObjType::Quad) ? "quad" : "cube") : o.modelId.c_str();
                    const Material* material = nullptr;
                    if (!o.materialId.empty()) {
                        auto mit = ed.scene.materials.find(o.materialId);
                        if (mit != ed.scene.materials.end()) material = &mit->second;
                    }
                    Vec3 color = o.color;
                    MaterialParams materialParams;
                    if (material) {
                        color = Vec3(color.x * material->color.x,
                                     color.y * material->color.y,
                                     color.z * material->color.z);
                        materialParams.texId = material->texId;
                        materialParams.normalTexId = material->normalTexId;
                        materialParams.metallic = material->metallic;
                        materialParams.smoothness = material->smoothness;
                        materialParams.reflectivity = material->reflectivity;
                        materialParams.tiling = material->tiling;
                    }
                    if (ed.renderer.hasFBXModel(prim))
                        ed.renderer.drawFBXModel(prim, M, color, o.materialTexIds, o.uvScale,
                                                 o.textureWrap, o.textureFilter,
                                                 material ? &materialParams : nullptr);
                    else
                        ed.renderer.drawMesh(prim, M, color, materialParams, o.uvScale,
                                             o.textureWrap, o.textureFilter);
                }

                for (auto& l : ed.scene.lights) {
                    if (l.type == LightType::Sun) continue;
                    ed.renderer.drawWireSphere(l.pos, 0.32f, l.color * 1.3f, 12);
                    if (l.type == LightType::Point)
                        ed.renderer.drawWireSphere(l.pos, l.range, l.color * 0.35f, 24);
                    if (l.type == LightType::Spot) {
                        float L = 1.2f;
                        float rad = L * std::tan(l.outerDeg * 3.14159265f / 180.0f);
                        Vec3 d = normalize(l.dir);
                        Vec3 up = std::fabs(d.y) < 0.99f ? Vec3(0,1,0) : Vec3(1,0,0);
                        Vec3 r1 = normalize(cross(d, up));
                        Vec3 r2 = cross(d, r1);
                        Vec3 tip = l.pos + d * L;
                        std::vector<float> segs;
                        const int N = 16;
                        for (int i = 0; i < N; ++i) {
                            float a0 = 6.2831853f * i / N, a1 = 6.2831853f * (i+1) / N;
                            Vec3 p0 = tip + (r1*std::cos(a0) + r2*std::sin(a0)) * rad;
                            Vec3 p1 = tip + (r1*std::cos(a1) + r2*std::sin(a1)) * rad;
                            segs.insert(segs.end(), {p0.x,p0.y,p0.z, 0,1,0, 0,0, p1.x,p1.y,p1.z, 0,1,0, 0,0});
                            segs.insert(segs.end(), {l.pos.x,l.pos.y,l.pos.z, 0,1,0, 0,0, p0.x,p0.y,p0.z, 0,1,0, 0,0});
                        }
                        ed.renderer.drawLineSegments(segs, l.color * 0.9f);
                    }
                }

                if (ed.selectedObj >= 0 && ed.selectedObj < (int)ed.scene.objects.size()) {
                    auto& o = ed.scene.objects[ed.selectedObj];
                    drawObjectOutline(ed.renderer, o, Vec3(1.0f, 0.75f, 0.22f));
                }
                if (ed.selectedLight >= 0 && ed.selectedLight < (int)ed.scene.lights.size()) {
                    auto& l = ed.scene.lights[ed.selectedLight];
                    if (l.type != LightType::Sun)
                        ed.renderer.drawWireSphere(l.pos, 0.45f, Vec3(1.0f, 0.85f, 0.20f), 12);
                }

                {
                    bool hasGizmo = false;
                    bool gizmoIsLight = false;
                    Vec3 gizmoOrigin{0, 0, 0};
                    if (ed.selectedObj >= 0 && ed.selectedObj < (int)ed.scene.objects.size()) {
                        gizmoOrigin = ed.scene.objects[ed.selectedObj].pos;
                        hasGizmo = true;
                    } else if (ed.selectedLight >= 0 && ed.selectedLight < (int)ed.scene.lights.size()) {
                        gizmoOrigin = ed.scene.lights[ed.selectedLight].pos;
                        hasGizmo = true;
                        gizmoIsLight = true;
                    } else if (ed.selectedText >= 0 && ed.selectedText < (int)ed.scene.texts.size()) {
                        gizmoOrigin = ed.scene.texts[ed.selectedText].pos;
                        hasGizmo = true;
                        gizmoIsLight = true;   // move only
                    }
                    if (hasGizmo) {
                        const Vec3 gizmoRot = (!gizmoIsLight && ed.gizmoMode == GizmoMode::Scale)
                            ? ed.scene.objects[ed.selectedObj].rot
                            : Vec3(0, 0, 0);
                        drawGizmo(ed.renderer, gizmoOrigin,
                                  gizmoIsLight ? GizmoMode::Move : ed.gizmoMode,
                                  ed.hoverAxis,
                                  ed.gizmoDrag.active ? ed.gizmoDrag.axis : -1,
                                  ed.camera, proj, vpH, gizmoRot);
                    }
                }
                ed.renderer.unbindFBO();

                ImVec2 imgOrigin = ImGui::GetCursorScreenPos();
                if (ed.renderer.fboReady()) {
                    ImGui::Image((ImTextureID)(intptr_t)ed.renderer.fboColorTex(), vpSize,
                                 ImVec2(0,1), ImVec2(1,0));
                } else {
                    ImGui::Dummy(vpSize);
                }

                
                auto lightIconPos = [&](int index, ImVec2& out) -> bool {
                    if (index < 0 || index >= (int)ed.scene.lights.size()) return false;
                    const auto& l = ed.scene.lights[index];
                    if (l.type == LightType::Sun) return false;
                    ImVec2 sp;
                    if (!projectToScreen(l.pos, view, proj, vpW, vpH, sp)) return false;
                    sp.x += imgOrigin.x;
                    sp.y += imgOrigin.y;
                    out = sp;
                    return true;
                };
                drawWorldTexts(ed.scene, ed.camera, ed.selectedText, view, proj, imgOrigin, vpSize);
                if (gIcons.light) {
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    const float iconHalf = kLightGizmoIconHalf;
                    for (int i = 0; i < (int)ed.scene.lights.size(); ++i) {
                        ImVec2 sp;
                        if (!lightIconPos(i, sp)) continue;
                        if (sp.x < imgOrigin.x - iconHalf || sp.x > imgOrigin.x + vpSize.x + iconHalf ||
                            sp.y < imgOrigin.y - iconHalf || sp.y > imgOrigin.y + vpSize.y + iconHalf)
                            continue;
                        const auto& l = ed.scene.lights[i];
                        const bool selected = ed.selectedLight == i;
                        const ImU32 tint = IM_COL32(
                            std::clamp(170 + (int)(l.color.x * 85.0f), 0, 255),
                            std::clamp(170 + (int)(l.color.y * 85.0f), 0, 255),
                            std::clamp(170 + (int)(l.color.z * 85.0f), 0, 255),
                            235);
                        dl->AddCircleFilled(sp, iconHalf + 2.0f,
                                            selected ? IM_COL32(255, 196, 64, 110)
                                                     : IM_COL32(0, 0, 0, 120));
                        dl->AddImage((ImTextureID)(intptr_t)gIcons.light,
                                     ImVec2(sp.x - iconHalf, sp.y - iconHalf),
                                     ImVec2(sp.x + iconHalf, sp.y + iconHalf),
                                     ImVec2(0, 0), ImVec2(1, 1), tint);
                        if (selected)
                            dl->AddCircle(sp, iconHalf + 3.5f, IM_COL32(255, 210, 80, 255), 50, 1.6f);
                    }
                }

                const ImVec2 savedCursor = ImGui::GetCursorPos();
                ImGui::SetCursorScreenPos(ImVec2(imgOrigin.x + 10.0f, imgOrigin.y + 10.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4, 4));
                {
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    const ImVec2 barMin(imgOrigin.x + 7.0f, imgOrigin.y + 7.0f);
                    dl->AddRectFilled(barMin, ImVec2(barMin.x + 168.0f, barMin.y + 30.0f),
                                      IM_COL32(18, 18, 21, 195), 6.0f);
                }
                ImGui::SetCursorScreenPos(ImVec2(imgOrigin.x + 10.0f, imgOrigin.y + 10.0f));
                if (ViewportModeButton("##vpMove", gIcons.move, "Move", ed.gizmoMode == GizmoMode::Move))
                    ed.gizmoMode = GizmoMode::Move;
                const ImVec2 toolsMin = ImGui::GetItemRectMin();
                ImGui::SameLine(0, 4);
                if (ViewportModeButton("##vpScale", gIcons.scale, "Scale", ed.gizmoMode == GizmoMode::Scale))
                    ed.gizmoMode = GizmoMode::Scale;
                const ImVec2 toolsMax = ImGui::GetItemRectMax();
                ImGui::PopStyleVar();
                ImGui::SetCursorPos(savedCursor);
                const bool toolbarHovered = ImGui::IsMouseHoveringRect(toolsMin, toolsMax);

                {
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    const char* hint = "RMB Look    MMB Pan    Scroll Speed    F Focus    Del Delete    Ctrl Snap";
                    const ImVec2 hintSize = ImGui::CalcTextSize(hint);
                    const ImVec2 hintMin(imgOrigin.x + 10.0f,
                                         imgOrigin.y + vpSize.y - hintSize.y - 16.0f);
                    dl->AddRectFilled(hintMin, ImVec2(hintMin.x + hintSize.x + 20.0f,
                                                      hintMin.y + hintSize.y + 12.0f),
                                      IM_COL32(18, 18, 21, 165), 5.0f);
                    dl->AddText(ImVec2(hintMin.x + 10.0f, hintMin.y + 6.0f),
                                IM_COL32(142, 146, 154, 225), hint);
                }

                ImVec2 mouse = ImGui::GetMousePos();
                float lmX = mouse.x - imgOrigin.x;
                float lmY = mouse.y - imgOrigin.y;
                bool inside = hovered && lmX >= 0 && lmY >= 0 && lmX < vpW && lmY < vpH;

                bool hasGizmo = false;
                bool gizmoIsLight = false;
                Vec3 gizmoOrigin{0, 0, 0};
                if (ed.selectedObj >= 0 && ed.selectedObj < (int)ed.scene.objects.size()) {
                    gizmoOrigin = ed.scene.objects[ed.selectedObj].pos;
                    hasGizmo = true;
                } else if (ed.selectedLight >= 0 && ed.selectedLight < (int)ed.scene.lights.size()) {
                    gizmoOrigin = ed.scene.lights[ed.selectedLight].pos;
                    hasGizmo = true;
                    gizmoIsLight = true;
                } else if (ed.selectedText >= 0 && ed.selectedText < (int)ed.scene.texts.size()) {
                    gizmoOrigin = ed.scene.texts[ed.selectedText].pos;
                    hasGizmo = true;
                    gizmoIsLight = true;   // move only
                }
                const GizmoMode effectiveMode = gizmoIsLight ? GizmoMode::Move : ed.gizmoMode;
                const Vec3 effectiveRotation =
                    (hasGizmo && !gizmoIsLight && effectiveMode == GizmoMode::Scale &&
                     ed.selectedObj >= 0 && ed.selectedObj < (int)ed.scene.objects.size())
                        ? ed.scene.objects[ed.selectedObj].rot
                        : Vec3(0, 0, 0);

                if (!ed.gizmoDrag.active) {
                    ed.hoverAxis = (hasGizmo && inside && !toolbarHovered)
                        ? pickGizmoAxis(ImVec2(lmX, lmY), gizmoOrigin, effectiveMode,
                                        ed.camera, view, proj, vpW, vpH, effectiveRotation)
                        : -1;
                }
                if (inside && ed.hoverAxis >= 0 && !ed.gizmoDrag.active)
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

                if (ed.placeMode == PlaceMode::None && inside && !toolbarHovered &&
                    ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                    !ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
                    if (hasGizmo && ed.hoverAxis >= 0) {
                        GizmoDrag d;
                        d.active = true;
                        d.mode = effectiveMode;
                        d.axis = ed.hoverAxis;
                        d.isLight = gizmoIsLight;
                        d.startPos = gizmoOrigin;
                        d.startMouse = mouse;
                        d.planePoint = gizmoOrigin;
                        d.gizmoRot = effectiveRotation;
                        if (!gizmoIsLight) d.startSize = ed.scene.objects[ed.selectedObj].size;

                        const Ray r = screenRay(lmX, lmY, vpW, vpH, view, proj);
                        if (d.axis >= 0 && d.axis <= 2) {
                            const Vec3 dir = gizmoAxisDir(d.axis, d.gizmoRot);
                            const Vec3 viewDir = normalize(gizmoOrigin - ed.camera.pos);
                            Vec3 n = viewDir - dir * dot(viewDir, dir);
                            if (length(n) < 1e-4f) n = cross(dir, ed.camera.right());
                            if (length(n) < 1e-4f) n = cross(dir, ed.camera.up());
                            d.planeNormal = normalize(n);
                            d.axisDir = dir;
                            Vec3 hit;
                            d.startAxisParam = rayPlanePoint(r, d.planePoint, d.planeNormal, hit)
                                ? dot(hit - d.planePoint, dir) : 0.0f;
                            ImVec2 axisStart;
                            ImVec2 axisEnd;
                            const float worldLength = gizmoLength(ed.camera, gizmoOrigin, proj, vpH);
                            if (projectToScreen(gizmoOrigin, view, proj, vpW, vpH, axisStart) &&
                                projectToScreen(gizmoOrigin + dir * worldLength, view, proj,
                                                vpW, vpH, axisEnd)) {
                                const float screenX = axisEnd.x - axisStart.x;
                                const float screenY = axisEnd.y - axisStart.y;
                                const float screenLength = std::sqrt(screenX * screenX + screenY * screenY);
                                if (screenLength > 1e-3f) {
                                    d.axisScreenDir = ImVec2(screenX / screenLength, screenY / screenLength);
                                    d.axisWorldPerPixel = worldLength / screenLength;
                                }
                            }
                        } else {
                            d.planeNormal = normalize(ed.camera.pos - gizmoOrigin);
                            Vec3 hit;
                            d.startHitValid = rayPlanePoint(r, d.planePoint, d.planeNormal, hit);
                            if (d.startHitValid) d.startHit = hit;
                        }
                        ed.gizmoDrag = d;
                        ed.hoverAxis = d.axis;
                    } else {
                        
                        int iconLight = -1;
                        const float iconPickHalf = kLightGizmoIconHalf + 4.0f;
                        for (int i = 0; i < (int)ed.scene.lights.size(); ++i) {
                            ImVec2 sp;
                            if (!lightIconPos(i, sp)) continue;
                            if (std::fabs(mouse.x - sp.x) <= iconPickHalf &&
                                std::fabs(mouse.y - sp.y) <= iconPickHalf) {
                                iconLight = i;
                                break;
                            }
                        }

                        if (iconLight >= 0) {
                            ed.selectedLight = iconLight;
                            ed.selectedObj = -1;
                            ed.selectedSound = -1; ed.selectedText = -1;
                        } else {
                            Ray r = screenRay(lmX, lmY, vpW, vpH, view, proj);
                            int hitObj = -1, hitLight = -1;
                            float bestT = 1e30f;

                            for (int i = 0; i < (int)ed.scene.objects.size(); ++i) {
                                Vec3 mn, mx;
                                objectWorldAABB(ed.renderer, ed.scene.objects[i], mn, mx);
                                float t;
                                if (rayAABB(r, mn, mx, t) && t < bestT) { bestT = t; hitObj = i; hitLight = -1; }
                            }
                            for (int i = 0; i < (int)ed.scene.lights.size(); ++i) {
                                auto& l = ed.scene.lights[i];
                                if (l.type == LightType::Sun) continue;
                                float t;
                                if (rayAABB(r, l.pos - Vec3(0.40f,0.40f,0.40f), l.pos + Vec3(0.40f,0.40f,0.40f), t) && t < bestT) {
                                    bestT = t; hitObj = -1; hitLight = i;
                                }
                            }
                            int hitText = -1;
                            for (int i = 0; i < (int)ed.scene.texts.size(); ++i) {
                                float t;
                                if (pickWorldText(r, ed.scene.texts[i], ed.camera, t) && t < bestT) {
                                    bestT = t; hitText = i; hitObj = -1; hitLight = -1;
                                }
                            }
                            ed.selectedObj = hitObj;
                            ed.selectedLight = hitLight;
                            ed.selectedText = hitText;
                            ed.selectedSound = -1;
                        }
                    }
                }

                if (ed.gizmoDrag.active) {
                    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                        const GizmoDrag d = ed.gizmoDrag;
                        const Ray r = screenRay(lmX, lmY, vpW, vpH, view, proj);
                        Vec3 newPos = d.startPos;
                        Vec3 newSize = d.startSize;
                        bool changed = false;
                        const bool snap = ImGui::GetIO().KeyCtrl;

                        if (d.axis >= 0 && d.axis <= 2) {
                            float delta = 0.0f;
                            bool axisChanged = false;
                            if (d.axisWorldPerPixel > 0.0f) {
                                delta = ((mouse.x - d.startMouse.x) * d.axisScreenDir.x +
                                         (mouse.y - d.startMouse.y) * d.axisScreenDir.y) *
                                        d.axisWorldPerPixel;
                                axisChanged = true;
                            } else {
                                Vec3 hit;
                                if (rayPlanePoint(r, d.planePoint, d.planeNormal, hit)) {
                                    delta = dot(hit - d.planePoint, d.axisDir) - d.startAxisParam;
                                    axisChanged = true;
                                }
                            }
                            if (axisChanged) {
                                if (snap) delta = std::round(delta / 0.25f) * 0.25f;
                                if (d.mode == GizmoMode::Move) {
                                    newPos = d.startPos + d.axisDir * delta;
                                } else {
                                    float* component = (d.axis == 0) ? &newSize.x : (d.axis == 1) ? &newSize.y : &newSize.z;
                                    *component = std::max(0.01f, *component + delta);
                                }
                                changed = true;
                            }
                        } else {
                            if (d.mode == GizmoMode::Move) {
                                Vec3 hit;
                                if (d.startHitValid &&
                                    rayPlanePoint(r, d.planePoint, d.planeNormal, hit)) {
                                    newPos = d.startPos + (hit - d.startHit);
                                } else {
                                    const float wpp = gizmoWorldPerPixel(ed.camera, d.startPos, proj, vpH);
                                    const float dx = mouse.x - d.startMouse.x;
                                    const float dy = mouse.y - d.startMouse.y;
                                    newPos = d.startPos + ed.camera.right() * (dx * wpp)
                                           - ed.camera.up() * (dy * wpp);
                                }
                                changed = true;
                            } else {
                                const float dx = mouse.x - d.startMouse.x;
                                const float dy = mouse.y - d.startMouse.y;
                                const float factor = std::clamp(1.0f + (dx - dy) * 0.006f, 0.01f, 100.0f);
                                newSize = Vec3(std::max(0.01f, d.startSize.x * factor),
                                               std::max(0.01f, d.startSize.y * factor),
                                               std::max(0.01f, d.startSize.z * factor));
                                if (snap) {
                                    newSize.x = std::max(0.1f, std::round(newSize.x * 10.0f) / 10.0f);
                                    newSize.y = std::max(0.1f, std::round(newSize.y * 10.0f) / 10.0f);
                                    newSize.z = std::max(0.1f, std::round(newSize.z * 10.0f) / 10.0f);
                                }
                                changed = true;
                            }
                        }

                        if (changed) {
                            bool applied = false;
                            if (d.isLight) {
                                if (ed.selectedLight >= 0 && ed.selectedLight < (int)ed.scene.lights.size()) {
                                    ed.scene.lights[ed.selectedLight].pos = newPos;
                                    applied = true;
                                } else if (ed.selectedText >= 0 && ed.selectedText < (int)ed.scene.texts.size()) {
                                    ed.scene.texts[ed.selectedText].pos = newPos;
                                    applied = true;
                                }
                            } else if (ed.selectedObj >= 0 && ed.selectedObj < (int)ed.scene.objects.size()) {
                                auto& o = ed.scene.objects[ed.selectedObj];
                                o.pos = newPos;
                                if (d.mode == GizmoMode::Scale) o.size = newSize;
                                applied = true;
                            }
                            if (applied) ed.regenerate();
                        }
                    } else {
                        ed.gizmoDrag.active = false;
                    }
                }

                if (inside && !gio.WantCaptureKeyboard && ImGui::IsKeyPressed(ImGuiKey_Delete))
                    DeleteSelection(ed);
            }

            ImGui::EndChild();
        }
        ImGui::EndChild();

        ImGui::SetCursorScreenPos(ImVec2(root.x, root.y + topH + gap));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::BeginChild("##panelAssets", ImVec2(bottomW, bottomActualH), true);
        ImGui::PopStyleVar();
        {
            PanelTabDef tabs[] = {{"Assets", gIcons.folder}};
            PanelHeader(tabs, 1, 0);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10, 7));
            ImGui::BeginChild("##assetsBody", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
            ImGui::PopStyleVar();
            DrawAssetsBody(ed, assetRoot, assetBrowserPath, selectedAssetPath);
            ImGui::EndChild();
        }
        ImGui::EndChild();

        ImGui::SetCursorScreenPos(ImVec2(root.x + availW - rightW, root.y));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::BeginChild("##panelInspector", ImVec2(rightW, availH), true);
        ImGui::PopStyleVar();
        {
            PanelTabDef tabs[] = {{"Inspector", gIcons.settings}, {"Scribe", gIcons.script}};
            const int clicked = PanelHeader(tabs, 2, rightTab);
            if (clicked >= 0) rightTab = clicked;

            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10, 9));
            ImGui::BeginChild("##rightBody", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
            ImGui::PopStyleVar();

            if (rightTab == 0) {
                DrawInspectorBody(ed);
            } else {
                {
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    const float w = ImGui::GetContentRegionAvail().x;
                    const float h = 30.0f;
                    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(32, 32, 36, 255), 4.0f);
                    const float iconSize = 15.0f;
                    if (gIcons.script) {
                        dl->AddImage((ImTextureID)(intptr_t)gIcons.script,
                                     ImVec2(p.x + 9.0f, p.y + (h - iconSize) * 0.5f),
                                     ImVec2(p.x + 9.0f + iconSize, p.y + (h + iconSize) * 0.5f),
                                     ImVec2(0, 0), ImVec2(1, 1), IM_COL32(214, 214, 220, 255));
                    }
                    if (gFontSemibold) ImGui::PushFont(gFontSemibold);
                    dl->AddText(ImVec2(p.x + 31.0f, p.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
                                IM_COL32(230, 230, 235, 255), "scribe.scr");
                    if (gFontSemibold) ImGui::PopFont();

                    int lineCount = 1;
                    for (const char* c = scriptBuf; *c; ++c) if (*c == '\n') ++lineCount;
                    const std::string meta = std::to_string(lineCount) + " lines";
                    const float metaW = ImGui::CalcTextSize(meta.c_str()).x;
                    dl->AddText(ImVec2(p.x + w - metaW - 10.0f,
                                       p.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
                                IM_COL32(132, 132, 140, 255), meta.c_str());
                    ImGui::Dummy(ImVec2(0, h + 5.0f));
                }

                const float scriptH = std::max(80.0f, ImGui::GetContentRegionAvail().y - 46.0f);
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.070f, 0.070f, 0.076f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.82f, 0.84f, 0.86f, 1.0f));
                if (gFontMono) ImGui::PushFont(gFontMono);
                ImGui::InputTextMultiline("##script", scriptBuf, sizeof(scriptBuf),
                                          ImVec2(-1, scriptH), ImGuiInputTextFlags_AllowTabInput);
                if (gFontMono) ImGui::PopFont();
                ImGui::PopStyleColor(2);
                ImGui::Dummy(ImVec2(0, 5));
                if (IconTextButton("##applyScript", 0, "Apply & Recompile", ImVec2(-1, 30), true))
                    applyScript();
            }

            ImGui::EndChild();
        }
        ImGui::EndChild();

        ImGui::End();

        HandleWindowBorderResize(win);
        ed.updateHistory(ed.gizmoDrag.active || ImGui::IsAnyItemActive(), ed.scriptRegen);

        ImGui::Render();
        glViewport(0, 0, winW, winH);
        glClearColor(0.09f, 0.09f, 0.09f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(win);
    }

    ed.renderer.shutdown();
    ed.audio.shutdown();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    return 0;
}
