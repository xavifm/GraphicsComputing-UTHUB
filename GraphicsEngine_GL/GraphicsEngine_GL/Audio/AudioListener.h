#pragma once

#include "Parameters/Mathx.h"
#include "Component/SerializableComponent.h"
#include "Audio/miniaudio.h"

class GameObject;

namespace Assets {
    class AudioListener;
}

class AudioListener
    : public SerializableComponent<AudioListener>
{
public:
    AudioListener();
    ~AudioListener() override;

    bool listenerEnabled = true;

    void Bind(ma_engine& engine, GameObject& gameObject);
    void Unbind();

    [[nodiscard]] const char* GetTypeName() const override
    {
        return "AudioListener";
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

    void Update();

private:
    ma_engine* audioEngine = nullptr;
    GameObject* owner = nullptr;

    static constexpr ma_uint32 listenerIndex = 0;

    template<class Self, class Visitor>
    static void VisitFields(Self& self, Visitor& visitor)
    {
        visitor("Enabled", self.listenerEnabled);
    }
};