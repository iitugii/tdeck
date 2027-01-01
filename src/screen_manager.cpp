#include "screen_manager.h"
#include "screens/lock_screen.h"
#include "screens/home_screen.h"
#include "screens/settings_screen.h"
#include "screens/placeholder_screen.h"
#include "screens/weather_screen.h"
#include "screens/cortana_screen.h"
#include "screens/todo_screen.h"

static AppScreen current = AppScreen::Lock;

void ScreenManagerInit() { ScreenManagerShow(AppScreen::Lock); }

void ScreenManagerShow(AppScreen screen)
{
    lv_obj_clean(lv_screen_active());
    current = screen;
    switch (screen) {
        case AppScreen::Lock: LockScreenCreate(lv_screen_active()); break;
        case AppScreen::Home: HomeScreenCreate(lv_screen_active()); break;
        case AppScreen::Settings: SettingsScreenCreate(lv_screen_active()); break;
        case AppScreen::Weather: WeatherScreenCreate(lv_screen_active()); break;
        case AppScreen::Cortana: CortanaScreenCreate(lv_screen_active()); break;
        case AppScreen::Todo: TodoScreenCreate(lv_screen_active()); break;
        default: PlaceholderScreenCreate(lv_screen_active(), screen); break;
    }
}

AppScreen ScreenManagerCurrent() { return current; }
