#pragma once
#include <stdint.h>

class SPIClass;

enum class WiFiState { Off, Disconnected, Connected, Error };

struct DeviceStatus {
    int batteryPercent = -1; // Voltage-based estimate; unavailable on USB or an invalid reading.
    bool externalPower = false;
    bool sdReady = false;
    bool bluetoothEnabled = false;
    WiFiState wifi = WiFiState::Off;
};

void DeviceStatusInit(SPIClass &spi);
bool DeviceStatusSetBluetooth(bool enabled);
void DeviceStatusUpdate();
const DeviceStatus &DeviceStatusGet();
bool DeviceStatusSyncTime(const char *timezone);
