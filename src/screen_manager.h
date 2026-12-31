#pragma once
#include <lvgl.h>

enum class AppScreen { Lock, Home, Settings, Brief, Salons, Reef, HomeAssistant, Mesh, Weather, Map, Cortana };
void ScreenManagerInit();
void ScreenManagerShow(AppScreen screen);
AppScreen ScreenManagerCurrent();
