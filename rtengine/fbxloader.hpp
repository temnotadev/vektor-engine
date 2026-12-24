#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct FBXVec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct FBXInfluence {
    uint32_t bones[4] = {};
    float weights[4] = {};
};

struct FBXVertex {
    FBXVec3 position;
    float uv[2] = {};
    FBXInfluence influence;
};

struct FBXTriangle {
    FBXVertex vertices[3];
    uint32_t meshNode = 0;
    unsigned int materialIndex = 0;
};

struct FBXNode {
    std::string name;
    int parent = -1;
    std::array<float, 16> localTransform{};
};

struct FBXBone {
    uint32_t nodeIndex = 0;
    std::array<float, 16> offset{};
};

struct FBXVectorKey {
    double time = 0.0;
    FBXVec3 value;
};

struct FBXRotationKey {
    double time = 0.0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;
};

struct FBXAnimationChannel {
    uint32_t nodeIndex = 0;
    std::vector<FBXVectorKey> positions;
    std::vector<FBXRotationKey> rotations;
    std::vector<FBXVectorKey> scales;
};

struct FBXAnimation {
    std::string name;
    double durationTicks = 0.0;
    double ticksPerSecond = 25.0;
    std::vector<FBXAnimationChannel> channels;
};

struct FBXMaterial {
    std::string name;
    std::string diffuseTexturePath;
    FBXVec3 diffuseColor{1.0f, 1.0f, 1.0f};
    int textureLayer = -1;
};

struct FBXModelData {
    std::vector<FBXTriangle> triangles;
    std::vector<FBXNode> nodes;
    std::vector<FBXBone> bones;
    std::vector<FBXAnimation> animations;
    std::vector<FBXMaterial> materials;
    std::array<float, 16> inverseRoot{};
    FBXVec3 fitCenter;
    float fitScale = 1.0f;
    bool fit = true;
    // Index into `animations` of the clip that is actually played
    // (the clip with the most channels), or -1 if there is none.
    int activeAnimation = -1;
};

struct FBXTrianglePose {
    FBXVec3 positions[3];
    float uv[3][2];
    unsigned int materialIndex = 0;
};

bool loadFBXModel(const std::string& path, bool fit, FBXModelData& out,
                  std::string& error);

// bindPoseOnly = true ignores all animation and returns the rest pose
// (node local transforms exactly as stored in the file).
bool evaluateFBXAnimation(const FBXModelData& model, double seconds,
                          std::vector<FBXTrianglePose>& out,
                          bool bindPoseOnly = false,
                          int animationIndex = -1);