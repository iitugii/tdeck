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
void WeatherServiceSetGpsEnabled(bool enabled);
uint32_t WeatherServiceGpsByteCount();
const WeatherStatus &WeatherServiceGet();
