
#include "AudioSource.h"

#include "Object/GameObject/GameObject.h"
#include "WorldController.h"
#include "Controllers/Audio/AudioController.h"
#include "Globals.h"

#include <algorithm>
#include <filesystem>
#include <iostream>

AudioSource::AudioSource() = default;

AudioSource::~AudioSource()
{
    std::cout << "[AudioSource] Destroying: "
              << audioPath << std::endl;
    Unload();
}

bool AudioSource::EnsureLoaded()
{
    if (!audioPath.empty() && audioPath == attemptedPath)
        return soundInitialized;

    Unload();

    if (audioPath.empty())
        return false;

    GameObject* owner = GetAttachedGameObject();

    if (owner == nullptr || owner->worldController == nullptr)
        return false;

    auto* audioController =
        owner->worldController->GetAudioController();

    if (audioController == nullptr)
    {
        return false;
    }

    ma_engine& engine =
        audioController->GetAudioEngine();

    attemptedPath = audioPath;

    const std::filesystem::path fullPath =
        std::filesystem::path("Assets") / audioPath;

    const std::string filePath = fullPath.string();

    ma_result result = ma_sound_init_from_file(
        &engine,
        filePath.c_str(),
        0,
        nullptr,
        nullptr,
        &sound
    );

    if (result != MA_SUCCESS)
    {
        std::cerr << "[AudioSource] Failed to load: "
                  << filePath
                  << " | Error: " << result << '\n';

        return false;
    }

    soundInitialized = true;

    ApplySettings();

    std::cout << "[AudioSource] Loaded: "
              << filePath << '\n';

    return true;
}

void AudioSource::Unload()
{
    if (soundInitialized)
    {
        ma_sound_stop(&sound);
        ma_sound_uninit(&sound);

        soundInitialized = false;
    }

    attemptedPath.clear();

    awakeHandled = false;
    resumeAfterPause = false;
}

void AudioSource::ApplySettings()
{
    if (!soundInitialized)
        return;

    ma_sound_set_volume(
        &sound,
        (std::max)(volume, 0.0f)
    );

    ma_sound_set_pitch(
        &sound,
        (std::max)(pitch, 0.01f)
    );

    ma_sound_set_looping(
        &sound,
        loop ? MA_TRUE : MA_FALSE
    );

    ma_sound_set_spatialization_enabled(
        &sound,
        spatialization ? MA_TRUE : MA_FALSE
    );

    if (!spatialization)
        return;

    ma_sound_set_attenuation_model(
        &sound,
        ma_attenuation_model_inverse
    );

    const float minimum =
        (std::max)(minDistance, 0.01f);

    const float maximum =
        (std::max)(maxDistance, minimum);

    ma_sound_set_min_distance(&sound, minimum);
    ma_sound_set_max_distance(&sound, maximum);

    ma_sound_set_rolloff(
        &sound,
        (std::max)(rolloff, 0.0f)
    );

    GameObject* owner = GetAttachedGameObject();

    if (owner == nullptr)
        return;

    const auto& position = owner->position;

    ma_sound_set_position(
        &sound,
        position.x,
        position.y,
        position.z
    );
}

bool AudioSource::Play()
{
    if (!EnsureLoaded())
        return false;

    ApplySettings();

    if (ma_sound_at_end(&sound))
    {
        if (ma_sound_seek_to_pcm_frame(&sound, 0)
            != MA_SUCCESS)
        {
            return false;
        }
    }

    awakeHandled = true;
    resumeAfterPause = false;

    return ma_sound_start(&sound) == MA_SUCCESS;
}

void AudioSource::Pause()
{
    resumeAfterPause = false;

    if (!soundInitialized)
        return;

    ma_sound_stop(&sound);
}

void AudioSource::Stop()
{
    resumeAfterPause = false;

    if (!soundInitialized)
        return;

    ma_sound_stop(&sound);
    ma_sound_seek_to_pcm_frame(&sound, 0);
}

bool AudioSource::IsPlaying() const
{
    if (!soundInitialized)
        return false;

    return ma_sound_is_playing(&sound) == MA_TRUE;
}

void AudioSource::OnScenePaused()
{
    if (IsPlaying())
    {
        ma_sound_stop(&sound);
        resumeAfterPause = true;
    }
}

void AudioSource::OnSceneStopped()
{
    Unload();
}

void AudioSource::Update()
{
    SerializableComponent<AudioSource>::Update();

    GameObject* owner = GetAttachedGameObject();

    if (owner == nullptr || owner->worldController == nullptr)
        return;

    const auto status =
        owner->worldController->SceneStatus;

    if (status == STOPPED)
    {
        OnSceneStopped();
        return;
    }

    if (status == PAUSED)
    {
        OnScenePaused();
        return;
    }

    if (status != RUNNING)
        return;

    if (!EnsureLoaded())
        return;

    ApplySettings();

    if (resumeAfterPause)
    {
        Play();
        return;
    }

    if (!awakeHandled)
    {
        awakeHandled = true;

        if (playOnAwake)
            Play();
    }
}
