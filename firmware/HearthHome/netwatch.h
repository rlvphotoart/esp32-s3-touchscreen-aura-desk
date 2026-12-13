#pragma once
// Network guardian: internet reachability, outages, uptime history, device
// speed test and local device discovery (ARP). Runs in its own task.
#include <stdint.h>
#include <stddef.h>

constexpr int NET_DEVICES = 48, NET_OUTAGES = 20, NET_HOURS = 168;

struct NetOutage {
  int64_t start;      // unix seconds
  uint32_t seconds;   // duration so far
  bool ongoing;
  uint8_t cause;      // 0 internet unreachable, 1 Wi-Fi lost
};
struct NetDevice {
  uint8_t mac[6];
  uint32_t ip;        // network byte order as in lwIP
  char name[24];
  int64_t firstSeen, lastSeen;
  bool known, online, self, gateway;
};
struct NetSnapshot {
  uint32_t revision;
  bool monitoring;            // at least one successful check since boot
  bool online;                // last check result
  int32_t latencyMs;          // TCP connect time to a public resolver, -1 unknown
  int64_t lastCheck;
  float uptime24, uptime7d;   // percent, NAN when no samples
  uint16_t outages24;
  uint32_t downSeconds24;
  uint8_t hourly[24];         // availability per hour, oldest first; 255 = no data
  uint8_t outageCount;
  NetOutage outages[NET_OUTAGES];  // newest first
  float speedMbps;            // NAN until measured
  int64_t speedAt;
  bool speedRunning;
  char speedNote[72];
  uint8_t deviceCount, onlineCount, newCount;
  int64_t scanAt;
  bool scanning, baselineDone;
  NetDevice devices[NET_DEVICES];  // online first, then by IP
  char guestSsid[33], guestPass[64];
};

void netwatch_start(const char *path);
bool netwatch_get(NetSnapshot &out);
bool netwatch_online();   // last reachability check succeeded
uint32_t netwatch_revision();
void netwatch_request_speedtest();
void netwatch_request_scan();
bool netwatch_name_device(const char *mac, const char *name);   // "aa:bb:..": marks known
bool netwatch_forget_device(const char *mac);
void netwatch_ack_all();
bool netwatch_set_guest(const char *ssid, const char *password);
void netwatch_format_mac(const uint8_t mac[6], char *out, size_t capacity);
void netwatch_format_ip(uint32_t ip, char *out, size_t capacity);
// Wi-Fi QR payload (WIFI:T:WPA;S:...;P:...;;) with escaping; false when no guest network.
bool netwatch_guest_qr(char *out, size_t capacity);
