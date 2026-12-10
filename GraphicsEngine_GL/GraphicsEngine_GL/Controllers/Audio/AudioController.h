#pragma once
#include <algorithm>
#include "../Controller.h"
#include "../Input/InputController.h"
#include "Audio/miniaudio.h"

class AudioController : public Controller
{
public:
    AudioController();

    ~AudioController();

    bool Init() override;

    bool InitAudio();
    void ShutdownAudio();

    ma_engine& GetAudioEngine() { return audioEngine; };

    update_status Update() override;
    bool CleanUp() override;

private:
    ma_engine_config config;
    ma_engine audioEngine;
    const int LISTENER_COUNT = 1;
};

