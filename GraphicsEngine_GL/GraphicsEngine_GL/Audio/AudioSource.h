
#pragma once

#include <string>

#include "Parameters/Mathx.h"
#include "Component/SerializableComponent.h"
#include "ThirdParty/include/Audio/miniaudio.h"

namespace Assets {
    class AudioSource;
}

class AudioSource
    : public SerializableComponent<AudioSource>
{
public:
    AudioSource();
    ~AudioSource() override;

    AudioSource(const AudioSource&) = delete;
    AudioSource& operator=(const AudioSource&) = delete;

    AudioSource(AudioSource&&) = delete;
    AudioSource& operator=(AudioSource&&) = delete;

    std::string audioPath;

    bool playOnAwake = true;
    bool loop = false;
    bool spatialization = true;

    float volume = 1.0f;
    float pitch = 1.0f;

    float minDistance = 1.0f;
    float maxDistance = 100.0f;
    float rolloff = 1.0f;

    bool Play();
    void Pause();
    void Stop();

    bool IsPlaying() const;

    void OnScenePaused();
    void OnSceneStopped();

    void Update();

    [[nodiscard]] const char* GetTypeName() const override
    {
        return "AudioSource";
    }

    template<class Visitor>
    void Fields(Visitor& visitor)
    {
        VisitFields(*this, visitor);
    }

    template<class Visitor>
    void Fields(Visitor& visitor) const
    {
        VisitFields(*this, visitor);
    }

private:
    ma_sound sound{};

    bool soundInitialized = false;
    bool awakeHandled = false;
    bool resumeAfterPause = false;

    std::string attemptedPath;

    bool EnsureLoaded();
    void Unload();
    void ApplySettings();

    template<class Self, class Visitor>
    static void VisitFields(Self& self, Visitor& visitor)
    {
        visitor("Audio Path", self.audioPath);

        visitor("Play On Awake", self.playOnAwake);
        visitor("Loop", self.loop);
        visitor("Spatialization", self.spatialization);

        visitor("Volume", self.volume);
        visitor("Pitch", self.pitch);

        visitor("Min Distance", self.minDistance);
        visitor("Max Distance", self.maxDistance);
        visitor("Rolloff", self.rolloff);
    }
};
