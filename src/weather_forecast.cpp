#include "weather_forecast.h"
#include <ArduinoJson.h>
#include <math.h>
#include <time.h>

static bool validDate(const char *date, struct tm &parsed)
{
    if (date == nullptr || strlen(date) != 10) return false;
    parsed = {};
    char *end = strptime(date, "%Y-%m-%d", &parsed);
    if (end == nullptr || *end != '\0') return false;
    parsed.tm_isdst = -1;
    if (mktime(&parsed) == -1) return false;
    char normalized[11];
    strftime(normalized, sizeof(normalized), "%Y-%m-%d", &parsed);
    return strcmp(normalized, date) == 0;
}

bool WeatherParseForecast(const char *json, size_t length, WeatherForecast &forecast,
                          char *error, size_t errorSize)
{
    DynamicJsonDocument document(6144);
    DeserializationError result = deserializeJson(document, json, length, DeserializationOption::NestingLimit(8));
    if (result) {
        snprintf(error, errorSize, "Invalid weather JSON: %s", result.c_str());
        return false;
    }
    JsonObjectConst current = document["current"];
    JsonObjectConst daily = document["daily"];
    const char *dates[] = {"time", "weather_code", "temperature_2m_max",
                           "temperature_2m_min", "precipitation_probability_max", "wind_speed_10m_max"};
    for (const char *name : dates) {
        if (!daily[name].is<JsonArrayConst>() || daily[name].size() != weatherDayCount) {
            snprintf(error, errorSize, "Expected four complete forecast days");
            return false;
        }
    }
    const char *fahrenheit = "\xC2\xB0" "F";
    if (strcmp(document["current_units"]["temperature_2m"] | "", fahrenheit) != 0 ||
        strcmp(document["daily_units"]["temperature_2m_max"] | "", fahrenheit) != 0 ||
        strcmp(document["daily_units"]["temperature_2m_min"] | "", fahrenheit) != 0 ||
        strcmp(document["daily_units"]["wind_speed_10m_max"] | "", "mp/h") != 0 ||
        !current["temperature_2m"].is<float>() || !current["weather_code"].is<int>() ||
        !document["utc_offset_seconds"].is<int>()) {
        snprintf(error, errorSize, "Incomplete weather data or wrong units");
        return false;
    }

    WeatherForecast candidate;
    candidate.currentF = current["temperature_2m"];
    candidate.currentCode = current["weather_code"];
    candidate.utcOffsetSeconds = document["utc_offset_seconds"];
    if (!isfinite(candidate.currentF) || candidate.currentCode < 0 || candidate.currentCode > 99 ||
        candidate.utcOffsetSeconds < -43200 || candidate.utcOffsetSeconds > 50400) {
        snprintf(error, errorSize, "Invalid current weather values");
        return false;
    }
    char expectedDate[11] = {};
    for (size_t i = 0; i < weatherDayCount; ++i) {
        WeatherDay &day = candidate.days[i];
        const char *date = daily["time"][i];
        struct tm parsed;
        if (!validDate(date, parsed) || (i > 0 && strcmp(expectedDate, date) != 0) ||
            !daily["temperature_2m_max"][i].is<float>() ||
            !daily["temperature_2m_min"][i].is<float>() ||
            !daily["wind_speed_10m_max"][i].is<float>() ||
            !daily["weather_code"][i].is<int>() ||
            !daily["precipitation_probability_max"][i].is<int>()) {
            snprintf(error, errorSize, "Incomplete or nonconsecutive forecast days");
            return false;
        }
        strlcpy(day.date, date, sizeof(day.date));
        day.highF = daily["temperature_2m_max"][i];
        day.lowF = daily["temperature_2m_min"][i];
        day.windMph = daily["wind_speed_10m_max"][i];
        day.code = daily["weather_code"][i];
        day.precipitationPercent = daily["precipitation_probability_max"][i];
        if (!isfinite(day.highF) || !isfinite(day.lowF) || day.lowF > day.highF ||
            !isfinite(day.windMph) || day.windMph < 0 ||
            day.code < 0 || day.code > 99 || day.precipitationPercent < 0 || day.precipitationPercent > 100) {
            snprintf(error, errorSize, "Invalid daily forecast values");
            return false;
        }
        parsed.tm_mday++;
        parsed.tm_isdst = -1;
        mktime(&parsed);
        strftime(expectedDate, sizeof(expectedDate), "%Y-%m-%d", &parsed);
    }
    const char *asOf = current["time"];
    if (asOf == nullptr || strlen(asOf) < 16 || asOf[10] != 'T' || asOf[13] != ':' ||
        strncmp(asOf, candidate.days[0].date, 10) != 0) {
        snprintf(error, errorSize, "Missing current weather timestamp");
        return false;
    }
    memcpy(candidate.asOf, asOf + 11, 5);
    candidate.asOf[5] = '\0';
    forecast = candidate;
    error[0] = '\0';
    return true;
}

bool WeatherToJson(const WeatherForecast &forecast, char *out, size_t size)
{
    // {"at":"2026-12-31T13:45","utc":-18000,"now":[81,"Partly cloudy"],"days":[["2026-12-31",83,70,10,12,"Rain"],...]}
    int used = snprintf(out, size, "{\"at\":\"%sT%s\",\"utc\":%d,\"now\":[%.0f,\"%s\"],\"days\":[",
                        forecast.days[0].date, forecast.asOf, forecast.utcOffsetSeconds,
                        forecast.currentF, WeatherCondition(forecast.currentCode));
    for (size_t i = 0; i < weatherDayCount && used > 0 && (size_t)used < size; ++i) {
        const WeatherDay &day = forecast.days[i];
        used += snprintf(out + used, size - used, "%s[\"%s\",%.0f,%.0f,%d,%.0f,\"%s\"]%s", i ? "," : "", day.date,
                         day.highF, day.lowF, day.precipitationPercent, day.windMph, WeatherCondition(day.code),
                         i + 1 == weatherDayCount ? "]}" : "");
    }
    return used > 0 && (size_t)used < size;
}

const char *WeatherCondition(int code)
{
    switch (code) {
        case 0: return "Clear sky";
        case 1: return "Mainly clear";
        case 2: return "Partly cloudy";
        case 3: return "Overcast";
        case 45: case 48: return "Fog";
        case 51: case 53: case 55: return "Drizzle";
        case 56: case 57: return "Freezing drizzle";
        case 61: case 63: case 65: return "Rain";
        case 66: case 67: return "Freezing rain";
        case 71: case 73: case 75: return "Snow";
        case 77: return "Snow grains";
        case 80: case 81: case 82: return "Rain showers";
        case 85: case 86: return "Snow showers";
        case 95: return "Thunderstorm";
        case 96: case 99: return "Thunderstorm / hail";
        default: return "Unknown conditions";
    }
}
