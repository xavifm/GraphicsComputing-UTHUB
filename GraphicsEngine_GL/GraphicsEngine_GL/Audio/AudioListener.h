#pragma once
#include "Parameters/Mathx.h"
#include "Component/SerializableComponent.h"
#include "ThirdParty/include/Audio/miniaudio.h"

namespace Assets {
    class AudioListener; //<- name of the class always
}

class AudioListener : public SerializableComponent<AudioListener> {
public:
    AudioListener();
    ~AudioListener();

    std::string test;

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
    template<class Self, class Visitor>
    //Here you should list all the variables visible to the editor
    static void VisitFields(Self& self, Visitor& visitor)
    {
        visitor("test", self.test);
    }
};
