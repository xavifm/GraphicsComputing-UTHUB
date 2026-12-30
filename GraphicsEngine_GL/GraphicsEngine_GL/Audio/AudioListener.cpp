#include "AudioListener.h"
#include "Object/GameObject/GameObject.h"

#include <cmath>

#include "CameraComponent.h"
#include "WorldController.h"

AudioListener::AudioListener() = default;

AudioListener::~AudioListener() = default;

void AudioListener::Bind(
    ma_engine& engine,
    GameObject& gameObject)
{
    audioEngine = &engine;
    owner = &gameObject;
}

void AudioListener::Unbind()
{
    audioEngine = nullptr;
    owner = nullptr;
}

void AudioListener::Update()
{
    SerializableComponent<AudioListener>::Update();

    if (!listenerEnabled)
        return;

    if (audioEngine == nullptr || owner == nullptr)
    {
        GameObject* attachedGameObject = GetAttachedGameObject();
        CameraComponent* cameraComponent = attachedGameObject->GetComponent<CameraComponent>();

        if (cameraComponent)
        {
            ma_engine& audioEngine = attachedGameObject->worldController->GetAudioController()->GetAudioEngine();
            Bind(audioEngine, *attachedGameObject);
        }
    }

    const auto& position = owner->position;

    ma_engine_listener_set_position(
        audioEngine,
        listenerIndex,
        position.x,
        position.y,
        position.z
    );

    constexpr float degToRad = 0.017453292519943295f;

    const float pitch = owner->rotation.x * degToRad;
    const float yaw   = owner->rotation.y * degToRad;
    const float roll  = owner->rotation.z * degToRad;

    const float cp = std::cos(pitch);
    const float sp = std::sin(pitch);

    const float cy = std::cos(yaw);
    const float sy = std::sin(yaw);

    const float cr = std::cos(roll);
    const float sr = std::sin(roll);

    const Vector3D forward(
        -sy * cp,
         sp,
        -cy * cp
    );

    const Vector3D up(
        -cy * sr + sy * sp * cr,
         cp * cr,
         sy * sr + cy * sp * cr
    );

    ma_engine_listener_set_direction(
        audioEngine,
        listenerIndex,
        forward.x,
        forward.y,
        forward.z
    );

    ma_engine_listener_set_world_up(
        audioEngine,
        listenerIndex,
        up.x,
        up.y,
        up.z
    );
}