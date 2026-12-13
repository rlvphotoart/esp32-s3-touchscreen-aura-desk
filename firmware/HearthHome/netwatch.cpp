#include "netwatch.h"
#include "tls_lock.h"
#include <Arduino.h>
#include <WiFi.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <esp_http_client.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <lwip/sockets.h>
#include <lwip/netdb.h>
#include <lwip/etharp.h>
#include <lwip/netif.h>
#include <lwip/tcpip.h>
#include <time.h>
#include <cmath>
#include <cstring>
#include <algorithm>

namespace {
constexpr uint32_t PROBE_MS = 20000;
constexpr uint32_t SCAN_MS = 10UL * 60 * 1000;
constexpr uint32_t SPEED_MS = 6UL * 60 * 60 * 1000;
constexpr uint32_t SAVE_MS = 10UL * 60 * 1000;
constexpr int64_t VALID_TIME = 1735689600;

SemaphoreHandle_t mutex;
NetSnapshot net{};
char path[24] = "/net.json";
// Hour buckets keyed by unix hour; slot = hour % NET_HOURS.
uint32_t bucketHour[NET_HOURS];
uint16_t bucketOk[NET_HOURS], bucketTotal[NET_HOURS];
volatile bool wantSpeed = false, wantScan = false;
bool changed = false;
int failures = 0;
int64_t firstFailure = 0;
bool wifiWasUp = false;

void lock() { xSemaphoreTake(mutex, portMAX_DELAY); }
void unlock() { xSemaphoreGive(mutex); }
int64_t now() { return (int64_t)time(nullptr); }
bool timeValid() { return now() > VALID_TIME; }
template<size_t N> void copyText(char (&t)[N], const char *v) {
  size_t o = 0; for (const char *p = v ? v : ""; *p && o + 1 < N; ++p) if ((uint8_t)*p >= 32) t[o++] = *p;
  while (o && ((uint8_t)t[o - 1] & 0xC0) == 0xC0) --o;  // drop a dangling UTF-8 lead byte
  t[o] = 0;
}
bool parseMac(const char *s, uint8_t mac[6]) {
  unsigned v[6]; if (!s || sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
  for (int i = 0; i < 6; ++i) mac[i] = (uint8_t)v[i]; return true;
}

// ---- reachability -------------------------------------------------------
int32_t tcpConnectMs(const char *ip, uint16_t port, int timeoutMs) {
  int s = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); if (s < 0) return -1;
  lwip_fcntl(s, F_SETFL, lwip_fcntl(s, F_GETFL, 0) | O_NONBLOCK);
  sockaddr_in addr{}; addr.sin_family = AF_INET; addr.sin_port = htons(port); inet_pton(AF_INET, ip, &addr.sin_addr);
  const uint32_t started = millis();
  int r = lwip_connect(s, (sockaddr *)&addr, sizeof(addr));
  int32_t result = -1;
  if (r == 0) result = millis() - started;
  else if (errno == EINPROGRESS) {
    fd_set w; FD_ZERO(&w); FD_SET(s, &w); timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    if (lwip_select(s + 1, nullptr, &w, nullptr, &tv) > 0) {
      int err = 0; socklen_t len = sizeof(err);
      if (lwip_getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0) result = std::max<int32_t>(1, millis() - started);
    }
  }
  lwip_close(s); return result;
}
void addSample(bool ok) {
  if (!timeValid()) return;
  const uint32_t hour = (uint32_t)(now() / 3600); const int slot = hour % NET_HOURS;
  if (bucketHour[slot] != hour) { bucketHour[slot] = hour; bucketOk[slot] = bucketTotal[slot] = 0; }
  bucketTotal[slot]++; if (ok) bucketOk[slot]++;
}
void summarize() {  // caller holds lock
  const uint32_t hour = timeValid() ? (uint32_t)(now() / 3600) : 0;
  uint32_t ok24 = 0, tot24 = 0, ok7 = 0, tot7 = 0;
  for (int i = 0; i < NET_HOURS; ++i) {
    if (!hour || !bucketTotal[i] || bucketHour[i] > hour || hour - bucketHour[i] >= NET_HOURS) continue;
    ok7 += bucketOk[i]; tot7 += bucketTotal[i];
    if (hour - bucketHour[i] < 24) { ok24 += bucketOk[i]; tot24 += bucketTotal[i]; }
  }
  net.uptime24 = tot24 ? 100.f * ok24 / tot24 : NAN; net.uptime7d = tot7 ? 100.f * ok7 / tot7 : NAN;
  for (int h = 0; h < 24; ++h) {
    const uint32_t key = hour - 23 + h; const int slot = key % NET_HOURS;
    net.hourly[h] = (hour && bucketHour[slot] == key && bucketTotal[slot]) ? (uint8_t)(100 * bucketOk[slot] / bucketTotal[slot]) : 255;
  }
  net.outages24 = 0; net.downSeconds24 = 0;
  for (int i = 0; i < net.outageCount; ++i) {
    const auto &o = net.outages[i];
    if (now() - (o.start + o.seconds) < 86400) { net.outages24++; net.downSeconds24 += o.seconds; }
  }
}
void pushOutage(int64_t start, uint8_t cause) {
  memmove(&net.outages[1], &net.outages[0], sizeof(NetOutage) * (NET_OUTAGES - 1));
  net.outages[0] = NetOutage{start, (uint32_t)std::max<int64_t>(0, now() - start), true, cause};
  if (net.outageCount < NET_OUTAGES) net.outageCount++;
}
void probe() {
  const bool wifi = WiFi.status() == WL_CONNECTED;
  int32_t latency = -1;
  if (wifi) { latency = tcpConnectMs("1.1.1.1", 443, 2500); if (latency < 0) latency = tcpConnectMs("8.8.8.8", 53, 2500); }
  const bool ok = latency >= 0;
  lock();
  if (ok) net.monitoring = true;
  net.lastCheck = now(); net.latencyMs = latency;
  if (net.monitoring && timeValid()) {
    addSample(ok);
    if (ok) {
      if (net.outageCount && net.outages[0].ongoing) { net.outages[0].ongoing = false; net.outages[0].seconds = (uint32_t)std::max<int64_t>(1, now() - net.outages[0].start); changed = true; }
      failures = 0;
    } else {
      if (failures++ == 0) firstFailure = now() - PROBE_MS / 1000 / 2;
      if (failures == 2) { pushOutage(firstFailure, wifi ? 0 : 1); changed = true; }
      else if (failures > 2 && net.outageCount && net.outages[0].ongoing) {
        net.outages[0].seconds = (uint32_t)(now() - net.outages[0].start);
        if (!wifi) net.outages[0].cause = 1;
      }
    }
  }
  net.online = ok; summarize(); net.revision++;
  unlock();
  wifiWasUp = wifi;
}

// ---- speed test ---------------------------------------------------------
struct SpeedState { uint64_t bytes; uint32_t first, last, deadline; };
esp_err_t speedEvent(esp_http_client_event_t *e) {
  auto *s = static_cast<SpeedState *>(e->user_data);
  if (e->event_id == HTTP_EVENT_ON_DATA) {
    const uint32_t t = millis(); if (!s->first) s->first = t;
    s->bytes += e->data_len; s->last = t;
    if ((int32_t)(t - s->deadline) >= 0) return ESP_FAIL;  // stop after the measurement window
  }
  return ESP_OK;
}
void speedTest() {
  if (WiFi.status() != WL_CONNECTED || !timeValid()) { lock(); copyText(net.speedNote, "Needs an internet connection."); net.revision++; unlock(); return; }
  lock(); net.speedRunning = true; copyText(net.speedNote, "Measuring download speed..."); net.revision++; unlock();
  tls_client_lock();
  SpeedState st{0, 0, 0, millis() + 12000};
  esp_http_client_config_t c{};
  c.url = "https://speed.cloudflare.com/__down?bytes=40000000";
  c.timeout_ms = 8000; c.event_handler = speedEvent; c.user_data = &st;
  c.crt_bundle_attach = esp_crt_bundle_attach; c.buffer_size = 8192; c.buffer_size_tx = 1024;
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if (h) { esp_http_client_set_header(h, "User-Agent", "HearthHome/1.0 (personal hallway display)"); esp_http_client_perform(h); esp_http_client_cleanup(h); }
  tls_client_unlock();
  const uint32_t window = st.last - st.first;
  lock(); net.speedRunning = false;
  if (st.bytes >= 1000000 && window >= 2000) {
    net.speedMbps = st.bytes * 8.f / (window / 1000.f) / 1e6f; net.speedAt = now();
    snprintf(net.speedNote, sizeof(net.speedNote), "%.1f MB over %.1f s, measured by this device", st.bytes / 1e6, window / 1000.0);
  } else copyText(net.speedNote, "Speed test could not finish. It will retry later.");
  changed = true; net.revision++; unlock();
}

// ---- device discovery ---------------------------------------------------
NetDevice *findDevice(const uint8_t mac[6]) { for (int i = 0; i < net.deviceCount; ++i) if (!memcmp(net.devices[i].mac, mac, 6)) return &net.devices[i]; return nullptr; }
void sortDevices() {
  std::sort(net.devices, net.devices + net.deviceCount, [](const NetDevice &a, const NetDevice &b) {
    if (a.online != b.online) return a.online;
    if (a.known != b.known) return !a.known;
    return ntohl(a.ip) < ntohl(b.ip);
  });
  net.onlineCount = net.newCount = 0;
  for (int i = 0; i < net.deviceCount; ++i) { net.onlineCount += net.devices[i].online; net.newCount += !net.devices[i].known; }
}
void seen(const uint8_t mac[6], uint32_t ip, bool self, bool gateway, bool baseline) {
  NetDevice *d = findDevice(mac);
  if (!d) {
    if (net.deviceCount >= NET_DEVICES) {  // replace the stalest unnamed device
      int victim = -1;
      for (int i = 0; i < net.deviceCount; ++i) if (!net.devices[i].name[0] && !net.devices[i].online && (victim < 0 || net.devices[i].lastSeen < net.devices[victim].lastSeen)) victim = i;
      if (victim < 0) return; d = &net.devices[victim];
    } else d = &net.devices[net.deviceCount++];
    *d = NetDevice{}; memcpy(d->mac, mac, 6); d->firstSeen = now(); d->known = baseline || self;
    changed = true;
  }
  d->ip = ip; d->lastSeen = now(); d->online = true; d->self = self; d->gateway = gateway;
  if (self && !d->name[0]) copyText(d->name, "This display");
}
void scan() {
  if (WiFi.status() != WL_CONNECTED) return;
  const IPAddress me = WiFi.localIP(), mask = WiFi.subnetMask(), gw = WiFi.gatewayIP();
  uint32_t base = (uint32_t)me & (uint32_t)mask;  // IPAddress holds network byte order
  // Larger networks: sweep the display's own /24 to keep scans short.
  if (ntohl((uint32_t)mask) < 0xFFFFFF00u) base = (uint32_t)me & htonl(0xFFFFFF00u);
  const uint32_t first = ntohl(base) + 1;
  uint32_t last = ntohl(base | ~(uint32_t)mask) - 1; if (last > first + 253) last = first + 253;
  lock(); net.scanning = true; net.revision++; const bool baseline = !net.baselineDone; unlock();
  struct Hit { uint8_t mac[6]; uint32_t ip; };
  // Scratch list lives in PSRAM; internal RAM is kept for TLS sessions.
  Hit *hits = static_cast<Hit *>(heap_caps_malloc(sizeof(Hit) * 256, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!hits) { lock(); net.scanning = false; net.revision++; unlock(); return; }
  int hitCount = 0;
  for (uint32_t h = first; h <= last; h += 8) {
    ip4_addr_t targets[8]; int n = 0;
    for (uint32_t a = h; a <= last && n < 8; ++a) if (htonl(a) != (uint32_t)me) targets[n++].addr = htonl(a);
    LOCK_TCPIP_CORE();
    struct netif *nif = netif_default;
    if (nif) for (int i = 0; i < n; ++i) etharp_request(nif, &targets[i]);
    UNLOCK_TCPIP_CORE();
    vTaskDelay(pdMS_TO_TICKS(320));
    LOCK_TCPIP_CORE();
    nif = netif_default;
    if (nif) for (int i = 0; i < n && hitCount < 256; ++i) {
      struct eth_addr *eth = nullptr; const ip4_addr_t *found = nullptr;
      if (etharp_find_addr(nif, &targets[i], &eth, &found) >= 0 && eth) { memcpy(hits[hitCount].mac, eth->addr, 6); hits[hitCount].ip = targets[i].addr; hitCount++; }
    }
    UNLOCK_TCPIP_CORE();
    if (WiFi.status() != WL_CONNECTED) break;
  }
  uint8_t myMac[6]; WiFi.macAddress(myMac);
  lock();
  for (int i = 0; i < net.deviceCount; ++i) net.devices[i].online = false;
  seen(myMac, (uint32_t)me, true, false, true);
  for (int i = 0; i < hitCount; ++i) seen(hits[i].mac, hits[i].ip, false, hits[i].ip == (uint32_t)gw, baseline);
  net.baselineDone = true; net.scanning = false; net.scanAt = now(); sortDevices(); changed = true; net.revision++;
  unlock();
  heap_caps_free(hits);
}

// ---- persistence --------------------------------------------------------
struct PsramAlloc : ArduinoJson::Allocator {
  void *allocate(size_t n) override { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
  void deallocate(void *p) override { heap_caps_free(p); }
  void *reallocate(void *p, size_t n) override { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
} alloc;
void save() {
  JsonDocument d(&alloc);
  lock();
  d["format"] = 1; d["baseline"] = net.baselineDone; d["guestSsid"] = net.guestSsid; d["guestPass"] = net.guestPass;
  if (!std::isnan(net.speedMbps)) { d["speed"] = net.speedMbps; d["speedAt"] = net.speedAt; d["speedNote"] = net.speedNote; }
  JsonArray devs = d["devices"].to<JsonArray>();
  for (int i = 0; i < net.deviceCount; ++i) {
    const auto &x = net.devices[i]; JsonObject o = devs.add<JsonObject>(); char mac[18]; netwatch_format_mac(x.mac, mac, sizeof mac);
    o["mac"] = mac; o["ip"] = x.ip; o["name"] = x.name; o["first"] = x.firstSeen; o["last"] = x.lastSeen; o["known"] = x.known;
  }
  JsonArray outs = d["outages"].to<JsonArray>();
  for (int i = 0; i < net.outageCount; ++i) { JsonArray o = outs.add<JsonArray>(); o.add(net.outages[i].start); o.add(net.outages[i].seconds); o.add(net.outages[i].cause); }
  JsonArray b = d["buckets"].to<JsonArray>();
  for (int i = 0; i < NET_HOURS; ++i) if (bucketTotal[i]) { JsonArray o = b.add<JsonArray>(); o.add(bucketHour[i]); o.add(bucketOk[i]); o.add(bucketTotal[i]); }
  changed = false;
  unlock();
  String tmp = String(path) + ".tmp"; File f = LittleFS.open(tmp, "w"); if (!f) return;
  const size_t n = serializeJson(d, f); f.close(); if (n) { LittleFS.remove(path); LittleFS.rename(tmp, path); }
}
void load() {
  if (!LittleFS.exists(path)) return;
  File f = LittleFS.open(path, "r"); JsonDocument d(&alloc);
  if (!f || f.size() > 65536 || deserializeJson(d, f) || d["format"] != 1) { if (f) f.close(); return; }
  f.close();
  lock();
  net.baselineDone = d["baseline"] | false; copyText(net.guestSsid, d["guestSsid"] | ""); copyText(net.guestPass, d["guestPass"] | "");
  if (d["speed"].is<float>()) { net.speedMbps = d["speed"]; net.speedAt = d["speedAt"] | 0; copyText(net.speedNote, d["speedNote"] | ""); }
  for (JsonObjectConst o : d["devices"].as<JsonArrayConst>()) {
    if (net.deviceCount >= NET_DEVICES) break; NetDevice x{};
    if (!parseMac(o["mac"], x.mac)) continue;
    x.ip = o["ip"].as<uint32_t>(); copyText(x.name, o["name"] | ""); x.firstSeen = o["first"] | 0; x.lastSeen = o["last"] | 0; x.known = o["known"] | true;
    net.devices[net.deviceCount++] = x;
  }
  for (JsonArrayConst o : d["outages"].as<JsonArrayConst>()) {
    if (net.outageCount >= NET_OUTAGES) break;
    net.outages[net.outageCount++] = NetOutage{o[0].as<int64_t>(), o[1].as<uint32_t>(), false, o[2].as<uint8_t>()};
  }
  for (JsonArrayConst o : d["buckets"].as<JsonArrayConst>()) {
    const uint32_t hr = o[0]; const int slot = hr % NET_HOURS; bucketHour[slot] = hr; bucketOk[slot] = o[1]; bucketTotal[slot] = o[2];
  }
  sortDevices(); net.revision++;
  unlock();
}

void worker(void *) {
  load();
  uint32_t nextProbe = millis() + 5000, nextScan = 0, nextSpeed = 0, nextSave = millis() + SAVE_MS;
  bool scheduled = false;
  for (;;) {
    const uint32_t t = millis();
    if ((int32_t)(t - nextProbe) >= 0) { probe(); nextProbe = millis() + PROBE_MS; }
    bool online; lock(); online = net.online; unlock();
    if (online && !scheduled) { nextScan = millis() + 30000; nextSpeed = millis() + 120000; scheduled = true; }
    if (wantScan || (scheduled && online && (int32_t)(t - nextScan) >= 0)) { wantScan = false; scan(); nextScan = millis() + SCAN_MS; }
    if (wantSpeed || (scheduled && online && (int32_t)(t - nextSpeed) >= 0)) {
      wantSpeed = false;
      if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > 60000) { speedTest(); nextSpeed = millis() + SPEED_MS; }
      else { lock(); copyText(net.speedNote, "Waiting for free memory to run the speed test."); net.revision++; unlock(); nextSpeed = millis() + 300000; }
    }
    bool dirty; lock(); dirty = changed; unlock();
    if ((dirty && (int32_t)(millis() - nextSave) >= -540000) || (int32_t)(millis() - nextSave) >= 0) { save(); nextSave = millis() + SAVE_MS; }
    vTaskDelay(pdMS_TO_TICKS(250));
  }
}
} // namespace

void netwatch_start(const char *p) {
  if (mutex) return;
  mutex = xSemaphoreCreateMutex(); if (!mutex) return;
  snprintf(path, sizeof(path), "%s", p);
  net.speedMbps = NAN; net.uptime24 = net.uptime7d = NAN; net.latencyMs = -1;
  memset(net.hourly, 255, sizeof(net.hourly));
  copyText(net.speedNote, "First speed test runs two minutes after the internet is reachable.");
  xTaskCreatePinnedToCore(worker, "hearth-net", 12288, nullptr, 1, nullptr, 0);
}
bool netwatch_online() { if (!mutex) return false; lock(); const bool ok = net.monitoring && net.online; unlock(); return ok; }
bool netwatch_get(NetSnapshot &out) { if (!mutex) return false; lock(); out = net; unlock(); return true; }
uint32_t netwatch_revision() { if (!mutex) return 0; lock(); uint32_t r = net.revision; unlock(); return r; }
void netwatch_request_speedtest() { wantSpeed = true; }
void netwatch_request_scan() { wantScan = true; }
bool netwatch_name_device(const char *macText, const char *name) {
  uint8_t mac[6]; if (!mutex || !parseMac(macText, mac)) return false;
  lock(); NetDevice *d = findDevice(mac); if (d) { copyText(d->name, name); d->known = true; sortDevices(); changed = true; net.revision++; } unlock();
  return d != nullptr;
}
bool netwatch_forget_device(const char *macText) {
  uint8_t mac[6]; if (!mutex || !parseMac(macText, mac)) return false;
  lock(); bool ok = false;
  for (int i = 0; i < net.deviceCount; ++i) if (!memcmp(net.devices[i].mac, mac, 6) && !net.devices[i].self) {
    memmove(&net.devices[i], &net.devices[i + 1], sizeof(NetDevice) * (net.deviceCount - i - 1)); net.deviceCount--; ok = true; break; }
  if (ok) { sortDevices(); changed = true; net.revision++; }
  unlock(); return ok;
}
void netwatch_ack_all() {
  if (!mutex) return; lock(); for (int i = 0; i < net.deviceCount; ++i) net.devices[i].known = true; sortDevices(); changed = true; net.revision++; unlock();
}
bool netwatch_set_guest(const char *ssid, const char *password) {
  if (!mutex || !ssid || strlen(ssid) > 32 || !password || strlen(password) > 63 || (password[0] && strlen(password) < 8)) return false;
  lock(); copyText(net.guestSsid, ssid); copyText(net.guestPass, password); changed = true; net.revision++; unlock(); return true;
}
void netwatch_format_mac(const uint8_t m[6], char *out, size_t n) { snprintf(out, n, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]); }
void netwatch_format_ip(uint32_t ip, char *out, size_t n) { const uint8_t *b = (const uint8_t *)&ip; snprintf(out, n, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]); }
bool netwatch_guest_qr(char *out, size_t capacity) {
  NetSnapshot s; if (!netwatch_get(s) || !s.guestSsid[0]) return false;
  auto escape = [](const char *in, char *o, size_t cap) {
    size_t k = 0; for (const char *p = in; *p && k + 2 < cap; ++p) { if (strchr("\\;,:\"", *p)) o[k++] = '\\'; o[k++] = *p; } o[k] = 0; };
  char ssid[70], pass[130]; escape(s.guestSsid, ssid, sizeof ssid); escape(s.guestPass, pass, sizeof pass);
  if (s.guestPass[0]) snprintf(out, capacity, "WIFI:T:WPA;S:%s;P:%s;;", ssid, pass);
  else snprintf(out, capacity, "WIFI:T:nopass;S:%s;;", ssid);
  return true;
}
