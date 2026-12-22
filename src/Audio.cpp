#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "Audio.h"

#include <iostream>

namespace {
ma_engine engine;
bool engineReady = false;
ma_sound voice;
bool voiceLoaded = false;
ma_sound music;
bool musicLoaded = false;
std::string currentMusic; // path of the track that is playing
}

bool initAudio() {
    if (ma_engine_init(nullptr, &engine) != MA_SUCCESS) {
        std::cerr << "Audio: could not start the sound engine\n";
        return false;
    }
    engineReady = true;
    return true;
}

void shutdownAudio() {
    stopMusic();
    if (voiceLoaded) { ma_sound_uninit(&voice); voiceLoaded = false; }
    if (engineReady) { ma_engine_uninit(&engine); engineReady = false; }
}

void playVoice(const std::string& path) {
    if (!engineReady) return;
    if (voiceLoaded) { ma_sound_uninit(&voice); voiceLoaded = false; }
    if (ma_sound_init_from_file(&engine, path.c_str(), 0, nullptr, nullptr, &voice) != MA_SUCCESS) {
        std::cerr << "Audio: could not load " << path << "\n";
        return;
    }
    voiceLoaded = true;
    ma_sound_start(&voice);
}

void playMusic(const std::string& path, float volume) {
    if (!engineReady || (musicLoaded && path == currentMusic)) return; // already playing this one
    stopMusic();
    if (ma_sound_init_from_file(&engine, path.c_str(), 0, nullptr, nullptr, &music) != MA_SUCCESS) {
        std::cerr << "Audio: could not load " << path << "\n";
        return;
    }
    musicLoaded = true;
    currentMusic = path;
    ma_sound_set_looping(&music, MA_TRUE);  // start again when it reaches the end
    ma_sound_set_volume(&music, volume);    // 1.0 = original, 0.3 = 30%
    ma_sound_start(&music);
}

void stopMusic() {
    if (musicLoaded) { ma_sound_uninit(&music); musicLoaded = false; }
    currentMusic.clear();
}

void setMusicVolume(float volume) {
    if (musicLoaded) ma_sound_set_volume(&music, volume);
}
