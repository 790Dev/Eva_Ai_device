#pragma once
#include <Arduino.h>

// Sends recorded WAV audio + optional JPEG frame to FastAPI `/api/query`
// and streams the returned 16kHz 16-bit Mono PCM audio directly to the I2S speaker.
bool backend_send_query_and_play_response(
    const uint8_t* wavData,
    size_t wavLen,
    const uint8_t* jpegData,
    size_t jpegLen,
    const char* mode
);
