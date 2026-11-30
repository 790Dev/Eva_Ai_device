#pragma once
#include <Arduino.h>
#include "esp_camera.h"

bool camera_init();
camera_fb_t* camera_capture_jpeg();
void camera_release_fb(camera_fb_t* fb);
