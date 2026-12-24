#include "fbxloader.hpp"

#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#include <algorithm>
#include <cmath>
#include <cfloat>
#include <cstdio>
#include <filesystem>
#include <unordered_map>

namespace {

using Matrix = aiMatrix4x4;

std::array<float, 16> storeMatrix(const Matrix& m) {
    return {
        m.a1, m.a2, m.a3, m.a4,
        m.b1, m.b2, m.b3, m.b4,
        m.c1, m.c2, m.c3, m.c4,
        m.d1, m.d2, m.d3, m.d4
    };
}

Matrix loadMatrix(const std::array<float, 16>& m) {
    return Matrix(
        m[0], m[1], m[2], m[3],
        m[4], m[5], m[6], m[7],
        m[8], m[9], m[10], m[11],
        m[12], m[13], m[14], m[15]);
}

aiVector3D toAssimp(const FBXVec3& v) {
    return aiVector3D(v.x, v.y, v.z);
}

FBXVec3 fromAssimp(const aiVector3D& v) {
    return {v.x, v.y, v.z};
}

// Nodes are stored depth-first, so a parent always has a smaller index
// than its children (evaluateFBXAnimation relies on this).
// Duplicate names are common in FBX files (e.g. a mesh node and a bone
// that share a name). A name lookup must resolve to the *bone/animated*
// node, not the mesh node, so on a duplicate we prefer the node that
// does not carry meshes.
void collectNodes(const aiNode* node, int parent, FBXModelData& model,
                  std::unordered_map<std::string, uint32_t>& nodeByName,
                  std::unordered_map<const aiNode*, uint32_t>& nodeByPtr,
                  std::vector<char>& nodeHasMeshes, int& duplicateNames) {
    const uint32_t index = static_cast<uint32_t>(model.nodes.size());
    FBXNode out;
    out.name = node->mName.C_Str();
    out.parent = parent;
    out.localTransform = storeMatrix(node->mTransformation);
    model.nodes.push_back(std::move(out));
    nodeHasMeshes.push_back(node->mNumMeshes > 0 ? 1 : 0);
    nodeByPtr.emplace(node, index);

    auto inserted = nodeByName.emplace(node->mName.C_Str(), index);
    if (!inserted.second) {
        ++duplicateNames;
        const uint32_t existing = inserted.first->second;
        if (nodeHasMeshes[existing] && !nodeHasMeshes[index])
            inserted.first->second = index;
    }

    for (unsigned int i = 0; i < node->mNumChildren; ++i)
        collectNodes(node->mChildren[i], static_cast<int>(index), model, nodeByName,
                     nodeByPtr, nodeHasMeshes, duplicateNames);
}

void collectMeshes(const aiNode* node, const aiScene* scene,
                   const std::unordered_map<const aiNode*, uint32_t>& nodeByPtr,
                   const std::unordered_map<std::string, uint32_t>& nodeByName,
                   FBXModelData& model) {
    const uint32_t nodeIndex = nodeByPtr.at(node);
    for (unsigned int meshIndex = 0; meshIndex < node->mNumMeshes; ++meshIndex) {
        const aiMesh* mesh = scene->mMeshes[node->mMeshes[meshIndex]];
        if (!mesh->HasPositions()) continue;

        std::vector<std::vector<std::pair<uint32_t, float>>> weights(mesh->mNumVertices);
        for (unsigned int boneIndex = 0; boneIndex < mesh->mNumBones; ++boneIndex) {
            const aiBone* sourceBone = mesh->mBones[boneIndex];
            auto nodeIt = nodeByName.find(sourceBone->mName.C_Str());
            if (nodeIt == nodeByName.end()) {
                std::fprintf(stderr, "FBX: bone '%s' has no matching node, skipped\n",
                             sourceBone->mName.C_Str());
                continue;
            }

            const uint32_t modelBoneIndex = static_cast<uint32_t>(model.bones.size());
            model.bones.push_back({nodeIt->second, storeMatrix(sourceBone->mOffsetMatrix)});
            for (unsigned int weightIndex = 0; weightIndex < sourceBone->mNumWeights; ++weightIndex) {
                const aiVertexWeight& weight = sourceBone->mWeights[weightIndex];
                if (weight.mVertexId < weights.size() && weight.mWeight > 0.0f)
                    weights[weight.mVertexId].emplace_back(modelBoneIndex, weight.mWeight);
            }
        }

        std::vector<FBXInfluence> vertexInfluences(mesh->mNumVertices);
        for (size_t vertexIndex = 0; vertexIndex < weights.size(); ++vertexIndex) {
            auto& influences = weights[vertexIndex];
            std::sort(influences.begin(), influences.end(),
                [](const auto& a, const auto& b) { return a.second > b.second; });
            const size_t count = std::min<size_t>(4, influences.size());
            float totalWeight = 0.0f;
            for (size_t i = 0; i < count; ++i) totalWeight += influences[i].second;
            if (totalWeight <= 1e-8f) continue;
            for (size_t i = 0; i < count; ++i) {
                vertexInfluences[vertexIndex].bones[i] = influences[i].first;
                vertexInfluences[vertexIndex].weights[i] = influences[i].second / totalWeight;
            }
        }

        for (unsigned int faceIndex = 0; faceIndex < mesh->mNumFaces; ++faceIndex) {
            const aiFace& face = mesh->mFaces[faceIndex];
            if (face.mNumIndices != 3) continue;

            FBXTriangle triangle;
            triangle.meshNode = nodeIndex;
            triangle.materialIndex = mesh->mMaterialIndex;
            for (unsigned int corner = 0; corner < 3; ++corner) {
                const unsigned int vertexIndex = face.mIndices[corner];
                FBXVertex& vertex = triangle.vertices[corner];
                vertex.position = fromAssimp(mesh->mVertices[vertexIndex]);
                if (mesh->HasTextureCoords(0)) {
                    vertex.uv[0] = mesh->mTextureCoords[0][vertexIndex].x;
                    vertex.uv[1] = 1.0f - mesh->mTextureCoords[0][vertexIndex].y;
                }
                vertex.influence = vertexInfluences[vertexIndex];
            }
            model.triangles.push_back(triangle);
        }
    }
    for (unsigned int i = 0; i < node->mNumChildren; ++i)
        collectMeshes(node->mChildren[i], scene, nodeByPtr, nodeByName, model);
}

// Largest index whose key time is <= time (keys must be sorted by time).
template<typename Key>
size_t findKeyInterval(const std::vector<Key>& keys, double time) {
    size_t lo = 0, hi = keys.size() - 1;
    while (lo + 1 < hi) {
        const size_t mid = (lo + hi) / 2;
        if (keys[mid].time <= time) lo = mid; else hi = mid;
    }
    return lo;
}

aiVector3D sampleVector(const std::vector<FBXVectorKey>& keys, double time,
                        const aiVector3D& fallback) {
    if (keys.empty()) return fallback;
    if (keys.size() == 1 || time <= keys.front().time) return toAssimp(keys.front().value);
    if (time >= keys.back().time) return toAssimp(keys.back().value);
    const size_t index = findKeyInterval(keys, time);
    const FBXVectorKey& a = keys[index];
    const FBXVectorKey& b = keys[index + 1];
    const double span = b.time - a.time;
    const float t = span > 1e-12 ? static_cast<float>((time - a.time) / span) : 0.0f;
    return toAssimp(a.value) * (1.0f - t) + toAssimp(b.value) * t;
}

aiQuaternion sampleRotation(const std::vector<FBXRotationKey>& keys, double time,
                            const aiQuaternion& fallback) {
    if (keys.empty()) return fallback;
    if (keys.size() == 1 || time <= keys.front().time) {
        const auto& key = keys.front();
        return aiQuaternion(key.w, key.x, key.y, key.z);
    }
    if (time >= keys.back().time) {
        const auto& key = keys.back();
        return aiQuaternion(key.w, key.x, key.y, key.z);
    }
    const size_t index = findKeyInterval(keys, time);
    const FBXRotationKey& a = keys[index];
    const FBXRotationKey& b = keys[index + 1];
    const double span = b.time - a.time;
    const float t = span > 1e-12 ? static_cast<float>((time - a.time) / span) : 0.0f;
    aiQuaternion result;
    aiQuaternion::Interpolate(result, aiQuaternion(a.w, a.x, a.y, a.z),
                              aiQuaternion(b.w, b.x, b.y, b.z), t);
    result.Normalize();
    return result;
}

}

bool loadFBXModel(const std::string& path, bool fit, FBXModelData& out,
                  std::string& error) {
    Assimp::Importer importer;
    // If limbs rotate around the wrong pivot, uncomment this to bake the
    // "$AssimpFbx$" pivot chains into single nodes:
    // importer.SetPropertyBool(AI_CONFIG_IMPORT_FBX_PRESERVE_PIVOTS, false);
    const aiScene* scene = importer.ReadFile(path,
        aiProcess_Triangulate |
        aiProcess_GenSmoothNormals |
        aiProcess_JoinIdenticalVertices |
        aiProcess_ImproveCacheLocality |
        aiProcess_ValidateDataStructure);
    if (!scene || !scene->mRootNode || !scene->HasMeshes()) {
        error = scene ? "FBX scene has no mesh geometry." : importer.GetErrorString();
        return false;
    }

    FBXModelData loaded;
    loaded.fit = fit;
    std::unordered_map<std::string, uint32_t> nodeByName;
    std::unordered_map<const aiNode*, uint32_t> nodeByPtr;
    std::vector<char> nodeHasMeshes;
    int duplicateNames = 0;
    collectNodes(scene->mRootNode, -1, loaded, nodeByName, nodeByPtr, nodeHasMeshes,
                 duplicateNames);
    Matrix inverseRoot = scene->mRootNode->mTransformation;
    inverseRoot.Inverse();
    loaded.inverseRoot = storeMatrix(inverseRoot);
    collectMeshes(scene->mRootNode, scene, nodeByPtr, nodeByName, loaded);

    loaded.materials.reserve(scene->mNumMaterials);
    const std::filesystem::path modelDirectory = std::filesystem::path(path).parent_path();
    for (unsigned int i = 0; i < scene->mNumMaterials; ++i) {
        const aiMaterial* source = scene->mMaterials[i];
        aiString materialName;
        source->Get(AI_MATKEY_NAME, materialName);
        FBXMaterial material;
        material.name = materialName.length ? materialName.C_Str()
                                             : "Material " + std::to_string(i + 1);
        aiColor3D diffuse(1.0f, 1.0f, 1.0f);
        if (source->Get(AI_MATKEY_COLOR_DIFFUSE, diffuse) == AI_SUCCESS)
            material.diffuseColor = {diffuse.r, diffuse.g, diffuse.b};
        aiString texturePath;
        if (source->GetTexture(aiTextureType_BASE_COLOR, 0, &texturePath) != AI_SUCCESS)
            source->GetTexture(aiTextureType_DIFFUSE, 0, &texturePath);
        if (texturePath.length && texturePath.C_Str()[0] != '*') {
            std::filesystem::path resolved(texturePath.C_Str());
            if (resolved.is_relative()) resolved = modelDirectory / resolved;
            material.diffuseTexturePath = resolved.lexically_normal().string();
        }
        loaded.materials.push_back(std::move(material));
    }

    loaded.animations.reserve(scene->mNumAnimations);
    for (unsigned int animationIndex = 0; animationIndex < scene->mNumAnimations; ++animationIndex) {
        const aiAnimation* source = scene->mAnimations[animationIndex];
        FBXAnimation animation;
        animation.name = source->mName.length ? source->mName.C_Str()
                                               : "Animation " + std::to_string(animationIndex + 1);
        animation.durationTicks = source->mDuration;
        animation.ticksPerSecond = source->mTicksPerSecond > 0.0
            ? source->mTicksPerSecond : 25.0;
        for (unsigned int channelIndex = 0; channelIndex < source->mNumChannels; ++channelIndex) {
            const aiNodeAnim* sourceChannel = source->mChannels[channelIndex];
            const auto nodeIt = nodeByName.find(sourceChannel->mNodeName.C_Str());
            if (nodeIt == nodeByName.end()) continue;

            FBXAnimationChannel channel;
            channel.nodeIndex = nodeIt->second;
            channel.positions.reserve(sourceChannel->mNumPositionKeys);
            for (unsigned int i = 0; i < sourceChannel->mNumPositionKeys; ++i) {
                const aiVectorKey& key = sourceChannel->mPositionKeys[i];
                channel.positions.push_back({key.mTime, fromAssimp(key.mValue)});
            }
            channel.rotations.reserve(sourceChannel->mNumRotationKeys);
            for (unsigned int i = 0; i < sourceChannel->mNumRotationKeys; ++i) {
                const aiQuatKey& key = sourceChannel->mRotationKeys[i];
                channel.rotations.push_back({key.mTime, key.mValue.x, key.mValue.y,
                                             key.mValue.z, key.mValue.w});
            }
            channel.scales.reserve(sourceChannel->mNumScalingKeys);
            for (unsigned int i = 0; i < sourceChannel->mNumScalingKeys; ++i) {
                const aiVectorKey& key = sourceChannel->mScalingKeys[i];
                channel.scales.push_back({key.mTime, fromAssimp(key.mValue)});
            }
            animation.channels.push_back(std::move(channel));
        }
        loaded.animations.push_back(std::move(animation));
    }

    // Choose the clip to play: the one with the most animated channels
    // (an FBX can contain empty "Take 001" stacks before the real clip).
    {
        size_t bestChannels = 0;
        for (size_t i = 0; i < loaded.animations.size(); ++i) {
            const FBXAnimation& a = loaded.animations[i];
            if (a.durationTicks > 0.0 && a.channels.size() > bestChannels) {
                bestChannels = a.channels.size();
                loaded.activeAnimation = static_cast<int>(i);
            }
        }
    }

    std::fprintf(stderr, "FBX '%s': nodes=%zu bones=%zu triangles=%zu animations=%zu duplicateNames=%d\n",
                 path.c_str(), loaded.nodes.size(), loaded.bones.size(),
                 loaded.triangles.size(), loaded.animations.size(), duplicateNames);
    for (size_t i = 0; i < loaded.animations.size(); ++i) {
        const FBXAnimation& a = loaded.animations[i];
        std::fprintf(stderr, "  anim[%zu]%s '%s' duration=%.3f ticks, tps=%.3f (%.3f s), channels=%zu\n",
                     i, static_cast<int>(i) == loaded.activeAnimation ? " (active)" : "",
                     a.name.c_str(), a.durationTicks, a.ticksPerSecond,
                     a.ticksPerSecond > 0.0 ? a.durationTicks / a.ticksPerSecond : 0.0,
                     a.channels.size());
    }
    if (loaded.activeAnimation < 0)
        std::fprintf(stderr, "  no usable animation clip found: model will be static\n");
    if (!loaded.bones.empty() && loaded.animations.empty())
        std::fprintf(stderr, "  skinned mesh but no animations in file\n");

    if (loaded.triangles.empty()) {
        error = "FBX scene contains no renderable triangle meshes.";
        return false;
    }

    // Fit using the true rest pose, not animation frame 0.
    std::vector<FBXTrianglePose> bindPose;
    if (!evaluateFBXAnimation(loaded, 0.0, bindPose, true) || bindPose.empty()) {
        error = "FBX scene could not produce a valid bind pose.";
        return false;
    }
    if (fit) {
        FBXVec3 minimum{FLT_MAX, FLT_MAX, FLT_MAX};
        FBXVec3 maximum{-FLT_MAX, -FLT_MAX, -FLT_MAX};
        for (const FBXTrianglePose& triangle : bindPose) {
            for (const FBXVec3& point : triangle.positions) {
                minimum.x = std::min(minimum.x, point.x);
                minimum.y = std::min(minimum.y, point.y);
                minimum.z = std::min(minimum.z, point.z);
                maximum.x = std::max(maximum.x, point.x);
                maximum.y = std::max(maximum.y, point.y);
                maximum.z = std::max(maximum.z, point.z);
            }
        }
        loaded.fitCenter = {(minimum.x + maximum.x) * 0.5f, minimum.y,
                            (minimum.z + maximum.z) * 0.5f};
        const float largest = std::max({maximum.x - minimum.x, maximum.y - minimum.y,
                                        maximum.z - minimum.z});
        loaded.fitScale = largest > 1e-6f ? 1.0f / largest : 1.0f;
    }
    out = std::move(loaded);
    return true;
}

bool evaluateFBXAnimation(const FBXModelData& model, double seconds,
                          std::vector<FBXTrianglePose>& out, bool bindPoseOnly,
                          int animationIndex) {
    out.clear();
    if (model.nodes.empty() || model.triangles.empty()) return false;

    const FBXAnimation* animation = nullptr;
    const int selectedAnimation = animationIndex >= 0
        ? animationIndex : model.activeAnimation;
    if (!bindPoseOnly && selectedAnimation >= 0 &&
        static_cast<size_t>(selectedAnimation) < model.animations.size())
        animation = &model.animations[static_cast<size_t>(selectedAnimation)];

    double animationTime = 0.0;
    if (animation && animation->durationTicks > 0.0 && animation->ticksPerSecond > 0.0) {
        const double durationSeconds = animation->durationTicks / animation->ticksPerSecond;
        animationTime = std::fmod(std::max(seconds, 0.0), durationSeconds) *
                        animation->ticksPerSecond;
    }

    std::vector<const FBXAnimationChannel*> channels(model.nodes.size(), nullptr);
    if (animation) {
        for (const FBXAnimationChannel& channel : animation->channels)
            if (channel.nodeIndex < channels.size()) channels[channel.nodeIndex] = &channel;
    }

    std::vector<Matrix> globalTransforms(model.nodes.size());
    for (size_t nodeIndex = 0; nodeIndex < model.nodes.size(); ++nodeIndex) {
        const FBXNode& node = model.nodes[nodeIndex];
        Matrix local = loadMatrix(node.localTransform);
        if (channels[nodeIndex]) {
            aiVector3D bindScale, bindPosition;
            aiQuaternion bindRotation;
            local.Decompose(bindScale, bindRotation, bindPosition);
            const FBXAnimationChannel& channel = *channels[nodeIndex];
            const aiVector3D position = sampleVector(channel.positions, animationTime, bindPosition);
            const aiVector3D scale = sampleVector(channel.scales, animationTime, bindScale);
            const aiQuaternion rotation = sampleRotation(channel.rotations, animationTime, bindRotation);
            local = Matrix(scale, rotation, position);
        }
        globalTransforms[nodeIndex] = node.parent >= 0
            ? globalTransforms[static_cast<size_t>(node.parent)] * local
            : local;
    }

    const Matrix inverseRoot = loadMatrix(model.inverseRoot);
    std::vector<Matrix> boneTransforms(model.bones.size());
    for (size_t i = 0; i < model.bones.size(); ++i) {
        const FBXBone& bone = model.bones[i];
        if (bone.nodeIndex >= globalTransforms.size()) return false;
        boneTransforms[i] = inverseRoot * globalTransforms[bone.nodeIndex] * loadMatrix(bone.offset);
    }

    out.reserve(model.triangles.size());
    for (const FBXTriangle& triangle : model.triangles) {
        if (triangle.meshNode >= globalTransforms.size()) return false;
        const Matrix meshTransform = inverseRoot * globalTransforms[triangle.meshNode];
        FBXTrianglePose pose{};
        pose.materialIndex = triangle.materialIndex;
        for (int corner = 0; corner < 3; ++corner) {
            const FBXVertex& vertex = triangle.vertices[corner];
            const aiVector3D source = toAssimp(vertex.position);
            aiVector3D transformed(0.0f, 0.0f, 0.0f);
            float weightSum = 0.0f;
            for (int influence = 0; influence < 4; ++influence) {
                const float weight = vertex.influence.weights[influence];
                const uint32_t boneIndex = vertex.influence.bones[influence];
                if (weight <= 0.0f || boneIndex >= boneTransforms.size()) continue;
                transformed += (boneTransforms[boneIndex] * source) * weight;
                weightSum += weight;
            }
            if (weightSum <= 1e-8f) transformed = meshTransform * source;
            else if (std::fabs(weightSum - 1.0f) > 1e-5f) transformed *= 1.0f / weightSum;

            FBXVec3 position = fromAssimp(transformed);
            if (model.fit) {
                position.x = (position.x - model.fitCenter.x) * model.fitScale;
                position.y = (position.y - model.fitCenter.y) * model.fitScale;
                position.z = (position.z - model.fitCenter.z) * model.fitScale;
            }
            pose.positions[corner] = position;
            pose.uv[corner][0] = vertex.uv[0];
            pose.uv[corner][1] = vertex.uv[1];
        }
        out.push_back(pose);
    }
    return true;
}