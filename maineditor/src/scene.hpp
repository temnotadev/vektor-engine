#pragma once
#include "glmath.hpp"
#include <map>
#include <string>
#include <vector>
#include <unordered_map>

class AudioSystem;

enum class ObjType { Cube = 0, Sphere = 1, Quad = 2 };
enum class LightType { Point = 0, Spot = 1, Sun = 2 };
enum class TextureWrapMode { Repeat = 0, Clamp = 1 };
enum class TextureFilterMode { Linear = 0, Nearest = 1 };

inline const char* objTypeName(ObjType t) {
    switch (t) {
        case ObjType::Sphere: return "sphere";
        case ObjType::Quad:   return "quad";
        default:              return "cube";
    }
}
inline ObjType objTypeFromName(const std::string& s) {
    if (s == "sphere") return ObjType::Sphere;
    if (s == "quad")   return ObjType::Quad;
    return ObjType::Cube;
}




struct Material {
    std::string name;            
    Vec3  color{1, 1, 1};
    std::string texId;           
    std::string normalTexId;     
    float metallic = 0.0f;
    float smoothness = 0.5f;
    float reflectivity = 0.0f;
    float tiling = 1.0f;
    float ssrBlur = -1.0f;
    bool  ssr = false;
};

struct SceneObject {
    std::string name;
    ObjType     type = ObjType::Cube;
    bool        collisionOnly = false;
    bool        physicsEnabled = false;
    bool        physicsDynamic = false;
    std::string modelId;     
    std::string animationClip;
    std::string materialId;  
    std::vector<std::string> materialTexIds;
    TextureWrapMode textureWrap = TextureWrapMode::Repeat;
    TextureFilterMode textureFilter = TextureFilterMode::Linear;
    Vec3  pos{0,0,0};
    Vec3  size{1,1,1};
    Vec3  rot{0,0,0};
    Vec3  color{0.8f, 0.8f, 0.8f};
    float uvScale = 1.0f;
    float mass = 1.0f;
    float friction = 0.2f;
    float restitution = 0.0f;
};

struct Light {
    std::string name;
    LightType   type = LightType::Point;
    Vec3  pos{0, 2, 0};
    Vec3  dir{0, -1, 0};
    Vec3  color{1, 1, 1};
    float intensity = 1.0f;   
    float range    = 10.0f;
    float outerDeg = 45.0f;
    float innerDeg = 20.0f;
    bool strictAttenuation = false;
};

struct ModelEntry {
    std::string path;
    bool raw = false;
    std::string animationClip;
};




struct SoundObject {
    std::string name;
    std::string path;
    Vec3  pos{0, 0, 0};
    float volume = 1.0f;
    float pan = 0.0f;
    float range = 10.0f;
    bool  loop = false;
    bool  autoplay = false;
    bool  spatial = false;
};

struct TextObject {
    std::string name;
    std::string text = "Text";
    Vec3  pos{0, 1.5f, 0};
    Vec3  rot{0, 0, 0};
    Vec3  color{1, 1, 1};
    float size = 0.5f;
    float emission = 1.0f;
    float alpha = 1.0f;
    bool  billboard = false;
    bool  onTop = false;
    bool  visible = true;   // runtime only, changed by scripts
};
constexpr int MAX_SCENE_TEXTS = 64;
constexpr int MAX_TEXT_CHARS = 64;

struct ScriptEvent {
    std::string type;
    std::string key;
    std::string target;
    std::vector<std::string> commands;
};

struct Scene {
    std::vector<SceneObject> objects;
    std::vector<Light>       lights;
    std::vector<SoundObject> sounds;
    std::vector<TextObject>  texts;
    std::vector<ScriptEvent> scriptEvents;
    std::vector<std::string> scriptGlobals;
    std::vector<std::string> uiCommands;
    std::unordered_map<std::string, float> scriptVariables;
    std::unordered_map<std::string, std::string> textures; 
    std::map<std::string, Material> materials;             
    std::unordered_map<std::string, ModelEntry>  models;   
    bool playerController = false;
    bool playerGravity = true;
    Vec3 playerStartPos{0, 2.5f, 8.5f};

    
    AudioSystem* audio = nullptr;

    std::string makeUniqueName(const std::string& prefix) const;
    std::string makeUniqueMaterialName(const std::string& prefix) const;

    int addObject(ObjType type, Vec3 pos, Vec3 size, Vec3 color,
                  const std::string& modelId = "");
    int addPointLight(Vec3 pos, Vec3 color, float range);
    int addSpotLight(Vec3 pos, Vec3 dir, Vec3 color, float range,
                     float outerDeg, float innerDeg);
    int addSound(Vec3 pos, const std::string& path = "");

    void removeObject(int idx);
    void removeLight(int idx);
    void removeSound(int idx);
    int  addText(Vec3 pos);
    void removeText(int idx);

    std::string generateScript() const;
    void        loadScript(const std::string& text);
    void        runKeyEvent(const std::string& key);
    void        runFrameEvents(float dt);
    void        runChangeEvent(const std::string& target);
};

inline Mat4 modelMatrix(const SceneObject& o) {
    const float d2r = 3.14159265f / 180.0f;
    
    
    return Mat4::translate(o.pos)
         * Mat4::rotateZ(o.rot.z*d2r) * Mat4::rotateY(o.rot.y*d2r) * Mat4::rotateX(o.rot.x*d2r)
         * Mat4::scale(o.size);
}