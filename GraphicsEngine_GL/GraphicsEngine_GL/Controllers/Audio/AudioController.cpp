#include "AudioController.h"

AudioController::AudioController()
{
}

AudioController::~AudioController()
{
    CleanUp();
}

bool AudioController::Init()
{
    return InitAudio();
}

bool AudioController::InitAudio()
{
    config = ma_engine_config_init();

    config.listenerCount = LISTENER_COUNT;

    return ma_engine_init(
               &config,
               &audioEngine
           ) == MA_SUCCESS;
}

void AudioController::ShutdownAudio()
{
    ma_engine_uninit(&audioEngine);
}

update_status AudioController::Update() {
    return Controller::Update();
}

bool AudioController::CleanUp() {
    ShutdownAudio();
    return Controller::CleanUp();
}
