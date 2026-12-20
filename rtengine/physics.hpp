#pragma once

#include <memory>
#include <string>
#include <vector>

struct PhysicsBodyDesc {
    std::string name;
    float position[3] = {};
    float rotation[3] = {};
    float size[3] = {1.0f, 1.0f, 1.0f};
    float mass = 1.0f;
    float friction = 0.2f;
    float restitution = 0.0f;
    bool dynamic = false;
    bool grabable = false;
};

struct PhysicsTransform {
    std::string name;
    float position[3] = {};
    float rotation[3] = {};
};

class PhysicsWorld {
public:
    PhysicsWorld();
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    void clear();
    void update(const std::vector<PhysicsBodyDesc>& bodies, float dt,
                std::vector<PhysicsTransform>& transforms);
    bool raycast(const float origin[3], const float direction[3], float maxDistance,
                 std::string& name, float& distance) const;
    bool beginGrab(const std::string& name, const float target[3]);
    void updateGrab(const float target[3]);
    void releaseGrab(const float forward[3]);
    bool isGrabbing() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
