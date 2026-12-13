#pragma once
#include <stdint.h>

enum class UiAction : uint8_t {
  ScanWifi, ConnectWifi, DisconnectWifi, RefreshData, SetBrightness,
  SetLocation, Reboot, ExploreOffline, ForgetWifi, SetAlwaysOn,
  SetNightDim, SetCommute, RefreshCommute
};
using UiActionCallback = void (*)(UiAction, const char *, const char *);

struct WifiEntry { char ssid[33]; int16_t rssi; bool secure; };
struct ForecastDay { char day[16]; float low, high, rain; int16_t code; };
struct Commute {
  bool configured, valid, fetching;
  char destination[48], origin[48];
  bool originApproximate;           // city centre, not a street address
  int32_t minutes, ageMinutes;      // ageMinutes -1 = unknown
  float km;
  char error[72];
};
struct UiSnapshot {
  char clock[16], date[48], city[48], timezone[48], ssid[33], ip[20];
  char connection[48], message[100], firmware[32], resetReason[32];
  char weatherTime[32], airTime[32], sunrise[8], sunset[8];
  char adminCode[12], browserUrl[64];
  bool wifiConnected, timeSynced, internetAvailable, setupRequired;
  bool weatherValid, airValid, fetching, scanning;
  bool alwaysOnDisplay, nightDim;
  float temperature, feelsLike, humidity, wind, rain, rainNext6h, aqi, pm25;
  double latitude, longitude;
  int16_t weatherCode, rssi;
  int32_t weatherAgeMinutes, airAgeMinutes;
  int32_t today;                    // local day number (days since 1970-01-01), -1 before sync
  int8_t hour, minute;
  uint32_t uptimeSeconds, freeHeap, minimumHeap, psramBytes;
  uint8_t brightness, wifiCount;
  WifiEntry networks[12];
  ForecastDay forecast[3];
  Commute commute;
};

void app_dispatch(UiAction action, const char *first = "", const char *second = "");
bool app_get_snapshot(UiSnapshot &out);
// Commute endpoints as saved (for the browser): JSON object text.
bool app_get_commute_config(char *out, unsigned capacity);
