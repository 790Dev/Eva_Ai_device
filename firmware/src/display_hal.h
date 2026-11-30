#pragma once
#include <Arduino.h>

bool display_init();
void display_show_status(const char* title, const char* subtitle = "");
void display_show_conversation(const String& query, const String& reply);
