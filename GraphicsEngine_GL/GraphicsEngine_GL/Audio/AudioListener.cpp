#include "Object/GameObject/GameObject.h"
#include "AudioListener.h"
#include "Globals.h"

AudioListener::AudioListener()
{
}



AudioListener::~AudioListener()
{
}

void AudioListener::Update()
{
    SerializableComponent<AudioListener>::Update();
}
