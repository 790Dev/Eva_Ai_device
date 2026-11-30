#pragma once
#include <Arduino.h>

bool audio_init();

// Allocates a WAV buffer in PSRAM and records 16kHz 16-bit Mono audio while buttonPin is LOW.
// Sets outWavLen to total bytes (44-byte WAV header + PCM data). Caller frees with free().
uint8_t* audio_record_wav_while_pressed(int buttonPin, size_t* outWavLen);

// Plays raw 16kHz 16-bit Mono PCM bytes through the MAX98357A I2S speaker amplifier
void audio_play_pcm_chunk(const uint8_t* pcmData, size_t len);
void audio_speaker_silence();
