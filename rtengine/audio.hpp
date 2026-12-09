






#pragma once

#include <memory>
#include <string>

class AudioSystem {
public:
    AudioSystem();
    ~AudioSystem();

    AudioSystem(const AudioSystem&) = delete;
    AudioSystem& operator=(const AudioSystem&) = delete;

    
    bool init();
    void shutdown();
    bool ready() const;

    
    
    
    bool load(const std::string& id, const std::string& path);
    void unload(const std::string& id);
    void unloadAll();
    bool exists(const std::string& id) const;

    
    
    bool play(const std::string& id, bool loop = false, float volume = 1.0f, float pan = 0.0f);
    bool pause(const std::string& id);
    bool resume(const std::string& id);
    bool stop(const std::string& id);
    bool isPlaying(const std::string& id) const;
    bool isPaused(const std::string& id) const;

    void setVolume(const std::string& id, float volume);
    void setPan(const std::string& id, float pan);
    void setLooping(const std::string& id, bool loop);

    void setMasterVolume(float volume);
    float masterVolume() const;

    void stopAll();
    void pauseAll();
    void resumeAll();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
