#pragma once
#include <stddef.h>
#include <stdint.h>

constexpr size_t weatherDayCount = 4;
constexpr size_t weatherJsonSize = 448;

struct WeatherDay {
    char date[11] = {};
    float highF = 0;
    float lowF = 0;
    float windMph = 0;
    int code = 0;
    int precipitationPercent = 0;
};

struct WeatherForecast {
    WeatherDay days[weatherDayCount];
    float currentF = 0;
    int currentCode = 0;
    int utcOffsetSeconds = 0;
    char asOf[6] = {};
};

bool WeatherParseForecast(const char *json, size_t length, WeatherForecast &forecast,
                          char *error, size_t errorSize);
const char *WeatherCondition(int code);
// The forecast as one line of JSON, for Cortana. Has no location in it. Returns false if it doesn't fit.
bool WeatherToJson(const WeatherForecast &forecast, char *out, size_t size);
