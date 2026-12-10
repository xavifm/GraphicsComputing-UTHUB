#include "Object/GameObject/GameObject.h"
#include "AudioSource.h"
#include "Globals.h"

AudioSource::AudioSource()
{
}



AudioSource::~AudioSource()
{
}

void AudioSource::Update()
{
    SerializableComponent<AudioSource>::Update();
}
