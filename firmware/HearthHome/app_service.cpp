#include "app_service.h"
#include "web_service.h"
#include "firmware_version.h"
#include "hub.h"
#include "netwatch.h"
#include "tls_lock.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <Preferences.h>
#include <LittleFS.h>
#include <esp_http_client.h>
#include <esp_tls.h>
#include <esp_crt_bundle.h>
#include <mbedtls/ssl.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <esp_psram.h>
#include <time.h>
#include <math.h>
#include <algorithm>
#include <atomic>

namespace {
constexpr uint32_t WEATHER_INTERVAL = 30UL * 60 * 1000;
constexpr uint32_t AIR_INTERVAL = 60UL * 60 * 1000;
constexpr size_t HTTP_LIMIT = 32768;
SemaphoreHandle_t stateMutex;
QueueHandle_t commands;
TaskHandle_t networkTask;
UiSnapshot state{};
Preferences prefs;
String savedSsid, savedPassword, city = "Bucharest", zone = "Europe/Bucharest";
double latitude = 44.4268, longitude = 26.1025;
uint32_t nextWeather, nextAir, nextCommute, nextRetry, connectionStart, lastCache;
bool fsReady, forceRefresh, webStarted;
uint32_t nextWebRetry;
std::atomic<bool> initialized{false};
volatile uint16_t lastDisconnectReason;
time_t weatherFetched, airFetched;
time_t commuteFetched;
SemaphoreHandle_t tlsMutex;
// Commute endpoints. Origin defaults to the saved city until a street is set.
String destQuery = "Centrul Tehnic Titu", destName, originQuery, originName;
double destLat = NAN, destLon = NAN, originLat = NAN, originLon = NAN;
struct Command { UiAction action; char first[129], second[513]; };
struct PsramAllocator : ArduinoJson::Allocator {
  void *allocate(size_t n) override { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
  void deallocate(void *p) override { heap_caps_free(p); }
  void *reallocate(void *p, size_t n) override { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
} jsonAllocator;
struct HttpBody { String data; bool tooLarge = false, tlsFailure = false; int tlsCode = 0, tlsFlags = 0; esp_err_t tlsError = ESP_OK; };
char tlsDetail[96];  // last TLS failure, shown in the card that failed
struct HttpOutcome { const char *error = nullptr; uint16_t status = 0; };

bool broadCiphers=false;  // set for one retry when a host rejects the AEAD-only offer
esp_err_t attachApiRoots(void *configuration) {
  const esp_err_t result=esp_crt_bundle_attach(configuration);
  if(result!=ESP_OK || broadCiphers) return result;
  // Offer interoperable TLS 1.2 AEAD suites. Some public API frontends reject
  // the SDK's broad legacy cipher offer before sending a server certificate.
  // Trust roots, hostname checks, groups and signatures retain SDK defaults.
  static const int suites[]={
    MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
    MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,0};
  mbedtls_ssl_conf_ciphersuites(static_cast<mbedtls_ssl_config *>(configuration),suites);
  return ESP_OK;
}

template<size_t N> void text(char (&target)[N], const char *value) { strlcpy(target, value ? value : "", N); }
void lock() { xSemaphoreTake(stateMutex, portMAX_DELAY); }
void unlock() { xSemaphoreGive(stateMutex); }
void message(const char *value) { lock(); text(state.message, value); unlock(); }
String encoded(const String &value) {
  String result; result.reserve(value.length() * 3);
  const char hex[] = "0123456789ABCDEF";
  for (size_t i=0;i<value.length();++i) { uint8_t c=value[i]; if (isalnum(c)||c=='-'||c=='_'||c=='.') result+=(char)c;
    else { result+='%'; result+=hex[c>>4]; result+=hex[c&15]; } }
  return result;
}
esp_err_t httpEvent(esp_http_client_event_t *event) {
  auto *body = static_cast<HttpBody *>(event->user_data);
  if((event->event_id==HTTP_EVENT_ERROR || event->event_id==HTTP_EVENT_DISCONNECTED) && event->data) {
    int tlsCode=0, tlsFlags=0;
    const esp_err_t tlsError=esp_tls_get_and_clear_last_error(static_cast<esp_tls_error_handle_t>(event->data),&tlsCode,&tlsFlags);
    if(tlsCode || tlsFlags || tlsError==ESP_ERR_MBEDTLS_SSL_HANDSHAKE_FAILED) { body->tlsFailure=true; body->tlsCode=tlsCode; body->tlsFlags=tlsFlags; body->tlsError=tlsError; }
  }
  if (event->event_id == HTTP_EVENT_ON_DATA) {
    if (body->data.length() + event->data_len > HTTP_LIMIT) { body->tooLarge=true; return ESP_FAIL; }
    if (!body->data.concat(static_cast<const char *>(event->data), event->data_len)) { body->tooLarge=true; return ESP_FAIL; }
  }
  return ESP_OK;
}
bool getHttps(const String &url, String &result, HttpOutcome *outcome=nullptr) {
  if(outcome) *outcome=HttpOutcome{};
  const auto fail=[outcome](const char *reason) { if(outcome) outcome->error=reason; return false; };
  if(!url.startsWith("https://") || url.indexOf('#')>=0) return fail("Use a public HTTPS address without credentials.");
  int hostEnd=url.indexOf('/',8), query=url.indexOf('?',8);
  if(hostEnd<0 || (query>=0 && query<hostEnd)) hostEnd=query;
  if(hostEnd<0) hostEnd=url.length();
  String host=url.substring(8,hostEnd);
  if(host.indexOf('@')>=0) return fail("Use a public HTTPS address without credentials.");
  int port=host.indexOf(':'); if(port>=0) host=host.substring(0,port);
  IPAddress resolved;
  if(!WiFi.hostByName(host.c_str(),resolved)) return fail("API hostname could not be resolved. Try again later.");
  if(resolved[0]==0 || resolved[0]==10 || resolved[0]==127 || resolved[0]>=224 ||
     (resolved[0]==169 && resolved[1]==254) || (resolved[0]==172 && resolved[1]>=16 && resolved[1]<=31) ||
     (resolved[0]==192 && resolved[1]==168) || (resolved[0]==100 && resolved[1]>=64 && resolved[1]<=127)) return fail("The API must resolve to a public internet address.");
  HttpBody body; body.data.reserve(4096);
  esp_http_client_config_t config{};
  config.url=url.c_str(); config.timeout_ms=12000; config.event_handler=httpEvent;
  config.user_data=&body; config.crt_bundle_attach=attachApiRoots;
  config.buffer_size=2048; config.buffer_size_tx=1024; config.disable_auto_redirect=true;
  auto client=esp_http_client_init(&config);
  if (!client) return fail("Unable to prepare the request. Try again later.");
  esp_http_client_set_header(client,"User-Agent","HearthHome/1.0 (personal hallway display; github.com/rlvphotoart)");
  esp_http_client_set_header(client,"Accept-Language","en");
  tls_client_lock();
  const esp_err_t err=esp_http_client_perform(client);
  const int status=esp_http_client_get_status_code(client);
  if(outcome && status>0 && status<=599) outcome->status=status;
  esp_http_client_cleanup(client);
  tls_client_unlock();
  // An authenticated HTTPS response proves reachability even when a provider
  // refuses one request. A failed provider must not demote an established router.
  if(status>=100 && status<=599) { lock(); state.internetAvailable=true; unlock(); }
  if(body.tooLarge) return fail("API response exceeds 32 KB. Choose a smaller endpoint.");
  if(err!=ESP_OK) {
    if(body.tlsFailure) {
      if(!broadCiphers) {  // retry once with the SDK's full cipher offer
        broadCiphers=true; const bool ok=getHttps(url,result,outcome); broadCiphers=false; return ok;
      }
      snprintf(tlsDetail,sizeof(tlsDetail),"Secure connection failed (TLS -0x%04X, cert 0x%X, internal RAM %u B).",
               (unsigned)(-body.tlsCode),(unsigned)body.tlsFlags,(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
      Serial.printf("HEARTH_TLS host=%s err=0x%x mbedtls=-0x%04X flags=0x%X largest=%u\n",host.c_str(),(unsigned)body.tlsError,(unsigned)(-body.tlsCode),(unsigned)body.tlsFlags,(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
      if(outcome) outcome->status=0; return fail(tlsDetail);
    }
    return fail("API request failed or timed out. Try again later.");
  }
  if(status!=200) {
    if(status==401 || status==403) return fail("Provider refused access. Choose a public API that needs no key.");
    if(status==404) return fail("API address was not found. Check its endpoint.");
    if(status==429) return fail("Provider rate limit reached. Retrying in 5 minutes.");
    if(status>=300 && status<400) return fail("API redirected the request. Use its final HTTPS address.");
    return fail("Provider returned an HTTP error. Check the API address.");
  }
  if(body.data.isEmpty()) return fail("API returned an empty response.");
  result=std::move(body.data); return true;
}
bool finiteNumber(JsonVariantConst value) { return value.is<float>() && isfinite(value.as<float>()); }
void configureClock() {
  // Full daylight-saving rules for the chosen region; no guessed UTC offset.
  const char *rule="UTC0";
  if(zone=="Europe/Bucharest"||zone=="Europe/Helsinki"||zone=="Europe/Athens"||zone=="Europe/Sofia") rule="EET-2EEST,M3.5.0/3,M10.5.0/4";
  else if(zone=="Europe/Amsterdam"||zone=="Europe/Berlin"||zone=="Europe/Budapest"||zone=="Europe/Brussels"||zone=="Europe/Belgrade"||zone=="Europe/Madrid"||zone=="Europe/Paris"||zone=="Europe/Prague"||zone=="Europe/Rome"||zone=="Europe/Stockholm"||zone=="Europe/Warsaw"||zone=="Europe/Vienna"||zone=="Europe/Zurich") rule="CET-1CEST,M3.5.0/2,M10.5.0/3";
  else if(zone=="Europe/London"||zone=="Europe/Dublin"||zone=="Europe/Lisbon") rule="GMT0BST,M3.5.0/1,M10.5.0/2";
  else if(zone=="Europe/Istanbul"||zone=="Europe/Moscow") rule="MSK-3";
  else if(zone=="America/New_York") rule="EST5EDT,M3.2.0/2,M11.1.0/2";
  else if(zone=="America/Chicago") rule="CST6CDT,M3.2.0/2,M11.1.0/2";
  else if(zone=="America/Denver") rule="MST7MDT,M3.2.0/2,M11.1.0/2";
  else if(zone=="America/Los_Angeles") rule="PST8PDT,M3.2.0/2,M11.1.0/2";
  else if(zone=="Asia/Tokyo") rule="JST-9";
  else if(zone=="Asia/Dubai") rule="GST-4";
  else if(zone=="Asia/Singapore") rule="SGT-8";
  configTzTime(rule,"pool.ntp.org","time.cloudflare.com");
  lock(); text(state.timezone,strcmp(rule,"UTC0")==0 ? "UTC" : zone.c_str()); unlock();
}
void syncConnectionState() {
  const bool connected=WiFi.status()==WL_CONNECTED;
  const time_t now=time(nullptr);
  lock(); state.wifiConnected=connected; state.timeSynced=now>1735689600;
  state.rssi=connected ? WiFi.RSSI() : 0;
  text(state.ip,connected ? WiFi.localIP().toString().c_str() : "");
  text(state.ssid,savedSsid.c_str());
  if (connected) { text(state.connection,state.internetAvailable ? "Online" : "Router connected");
    snprintf(state.browserUrl,sizeof(state.browserUrl),"https://%s",state.ip); }
  else { state.internetAvailable=false; text(state.connection,savedSsid.isEmpty() ? "Offline" : "Connecting"); state.browserUrl[0]=0; }
  unlock();
}
void beginConnection() {
  if(savedSsid.isEmpty()) return;
  WiFi.disconnect(false,false); delay(100);
  WiFi.begin(savedSsid.c_str(),savedPassword.c_str());
  connectionStart=millis(); nextRetry=millis()+30000;
  message("Connecting to your router...");
}
void scanNetworks() {
  lock(); state.scanning=true; unlock(); message("Looking for 2.4 GHz networks...");
  const int count=WiFi.scanNetworks(false,true,false,200);
  lock(); state.wifiCount=0;
  for(int i=0;i<count && state.wifiCount<12;i++) {
    const String ssid=WiFi.SSID(i); if(ssid.isEmpty()) continue;
    bool duplicate=false; for(int j=0;j<state.wifiCount;j++) if(ssid==state.networks[j].ssid) duplicate=true;
    if(duplicate) continue;
    auto &entry=state.networks[state.wifiCount++]; text(entry.ssid,ssid.c_str());
    entry.rssi=WiFi.RSSI(i); entry.secure=WiFi.encryptionType(i)!=WIFI_AUTH_OPEN;
  }
  state.scanning=false; unlock(); WiFi.scanDelete();
  message(count<0 ? "Scan unavailable. Enter your network manually." : "Choose your network, or enter it manually.");
}
bool fetchWeather() {
  String url="https://api.open-meteo.com/v1/forecast?latitude="+String(latitude,5)+"&longitude="+String(longitude,5);
  url+="&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m";
  url+="&hourly=precipitation_probability&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset,precipitation_probability_max&forecast_days=3&timezone="+encoded(zone);
  String body; if(!getHttps(url,body)) return false;
  JsonDocument doc(&jsonAllocator); if(deserializeJson(doc,body)) return false;
  const auto validIso=[](const char *value,bool timestamp) {
    if(!value) return false; const size_t n=strlen(value);
    if(timestamp ? (n!=16 && n!=19) : n!=10) return false;
    for(size_t i=0;i<n;i++) {
      if(i==4 || i==7) {if(value[i]!='-') return false;}
      else if(i==10) {if(value[i]!='T') return false;}
      else if(i==13 || i==16) {if(value[i]!=':') return false;}
      else if(value[i]<'0' || value[i]>'9') return false;
    }
    int year=atoi(value),month=atoi(value+5),day=atoi(value+8);
    if(year<2000 || year>2099 || month<1 || month>12 || day<1) return false;
    const int days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    int maximum=days[month-1]+(month==2 && year%4==0 && (year%100!=0 || year%400==0));
    return day<=maximum && (!timestamp || (atoi(value+11)<=23 && atoi(value+14)<=59 && (n==16 || atoi(value+17)<=59)));
  };
  const auto weatherCode=[](JsonVariantConst value) {
    if(!finiteNumber(value)) return false;const float number=value.as<float>();
    if(number<0 || number>99 || number!=floorf(number)) return false;
    switch(int(number)) {case 0:case 1:case 2:case 3:case 45:case 48:case 51:case 53:case 55:case 56:case 57:case 61:case 63:case 65:case 66:case 67:case 71:case 73:case 75:case 77:case 80:case 81:case 82:case 85:case 86:case 95:case 96:case 99:return true;default:return false;}
  };
  JsonObjectConst current=doc["current"].as<JsonObjectConst>();
  if(!finiteNumber(current["temperature_2m"]) || !finiteNumber(current["apparent_temperature"]) || !finiteNumber(current["relative_humidity_2m"]) || !finiteNumber(current["wind_speed_10m"]) || !weatherCode(current["weather_code"]) || !current["time"].is<const char *>()) return false;
  if(current["relative_humidity_2m"].as<float>()<0 || current["relative_humidity_2m"].as<float>()>100 || current["wind_speed_10m"].as<float>()<0) return false;
  const char *currentTime=current["time"].as<const char *>();if(!validIso(currentTime,true)) return false;
  JsonObjectConst daily=doc["daily"].as<JsonObjectConst>();
  const char *required[]={"time","temperature_2m_min","temperature_2m_max","precipitation_probability_max","weather_code"};
  for(const char *key:required) if(!daily[key].is<JsonArrayConst>() || daily[key].size()<3) return false;
  ForecastDay forecast[3]{};
  const auto dayNumber=[](const char *value) {
    const int year=atoi(value),month=atoi(value+5),day=atoi(value+8),previous=year-1;
    const int cumulative[]={0,31,59,90,120,151,181,212,243,273,304,334};
    return 365*previous+previous/4-previous/100+previous/400+cumulative[month-1]+day+(month>2 && year%4==0 && (year%100!=0 || year%400==0));
  };
  for(int i=0;i<3;i++) {
    if(!daily["time"][i].is<const char *>() || !validIso(daily["time"][i].as<const char *>(),false) ||
       !finiteNumber(daily["temperature_2m_min"][i]) || !finiteNumber(daily["temperature_2m_max"][i]) ||
       !finiteNumber(daily["precipitation_probability_max"][i]) || !weatherCode(daily["weather_code"][i])) return false;
    if(i==0 ? strncmp(daily["time"][0].as<const char *>(),currentTime,10)!=0 : dayNumber(daily["time"][i].as<const char *>())!=dayNumber(daily["time"][i-1].as<const char *>())+1) return false;
    auto &day=forecast[i];text(day.day,i==0?"Today":i==1?"Tomorrow":"Next day");
    day.low=daily["temperature_2m_min"][i].as<float>();day.high=daily["temperature_2m_max"][i].as<float>();
    day.rain=daily["precipitation_probability_max"][i].as<float>();day.code=daily["weather_code"][i].as<int>();
    if(day.low>day.high || day.rain<0 || day.rain>100) return false;
  }
  // An absent/unmatched hourly probability is unknown, rather than zero rain.
  float rain=NAN;
  auto hours=doc["hourly"]["time"].as<JsonArrayConst>();
  auto probabilities=doc["hourly"]["precipitation_probability"].as<JsonArrayConst>();
  float next6=NAN;
  if(!hours.isNull() && hours.size()==probabilities.size()) for(size_t i=0;i<hours.size();i++) {
    if(!hours[i].is<const char *>() || !validIso(hours[i].as<const char *>(),true)) continue;
    if(strncmp(hours[i].as<const char *>(),currentTime,13)==0) {
      if(finiteNumber(probabilities[i])) {const float p=probabilities[i].as<float>();if(p>=0 && p<=100) rain=p;}
      // Highest hourly probability over the next six hours, for the door advice.
      for(size_t k=i;k<hours.size() && k<i+6;k++) if(finiteNumber(probabilities[k])) {
        const float p=probabilities[k].as<float>(); if(p>=0 && p<=100) next6=isnan(next6)?p:std::max(next6,p); }
      break;
    }
  }
  const char *rise=daily["sunrise"][0].is<const char *>()?daily["sunrise"][0].as<const char *>():nullptr;
  const char *set=daily["sunset"][0].is<const char *>()?daily["sunset"][0].as<const char *>():nullptr;
  // Polar days/nights can have no sunrise/sunset; preserve the missing state.
  if((rise && !validIso(rise,true)) || (set && !validIso(set,true))) return false;
  lock(); state.temperature=current["temperature_2m"]; state.feelsLike=current["apparent_temperature"];
  state.humidity=current["relative_humidity_2m"]; state.wind=current["wind_speed_10m"];
  state.weatherCode=current["weather_code"].as<int>();state.rain=rain;state.rainNext6h=next6;text(state.weatherTime,currentTime);
  for(int i=0;i<3;i++) state.forecast[i]=forecast[i];
  state.sunrise[0]=state.sunset[0]=0;
  if(rise) {memcpy(state.sunrise,rise+11,5);state.sunrise[5]=0;}
  if(set) {memcpy(state.sunset,set+11,5);state.sunset[5]=0;}
  state.weatherValid=true; state.internetAvailable=true; weatherFetched=time(nullptr); state.weatherAgeMinutes=0; unlock();
  return true;
}
bool fetchAir() {
  String url="https://air-quality-api.open-meteo.com/v1/air-quality?latitude="+String(latitude,5)+"&longitude="+String(longitude,5)+"&current=european_aqi,pm2_5&timezone="+encoded(zone);
  String body; if(!getHttps(url,body)) return false;
  JsonDocument doc(&jsonAllocator); if(deserializeJson(doc,body)) return false;
  auto current=doc["current"].as<JsonObjectConst>();
  if(!finiteNumber(current["european_aqi"]) || !finiteNumber(current["pm2_5"]) || current["european_aqi"].as<float>()<0 || current["pm2_5"].as<float>()<0 || !current["time"].is<const char *>()) return false;
  const char *timestamp=current["time"].as<const char *>();const size_t n=strlen(timestamp);
  if(n!=16 && n!=19) return false;
  for(size_t i=0;i<n;i++) {
    if(i==4 || i==7) {if(timestamp[i]!='-') return false;}
    else if(i==10) {if(timestamp[i]!='T') return false;}
    else if(i==13 || i==16) {if(timestamp[i]!=':') return false;}
    else if(timestamp[i]<'0' || timestamp[i]>'9') return false;
  }
  const int year=atoi(timestamp),month=atoi(timestamp+5),day=atoi(timestamp+8);
  if(year<2000 || year>2099 || month<1 || month>12 || day<1 || atoi(timestamp+11)>23 || atoi(timestamp+14)>59 || (n==19 && atoi(timestamp+17)>59)) return false;
  const int days[]={31,28,31,30,31,30,31,31,30,31,30,31};
  if(day>days[month-1]+(month==2 && year%4==0 && (year%100!=0 || year%400==0))) return false;
  lock(); state.aqi=current["european_aqi"]; state.pm25=current["pm2_5"]; state.airValid=true;
  text(state.airTime,timestamp);airFetched=time(nullptr);state.airAgeMinutes=0;state.internetAvailable=true;unlock();return true;
}
void loadCache() {
  if(!fsReady || !LittleFS.exists("/cache.json")) return;
  File file=LittleFS.open("/cache.json","r"); JsonDocument doc(&jsonAllocator);
  if(!file || file.size()>8192 || deserializeJson(doc,file)) { file.close(); return; } file.close();
  if(String(doc["city"] | "")!=city) return;
  const auto validIso=[](const char *value,bool timestamp) {
    if(!value) return false;const size_t n=strlen(value);
    if(timestamp ? (n!=16 && n!=19) : n!=10) return false;
    for(size_t i=0;i<n;i++) {
      if(i==4 || i==7) {if(value[i]!='-') return false;}
      else if(i==10) {if(value[i]!='T') return false;}
      else if(i==13 || i==16) {if(value[i]!=':') return false;}
      else if(value[i]<'0' || value[i]>'9') return false;
    }
    int year=atoi(value),month=atoi(value+5),day=atoi(value+8);
    if(year<2000 || year>2099 || month<1 || month>12 || day<1) return false;
    const int days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    int maximum=days[month-1]+(month==2 && year%4==0 && (year%100!=0 || year%400==0));
    return day<=maximum && (!timestamp || (atoi(value+11)<=23 && atoi(value+14)<=59 && (n==16 || atoi(value+17)<=59)));
  };
  const auto validClock=[](JsonVariantConst value) {
    if(!value.is<const char *>()) return false;const char *s=value.as<const char *>();
    if(!*s) return true;
    return strlen(s)==5 && s[0]>='0' && s[0]<='9' && s[1]>='0' && s[1]<='9' && s[2]==':' && s[3]>='0' && s[3]<='9' && s[4]>='0' && s[4]<='9' && atoi(s)<=23 && atoi(s+3)<=59;
  };
  const auto validFetched=[](JsonVariantConst value) {
    if(!value.is<int64_t>()) return false;const int64_t timestamp=value.as<int64_t>();
    if(timestamp<1735689600LL || timestamp>=4102444800LL) return false;
    const time_t now=time(nullptr);return now<1735689600 || timestamp<=int64_t(now)+300;
  };
  const auto validCode=[](JsonVariantConst value) {
    if(!finiteNumber(value)) return false;const float number=value.as<float>();
    if(number<0 || number>99 || number!=floorf(number)) return false;
    switch(int(number)) {case 0:case 1:case 2:case 3:case 45:case 48:case 51:case 53:case 55:case 56:case 57:case 61:case 63:case 65:case 66:case 67:case 71:case 73:case 75:case 77:case 80:case 81:case 82:case 85:case 86:case 95:case 96:case 99:return true;default:return false;}
  };
  bool weatherOk=doc["weatherValid"].is<bool>() && doc["weatherValid"].as<bool>() &&
    finiteNumber(doc["temperature"]) && finiteNumber(doc["feelsLike"]) && finiteNumber(doc["humidity"]) &&
    doc["humidity"].as<float>()>=0 && doc["humidity"].as<float>()<=100 && finiteNumber(doc["wind"]) && doc["wind"].as<float>()>=0 &&
    validCode(doc["weatherCode"]) && doc["weatherTime"].is<const char *>() && validIso(doc["weatherTime"].as<const char *>(),true) &&
    validFetched(doc["weatherFetched"]) && validClock(doc["sunrise"]) && validClock(doc["sunset"]) &&
    doc["forecast"].is<JsonArrayConst>() && doc["forecast"].size()==3;
  if(!doc["rain"].isNull() && (!finiteNumber(doc["rain"]) || doc["rain"].as<float>()<0 || doc["rain"].as<float>()>100)) weatherOk=false;
  if(weatherOk) for(int i=0;i<3;i++) {
    JsonObjectConst day=doc["forecast"][i].as<JsonObjectConst>();const char *expected=i==0?"Today":i==1?"Tomorrow":"Next day";
    if(day.isNull() || !day["day"].is<const char *>() || strcmp(day["day"].as<const char *>(),expected)!=0 ||
       !finiteNumber(day["low"]) || !finiteNumber(day["high"]) || day["low"].as<float>()>day["high"].as<float>() ||
       !finiteNumber(day["rain"]) || day["rain"].as<float>()<0 || day["rain"].as<float>()>100 || !validCode(day["code"])) {weatherOk=false;break;}
  }
  const bool airOk=doc["airValid"].is<bool>() && doc["airValid"].as<bool>() && finiteNumber(doc["aqi"]) && doc["aqi"].as<float>()>=0 &&
    finiteNumber(doc["pm25"]) && doc["pm25"].as<float>()>=0 && doc["airTime"].is<const char *>() && validIso(doc["airTime"].as<const char *>(),true) && validFetched(doc["airFetched"]);
  lock();
  if(weatherOk) {
    state.temperature=doc["temperature"];state.feelsLike=doc["feelsLike"];state.humidity=doc["humidity"];state.wind=doc["wind"];state.rain=doc["rain"].isNull()?NAN:doc["rain"].as<float>();state.weatherCode=doc["weatherCode"];
    text(state.weatherTime,doc["weatherTime"] | ""); text(state.sunrise,doc["sunrise"] | ""); text(state.sunset,doc["sunset"] | "");
    state.weatherValid=true;weatherFetched=doc["weatherFetched"].as<int64_t>();state.weatherAgeMinutes=-1;
    for(int i=0;i<3;i++) { auto &day=state.forecast[i]; auto src=doc["forecast"][i];
      text(day.day,src["day"] | ""); day.low=src["low"]; day.high=src["high"]; day.rain=src["rain"]; day.code=src["code"]; }
  }
  if(airOk) {state.aqi=doc["aqi"];state.pm25=doc["pm25"];text(state.airTime,doc["airTime"].as<const char *>());state.airValid=true;airFetched=doc["airFetched"].as<int64_t>();state.airAgeMinutes=-1;}
  unlock();
}
void saveCache() {
  if(!fsReady || (lastCache && millis()-lastCache<3600000)) return;
  UiSnapshot s; app_get_snapshot(s); JsonDocument doc(&jsonAllocator);
  doc["city"]=city; doc["weatherValid"]=s.weatherValid; doc["airValid"]=s.airValid; 
  doc["temperature"]=s.temperature; doc["feelsLike"]=s.feelsLike; doc["humidity"]=s.humidity; doc["wind"]=s.wind; doc["rain"]=s.rain; doc["weatherCode"]=s.weatherCode;
  doc["weatherTime"]=s.weatherTime; doc["sunrise"]=s.sunrise; doc["sunset"]=s.sunset; doc["weatherFetched"]=(int64_t)weatherFetched;
  for(int i=0;i<3;i++) { auto day=doc["forecast"].add<JsonObject>(); day["day"]=s.forecast[i].day; day["low"]=s.forecast[i].low; day["high"]=s.forecast[i].high; day["rain"]=s.forecast[i].rain; day["code"]=s.forecast[i].code; }
  doc["aqi"]=s.aqi; doc["pm25"]=s.pm25; doc["airTime"]=s.airTime; doc["airFetched"]=(int64_t)airFetched;
  File file=LittleFS.open("/cache.tmp","w"); if(!file) return;
  const size_t written=serializeJson(doc,file); file.flush(); file.close();
  if(written) { LittleFS.remove("/cache.json"); LittleFS.rename("/cache.tmp","/cache.json"); lastCache=millis(); }
}
void setLocation(const char *name) {
  if(WiFi.status()!=WL_CONNECTED || time(nullptr)<1735689600) { message("Connect to internet before searching for a city."); return; }
  message("Finding your city..."); String body;
  if(!getHttps("https://geocoding-api.open-meteo.com/v1/search?name="+encoded(name)+"&count=1&language=en&format=json",body)) { message("City search unavailable. Try again later."); return; }
  JsonDocument doc(&jsonAllocator); if(deserializeJson(doc,body) || doc["results"].size()==0) { message("City not found. Try a larger nearby city."); return; }
  auto result=doc["results"][0]; if(!finiteNumber(result["latitude"]) || !finiteNumber(result["longitude"])) return;
  city=result["name"].as<String>(); zone=result["timezone"] | "Europe/Bucharest";
  latitude=result["latitude"]; longitude=result["longitude"];
  prefs.putString("city",city); prefs.putString("zone",zone); prefs.putDouble("lat",latitude); prefs.putDouble("lon",longitude);
  lock(); text(state.city,city.c_str()); state.latitude=latitude; state.longitude=longitude; state.weatherValid=false; state.airValid=false; unlock();
  if(fsReady) LittleFS.remove("/cache.json"); lastCache=0;
  configureClock(); forceRefresh=true; message("Location saved. Updating weather...");
  if(originQuery.isEmpty()) { originLat=latitude; originLon=longitude; originName=city; nextCommute=millis(); }
}
// ---- commute ---------------------------------------------------------------
bool geocode(const String &query,double &lat,double &lon,String &name) {
  String body;
  if(!getHttps("https://nominatim.openstreetmap.org/search?format=jsonv2&limit=1&addressdetails=0&q="+encoded(query),body)) return false;
  JsonDocument doc(&jsonAllocator); if(deserializeJson(doc,body) || !doc.is<JsonArray>() || doc.size()==0) return false;
  JsonObjectConst r=doc[0].as<JsonObjectConst>();
  const double la=atof(r["lat"] | ""), lo=atof(r["lon"] | "");
  if(!isfinite(la) || !isfinite(lo) || fabs(la)>90 || fabs(lo)>180 || (la==0 && lo==0)) return false;
  lat=la; lon=lo; String display=r["display_name"] | query.c_str();
  // Keep the first two address parts; the full display name is too long for the door screen.
  int comma=display.indexOf(','); if(comma>0) { int second=display.indexOf(',',comma+1); display=display.substring(0,second>0?second:comma); }
  name=display.substring(0,47); return true;
}
void publishCommute(const char *error=nullptr) {
  lock(); auto &c=state.commute;
  c.configured=isfinite(destLat) && isfinite(originLat);
  text(c.destination,destName.length()?destName.c_str():destQuery.c_str());
  text(c.origin,originName.length()?originName.c_str():city.c_str());
  c.originApproximate=originQuery.isEmpty();
  if(error) text(c.error,error);
  unlock();
}
void resolveCommute() {
  if(!isfinite(destLat) && destQuery.length()) {
    message("Finding your commute destination...");
    double la,lo; String name;
    if(geocode(destQuery,la,lo,name) || (destQuery=="Centrul Tehnic Titu" && geocode("Titu, Dambovita, Romania",la,lo,name))) {
      destLat=la; destLon=lo; destName=name;
      prefs.putDouble("dlat",destLat); prefs.putDouble("dlon",destLon); prefs.putString("dname",destName);
    } else { publishCommute("Destination not found. Set it from the browser page."); return; }
    delay(1100);  // Nominatim usage policy: at most one request per second
  }
  if(!originQuery.isEmpty() && !isfinite(originLat)) {
    double la,lo; String name;
    if(geocode(originQuery,la,lo,name)) { originLat=la; originLon=lo; originName=name;
      prefs.putDouble("olat",originLat); prefs.putDouble("olon",originLon); prefs.putString("oname",originName); }
    else { publishCommute("Home address not found. Check it in the browser page."); return; }
  }
  if(originQuery.isEmpty()) { originLat=latitude; originLon=longitude; originName=city; }
  publishCommute();
}
bool fetchCommute() {
  resolveCommute();
  if(!isfinite(destLat) || !isfinite(originLat)) return false;
  lock(); state.commute.fetching=true; unlock();
  // Two independent public OSRM servers (FOSSGIS, then the OSRM project demo).
  static const char *const providers[]={"https://routing.openstreetmap.de/routed-car/route/v1/driving/","https://router.project-osrm.org/route/v1/driving/"};
  String body; HttpOutcome outcome; bool ok=false, fetched=false; const char *problem="Route service unavailable. Retrying soon.";
  for(const char *base:providers) {
    char url[240];
    snprintf(url,sizeof(url),"%s%.5f,%.5f;%.5f,%.5f?overview=false&alternatives=false&steps=false",base,originLon,originLat,destLon,destLat);
    outcome=HttpOutcome{}; body="";
    if(getHttps(url,body,&outcome)) { fetched=true; break; }
  }
  if(fetched) {
    JsonDocument doc(&jsonAllocator);
    if(!deserializeJson(doc,body) && strcmp(doc["code"] | "","Ok")==0 && doc["routes"][0]["duration"].is<float>()) {
      const float seconds=doc["routes"][0]["duration"], meters=doc["routes"][0]["distance"] | 0.0f;
      if(isfinite(seconds) && seconds>0 && seconds<86400) {
        lock(); state.commute.valid=true; state.commute.minutes=(int32_t)lroundf(seconds/60.f); state.commute.km=meters/1000.f;
        state.commute.error[0]=0; state.commute.ageMinutes=0; unlock(); commuteFetched=time(nullptr); ok=true;
      }
    } else problem="No driving route found between the saved places.";
  } else if(outcome.error) problem=outcome.error;
  lock(); state.commute.fetching=false; if(!ok) text(state.commute.error,problem); unlock();
  return ok;
}
uint32_t commuteInterval(bool ok) {
  bool haveRoute; lock(); haveRoute=state.commute.valid; unlock();
  if(!ok) return haveRoute ? 6UL*60*60*1000 : 30UL*60*1000;  // a typical-drive route does not go stale
  struct tm t{}; const time_t now=time(nullptr); localtime_r(&now,&t);
  return (t.tm_hour>=5 && t.tm_hour<22) ? 20UL*60*1000 : 2UL*60*60*1000;   // public demo server: poll gently
}
void setCommute(const char *json) {
  JsonDocument doc(&jsonAllocator); if(deserializeJson(doc,json)) return;
  const String dest=doc["destination"] | "", origin=doc["origin"] | "";
  if(dest.length()<2 || dest.length()>120 || origin.length()>120) { message("Enter a destination of 2 to 120 characters."); return; }
  if(dest!=destQuery) { destQuery=dest; destName=""; destLat=destLon=NAN; prefs.putString("dq",destQuery); prefs.remove("dlat"); prefs.remove("dlon"); prefs.remove("dname"); }
  if(origin!=originQuery) { originQuery=origin; originName=""; originLat=originLon=NAN; prefs.putString("oq",originQuery); prefs.remove("olat"); prefs.remove("olon"); prefs.remove("oname"); }
  // The browser page may send a route it already computed (it reaches TLS 1.3-only
  // routing servers that this SDK cannot). Validate and store it as the typical drive.
  const double dla=doc["destLat"] | NAN, dlo=doc["destLon"] | NAN, ola=doc["originLat"] | NAN, olo=doc["originLon"] | NAN;
  const float minutes=doc["minutes"] | NAN, km=doc["km"] | NAN;
  auto validPoint=[](double la,double lo){ return isfinite(la)&&isfinite(lo)&&fabs(la)<=90&&fabs(lo)<=180&&!(la==0&&lo==0); };
  if(validPoint(dla,dlo) && isfinite(minutes) && minutes>0 && minutes<1440 && isfinite(km) && km>0 && km<3000) {
    destLat=dla; destLon=dlo; destName=String(doc["destinationName"] | dest.c_str()).substring(0,47);
    prefs.putDouble("dlat",destLat); prefs.putDouble("dlon",destLon); prefs.putString("dname",destName);
    if(!originQuery.isEmpty() && validPoint(ola,olo)) { originLat=ola; originLon=olo; originName=String(doc["originName"] | origin.c_str()).substring(0,47);
      prefs.putDouble("olat",originLat); prefs.putDouble("olon",originLon); prefs.putString("oname",originName); }
    commuteFetched=time(nullptr);
    prefs.putFloat("rmin",minutes); prefs.putFloat("rkm",km); prefs.putULong64("rat",(uint64_t)commuteFetched);
    lock(); state.commute.valid=true; state.commute.minutes=lroundf(minutes); state.commute.km=km; state.commute.error[0]=0; unlock();
    publishCommute(); nextCommute=millis()+6UL*60*60*1000; message("Commute route saved from the browser."); return;
  }
  lock(); state.commute.valid=false; state.commute.error[0]=0; unlock();
  nextCommute=millis(); message("Commute saved. Finding the route...");
}

void handleCommand(const Command &cmd) {
  switch(cmd.action) {
    case UiAction::ScanWifi: scanNetworks(); break;
    case UiAction::ConnectWifi:
      if(!cmd.first[0] || strlen(cmd.first)>32 || strlen(cmd.second)>63 || (cmd.second[0] && strlen(cmd.second)<8)) { message("Use an SSID up to 32 characters and a valid Wi-Fi password."); break; }
      savedSsid=cmd.first; savedPassword=cmd.second; prefs.putString("ssid",savedSsid); prefs.putString("pass",savedPassword);
      prefs.putBool("explored",true); lock(); state.setupRequired=false; unlock(); beginConnection(); break;
    case UiAction::DisconnectWifi: WiFi.disconnect(false,false); savedSsid=""; message("Disconnected. Your saved network is retained."); break;
    case UiAction::ForgetWifi: WiFi.disconnect(false,true); savedSsid=""; savedPassword=""; prefs.remove("ssid"); prefs.remove("pass"); message("Saved network removed."); break;
    case UiAction::RefreshData: forceRefresh=true; break;
    case UiAction::RefreshCommute: nextCommute=millis(); break;
    case UiAction::SetBrightness: { int value=atoi(cmd.first); value=constrain(value,10,100); prefs.putUChar("bright",value); lock(); state.brightness=value; unlock(); break; }
    case UiAction::SetAlwaysOn: prefs.putBool("alwaysOn",cmd.first[0]=='1'); break;
    case UiAction::SetNightDim: prefs.putBool("nightDim",cmd.first[0]=='1'); break;
    case UiAction::SetLocation: if(strlen(cmd.first)>=2) setLocation(cmd.first); break;
    case UiAction::SetCommute: setCommute(cmd.second); break;
    case UiAction::ExploreOffline: prefs.putBool("explored",true); lock(); state.setupRequired=false; unlock(); message("Offline tools are ready. Connect Wi-Fi in Settings."); break;
    case UiAction::Reboot: message("Restarting..."); hub_persist_if_dirty(); delay(atoi(cmd.first)>0?atoi(cmd.first):1500); ESP.restart(); break;
  }
}
void networkWorker(void *) {
  // Keeps the AURA settings namespace so Wi-Fi, city and display choices survive the switch.
  if(!prefs.begin("aura",false)) { message("Settings storage unavailable. Restart the device."); vTaskDelete(nullptr); return; }
  savedSsid=prefs.getString("ssid",""); savedPassword=prefs.getString("pass","");
  city=prefs.getString("city","Bucharest"); zone=prefs.getString("zone","Europe/Bucharest");
  latitude=prefs.getDouble("lat",44.4268); longitude=prefs.getDouble("lon",26.1025);
  destQuery=prefs.getString("dq","Centrul Tehnic Titu"); destName=prefs.getString("dname","");
  destLat=prefs.isKey("dlat")?prefs.getDouble("dlat",NAN):NAN; destLon=prefs.isKey("dlon")?prefs.getDouble("dlon",NAN):NAN;
  originQuery=prefs.getString("oq",""); originName=prefs.getString("oname","");
  originLat=prefs.isKey("olat")?prefs.getDouble("olat",NAN):NAN; originLon=prefs.isKey("olon")?prefs.getDouble("olon",NAN):NAN;
  lock(); text(state.city,city.c_str()); state.latitude=latitude; state.longitude=longitude;
  state.brightness=constrain(prefs.getUChar("bright",80),10,100); state.setupRequired=savedSsid.isEmpty() && !prefs.getBool("explored",false);
  state.alwaysOnDisplay=prefs.getBool("alwaysOn",false); state.nightDim=prefs.getBool("nightDim",true); unlock();
  if(prefs.isKey("rmin") && isfinite(destLat)) {
    lock(); state.commute.valid=true; state.commute.minutes=lroundf(prefs.getFloat("rmin",0)); state.commute.km=prefs.getFloat("rkm",0); unlock();
    commuteFetched=(time_t)prefs.getULong64("rat",0); nextCommute=millis()+6UL*60*60*1000;
  }
  publishCommute();
  fsReady=LittleFS.begin(true,"/littlefs",10,"storage"); loadCache();
  if(fsReady) { hub_init("/hub.json"); netwatch_start("/net.json"); }
  WiFi.persistent(false);
  // Core 3.1.1 iterates an unlocked callback vector. Register before mode()
  // starts event delivery so startup cannot invalidate the dispatch iterator.
  WiFi.onEvent([](WiFiEvent_t,WiFiEventInfo_t info){ lastDisconnectReason=info.wifi_sta_disconnected.reason; },ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.mode(WIFI_STA); WiFi.setAutoReconnect(false); WiFi.setHostname("hearth-home");
  configureClock(); if(!savedSsid.isEmpty()) beginConnection(); initialized=true;
  for(;;) {
    Command cmd; if(xQueueReceive(commands,&cmd,pdMS_TO_TICKS(100))==pdTRUE) handleCommand(cmd);
    hub_persist_if_dirty();
    syncConnectionState(); const uint32_t now=millis();
    if(WiFi.status()!=WL_CONNECTED) {
      if(!savedSsid.isEmpty() && (int32_t)(now-nextRetry)>=0) {
        message(lastDisconnectReason==202 || lastDisconnectReason==204 ? "Router rejected the connection. Check Wi-Fi credentials." : "Router unavailable. Retrying automatically...");
        WiFi.reconnect(); nextRetry=now+30000;
      }
      continue;
    }
    if(!webStarted && (int32_t)(now-nextWebRetry)>=0) { web_service_start(); webStarted=web_service_running(); nextWebRetry=millis()+60000; }
    if(time(nullptr)<1735689600) { message("Router connected. Synchronizing time for secure data..."); continue; }
    if(forceRefresh) { nextWeather=nextAir=nextCommute=now; forceRefresh=false; }
    bool attempted=false, ok=false;
    lock(); state.fetching=true; unlock();
    if((int32_t)(now-nextWeather)>=0) { attempted=true; bool result=fetchWeather(); ok|=result; nextWeather=millis()+(result?WEATHER_INTERVAL:60000); }
    if((int32_t)(now-nextAir)>=0) { attempted=true; bool result=fetchAir(); ok|=result; nextAir=millis()+(result?AIR_INTERVAL:120000); }
    if((int32_t)(now-nextCommute)>=0) { attempted=true; bool result=fetchCommute(); ok|=result; nextCommute=millis()+commuteInterval(result); }
    lock(); state.fetching=false; unlock();
    if(attempted) { message(ok ? "Up to date. Each card shows its own data age." : "Data service unavailable. Saved values are retained."); if(ok) saveCache(); }
    web_service_poll();
  }
}
} // namespace

void tls_client_lock() { if(tlsMutex) xSemaphoreTake(tlsMutex,portMAX_DELAY); }
void tls_client_unlock() { if(tlsMutex) xSemaphoreGive(tlsMutex); }
void app_dispatch(UiAction action,const char *first,const char *second) {
  if(!commands) return; Command cmd{}; cmd.action=action;
  strlcpy(cmd.first,first?first:"",sizeof(cmd.first)); strlcpy(cmd.second,second?second:"",sizeof(cmd.second));
  if(xQueueSend(commands,&cmd,0)!=pdTRUE) { message("One moment. A previous action is still being processed."); return; }
  // Display preferences take effect immediately; the worker persists them.
  if(action==UiAction::SetAlwaysOn) { lock(); state.alwaysOnDisplay=cmd.first[0]=='1'; unlock(); }
  if(action==UiAction::SetNightDim) { lock(); state.nightDim=cmd.first[0]=='1'; unlock(); }
}
bool app_get_snapshot(UiSnapshot &out) { if(!stateMutex) return false; lock(); out=state; unlock(); return true; }
bool app_get_commute_config(char *out,unsigned capacity) {
  if(!stateMutex || !out || !capacity) return false;
  JsonDocument doc; lock();
  doc["destination"]=destQuery; doc["destinationName"]=destName; doc["origin"]=originQuery; doc["originName"]=state.commute.origin;
  if(isfinite(destLat)) { doc["destinationLat"]=destLat; doc["destinationLon"]=destLon; }
  unlock();
  return serializeJson(doc,out,capacity)>0;
}
bool app_service_init() {
  stateMutex=xSemaphoreCreateMutex(); commands=xQueueCreate(8,sizeof(Command)); tlsMutex=xSemaphoreCreateMutex();
  if(!stateMutex || !commands || !tlsMutex) return false;
  text(state.city,"Bucharest"); text(state.timezone,"Europe/Bucharest"); text(state.firmware,"Hearth Home " HEARTH_VERSION);
  text(state.clock,"--:--"); text(state.date,"Welcome home."); text(state.connection,"Offline"); text(state.message,"Connect your router to bring Hearth online.");
  state.setupRequired=true; state.brightness=80; state.nightDim=true; state.latitude=latitude; state.longitude=longitude; state.psramBytes=esp_psram_get_size();
  state.rain=state.rainNext6h=NAN; state.today=-1; state.hour=-1; state.commute.ageMinutes=-1;
  snprintf(state.adminCode,sizeof(state.adminCode),"%06lu",(unsigned long)(100000+esp_random()%900000));
  snprintf(state.resetReason,sizeof(state.resetReason),"Reset %d",(int)esp_reset_reason());
  const auto result=xTaskCreatePinnedToCore(networkWorker,"hearth-app",16384,nullptr,1,&networkTask,0);
  if(result!=pdPASS) { message("Network service could not start."); }
  return result==pdPASS;
}
void app_service_tick() {
  const time_t now=time(nullptr); struct tm t{};
  int32_t today=-1; int hour=-1;
  lock(); state.uptimeSeconds=millis()/1000; state.freeHeap=ESP.getFreeHeap(); state.minimumHeap=ESP.getMinFreeHeap();
  if(now>1735689600 && localtime_r(&now,&t)) {
    strftime(state.clock,sizeof(state.clock),"%H:%M",&t); strftime(state.date,sizeof(state.date),"%A, %d %B",&t); state.timeSynced=true;
    today=hub_days_from_civil(t.tm_year+1900,t.tm_mon+1,t.tm_mday); hour=t.tm_hour;
    state.today=today; state.hour=t.tm_hour; state.minute=t.tm_min;
  }
  state.weatherAgeMinutes=state.weatherValid && now>1735689600 && weatherFetched>0 ? std::max<int32_t>(0,(now-weatherFetched)/60) : -1;
  state.airAgeMinutes=state.airValid && now>1735689600 && airFetched>0 ? std::max<int32_t>(0,(now-airFetched)/60) : -1;
  if(state.wifiConnected && netwatch_online()) state.internetAvailable=true;
  state.commute.ageMinutes=state.commute.valid && now>1735689600 && commuteFetched>0 ? std::max<int32_t>(0,(now-commuteFetched)/60) : -1;
  unlock();
  hub_set_today(today,hour);
}
bool app_startup_healthy() { return initialized && networkTask && fsReady && esp_psram_get_size()>=0x800000 && ESP.getFreeHeap()>24000; }
