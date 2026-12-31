#pragma once
#include "weather_forecast.h"

struct WeatherStatus {
    bool gpsEnabled = true;
    bool gpsReceiving = false;
    bool gpsFixed = false;
    uint32_t satellites = 0;
    double latitude = 0;
    double longitude = 0;
    bool hasForecast = false;
    // False for a forecast restored after a reset, from another day, or from another location.
    bool forecastCurrent = false;
    bool forecastToday = false;
    bool loading = false;
    bool offline = false;
    uint32_t forecastAgeMinutes = 0;
    WeatherForecast forecast;
    char message[96] = "Waiting for GPS fix";
};

void WeatherServiceInit();
void WeatherServiceUpdate();
void WeatherServiceSetActive(bool active);
void WeatherServiceRefresh();
// Also refresh without the Weather screen, every half hour, while this is on. Without a GPS fix it uses the last
// place that had one, since Cortana is mostly used indoors.
void WeatherServiceKeepFresh(bool enabled);
// The latest forecast as JSON, or "" if there is none. Safe from any task.
void WeatherServiceJson(char *out, size_t size);
bool WeatherServiceSaveForecast(const WeatherForecast &forecast, double latitude, double longitude);
void WeatherServiceSetGpsEnabled(bool enabled);
uint32_t WeatherServiceGpsByteCount();
const WeatherStatus &WeatherServiceGet();
