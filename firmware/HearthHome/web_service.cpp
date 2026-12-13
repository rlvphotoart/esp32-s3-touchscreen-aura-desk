#include "web_service.h"
#include "app_model.h"
#include "hub.h"
#include "netwatch.h"
#include <esp_heap_caps.h>
#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_https_server.h>
#include <esp_ota_ops.h>
#include <esp_app_desc.h>
#include <esp_app_format.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <nvs.h>
#include <mbedtls/pk.h>
#include <mbedtls/ecp.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/oid.h>
#include <cstring>
#include <cmath>

extern bool app_get_snapshot(UiSnapshot &snapshot);

namespace {
httpd_handle_t server = nullptr;
char certPem[2048], keyPem[512];
struct Session { char token[65], csrf[65]; uint64_t created, used; };
Session sessions[3] = {};
// Paired browsers survive a software restart (an update or Restart), never a
// power loss: RTC no-init memory keeps its contents only across resets.
struct SessionVault { uint32_t magic; Session saved[3]; uint32_t sum; };
RTC_NOINIT_ATTR SessionVault vault;
uint32_t vaultSum(const SessionVault &v) { uint32_t h=2166136261u; const uint8_t *p=reinterpret_cast<const uint8_t*>(v.saved); for(size_t i=0;i<sizeof(v.saved);++i) { h^=p[i]; h*=16777619u; } return h^v.magic; }
void vaultStore() { vault.magic=0x48454152u; memcpy(vault.saved,sessions,sizeof(sessions)); vault.sum=vaultSum(vault); }
uint64_t pairWindow = 0, pairBlockedUntil = 0;
unsigned pairFailures = 0;
constexpr size_t MAX_OTA = 5 * 1024 * 1024;
constexpr uint64_t IDLE_MS = 30 * 60 * 1000;
constexpr uint64_t LIFE_MS = 8 * 60 * 60 * 1000;
uint64_t nowMs() { return uint64_t(esp_timer_get_time()) / 1000; }

void randomHex(char *out, size_t bytes) {
  uint8_t raw[32]; esp_fill_random(raw, bytes);
  constexpr char hex[] = "0123456789abcdef";
  for (size_t i=0; i<bytes; ++i) { out[i*2]=hex[raw[i]>>4]; out[i*2+1]=hex[raw[i]&15]; }
  out[bytes*2]=0; memset(raw, 0, sizeof(raw));
}
bool equalSecret(const char *a, const char *b) {
  size_t al=strlen(a), bl=strlen(b); if (al != bl) return false;
  unsigned difference=0; for (size_t i=0;i<al;++i) difference |= unsigned(a[i]^b[i]);
  return difference == 0;
}
String header(httpd_req_t *r, const char *name, size_t maximum=512) {
  size_t n=httpd_req_get_hdr_value_len(r,name);
  if (!n || n>maximum) return String();
  char *buffer=new(std::nothrow) char[n+1]; if(!buffer) return String();
  String value;
  if(httpd_req_get_hdr_value_str(r,name,buffer,n+1)==ESP_OK) value=buffer;
  delete[] buffer; return value;
}
void privacyHeaders(httpd_req_t *r) {
  httpd_resp_set_hdr(r,"Cache-Control","no-store");
  httpd_resp_set_hdr(r,"X-Content-Type-Options","nosniff");
  httpd_resp_set_hdr(r,"Referrer-Policy","no-referrer");
  httpd_resp_set_hdr(r,"X-Frame-Options","DENY");
  httpd_resp_set_hdr(r,"Connection","close");
}
esp_err_t finishResponse(httpd_req_t *r,esp_err_t sent) {
  if(sent!=ESP_OK) return sent;
  // The pinned TLS allocator uses internal RAM. Release completed browser
  // connections so their buffers are available for verified API requests.
  return httpd_sess_trigger_close(r->handle,httpd_req_to_sockfd(r))==ESP_OK ? ESP_OK : ESP_FAIL;
}
esp_err_t jsonReply(httpd_req_t *r, const char *status, JsonDocument &doc) {
  String body; serializeJson(doc,body); privacyHeaders(r);
  httpd_resp_set_status(r,status); httpd_resp_set_type(r,"application/json");
  return finishResponse(r,httpd_resp_send(r,body.c_str(),body.length()));
}
esp_err_t error(httpd_req_t *r, const char *status, const char *message) {
  JsonDocument doc; doc["error"]=message; return jsonReply(r,status,doc);
}
bool trustedHost(httpd_req_t *r) {
  String host=header(r,"Host",80); host.toLowerCase();
  if(host.endsWith(":443")) host.remove(host.length()-4);
  UiSnapshot s{}; if(!app_get_snapshot(s)) return false;
  return host==s.ip || host=="aura-desk.local" || host=="hearth-home.local";
}
bool sameOrigin(httpd_req_t *r) {
  if(!trustedHost(r)) return false;
  String origin=header(r,"Origin",100), host=header(r,"Host",80);
  return origin==String("https://")+host;
}
Session *authenticate(httpd_req_t *r, bool mutation) {
  if(!trustedHost(r)) { error(r,"403 Forbidden","Use this device's local address."); return nullptr; }
  String cookies=header(r,"Cookie",1024), token;
  int start=0;
  while(start<int(cookies.length())) {
    int end=cookies.indexOf(';',start); if(end<0) end=cookies.length();
    String part=cookies.substring(start,end); part.trim();
    static const char PREFIX[]="hearth_session=";
    if(part.startsWith(PREFIX)) {token=part.substring(sizeof(PREFIX)-1); break;}
    start=end+1;
  }
  uint64_t now=nowMs();
  for(auto &s:sessions) {
    if(s.token[0] && (now-s.used>IDLE_MS || now-s.created>LIFE_MS)) memset(&s,0,sizeof(s));
  vaultStore();  // expired sessions must not come back after a restart
    if(s.token[0] && equalSecret(s.token,token.c_str())) {
      if(mutation && (!sameOrigin(r) || !equalSecret(s.csrf,header(r,"X-Hearth-CSRF",80).c_str()))) {
        error(r,"403 Forbidden","Refresh this page before trying again."); return nullptr;
      }
      s.used=now; return &s;
    }
  }
  error(r,"401 Unauthorized","Pair with the code shown on the device."); return nullptr;
}
bool readJson(httpd_req_t *r, JsonDocument &doc, size_t maximum=1024) {
  if(r->content_len<=0 || size_t(r->content_len)>maximum || !header(r,"Content-Type",80).startsWith("application/json")) {
    error(r,"400 Bad Request","Send a small JSON request."); return false;
  }
  String body; if(!body.reserve(r->content_len+1)) { error(r,"503 Service Unavailable","Please try again."); return false; }
  char block[256]; int remaining=r->content_len;
  while(remaining>0) {
    int n=httpd_req_recv(r,block,remaining>int(sizeof(block))?sizeof(block):remaining);
    if(n<=0) { error(r,"408 Request Timeout","The request was interrupted."); return false; }
    body.concat(block,n); remaining-=n;
  }
  DeserializationError result=deserializeJson(doc,body);
  // Erase credentials from the temporary request string after parsing.
  for(size_t i=0;i<body.length();++i) body.setCharAt(i,'\0');
  if(result) { error(r,"400 Bad Request","The request is not valid JSON."); return false; }
  return true;
}
#include "web_page.h"

struct PsramAlloc : ArduinoJson::Allocator {
  void *allocate(size_t n) override { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
  void deallocate(void *p) override { heap_caps_free(p); }
  void *reallocate(void *p, size_t n) override { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
} psram;

esp_err_t rootHandler(httpd_req_t *r) {
  if(!trustedHost(r)) return error(r,"403 Forbidden","Use the address shown on the display.");
  privacyHeaders(r); httpd_resp_set_type(r,"text/html; charset=utf-8");
  httpd_resp_set_hdr(r,"Content-Security-Policy","default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self' https://nominatim.openstreetmap.org https://routing.openstreetmap.de https://router.project-osrm.org; img-src 'self' data:; form-action 'self'; base-uri 'none'; frame-ancestors 'none'");
  return finishResponse(r,httpd_resp_send(r,HEARTH_HTML,sizeof(HEARTH_HTML)-1));
}
// Copies the household export into doc[key]. Assigning through the member proxy
// creates the key; a detached JsonVariant would silently drop the data.
void hubInto(JsonDocument &doc,const char *key) {
  const size_t capacity=24576; char *buffer=static_cast<char*>(heap_caps_malloc(capacity,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
  if(!buffer) return;
  if(hub_export_json(buffer,capacity)) { JsonDocument parsed(&psram); if(!deserializeJson(parsed,buffer)) { if(key) doc[key]=parsed; else doc.set(parsed); } }
  heap_caps_free(buffer);
}
void netInto(JsonDocument &d) {
  NetSnapshot *n=static_cast<NetSnapshot*>(heap_caps_malloc(sizeof(NetSnapshot),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
  if(!n) return; if(!netwatch_get(*n)) { heap_caps_free(n); return; }
  d["monitoring"]=n->monitoring; d["online"]=n->online; d["latencyMs"]=n->latencyMs; d["lastCheck"]=n->lastCheck;
  if(!isnan(n->uptime24)) d["uptime24"]=n->uptime24; else d["uptime24"]=nullptr;
  if(!isnan(n->uptime7d)) d["uptime7d"]=n->uptime7d; else d["uptime7d"]=nullptr;
  d["outages24"]=n->outages24; d["downSeconds24"]=n->downSeconds24;
  JsonArray h=d["hourly"].to<JsonArray>(); for(int i=0;i<24;i++) h.add(n->hourly[i]);
  JsonArray o=d["outages"].to<JsonArray>();
  for(int i=0;i<n->outageCount;i++) { JsonObject x=o.add<JsonObject>(); x["start"]=n->outages[i].start; x["seconds"]=n->outages[i].seconds; x["ongoing"]=n->outages[i].ongoing; x["cause"]=n->outages[i].cause; }
  if(!isnan(n->speedMbps)) d["speedMbps"]=n->speedMbps; else d["speedMbps"]=nullptr;
  d["speedAt"]=n->speedAt; d["speedRunning"]=n->speedRunning; d["speedNote"]=n->speedNote;
  d["scanAt"]=n->scanAt; d["scanning"]=n->scanning; d["onlineCount"]=n->onlineCount; d["newCount"]=n->newCount;
  d["guestSsid"]=n->guestSsid; d["guestPass"]=n->guestPass;
  JsonArray devs=d["devices"].to<JsonArray>();
  for(int i=0;i<n->deviceCount;i++) {
    const auto &x=n->devices[i]; JsonObject v=devs.add<JsonObject>(); char mac[18],ip[16];
    netwatch_format_mac(x.mac,mac,sizeof mac); netwatch_format_ip(x.ip,ip,sizeof ip);
    v["mac"]=mac; v["ip"]=ip; v["name"]=x.name; v["firstSeen"]=x.firstSeen; v["lastSeen"]=x.lastSeen;
    v["known"]=x.known; v["online"]=x.online; v["self"]=x.self; v["gateway"]=x.gateway;
  }
  heap_caps_free(n);
}
esp_err_t statusHandler(httpd_req_t *r) {
  Session *session=authenticate(r,false); if(!session) return ESP_OK;
  UiSnapshot s{}; if(!app_get_snapshot(s)) return error(r,"503 Service Unavailable","The display is starting.");
  JsonDocument d(&psram);
  d["csrf"]=session->csrf; d["clock"]=s.clock; d["date"]=s.date; d["city"]=s.city; d["timezone"]=s.timezone;
  d["ssid"]=s.ssid; d["ip"]=s.ip; d["firmware"]=s.firmware; d["resetReason"]=s.resetReason;
  d["wifiConnected"]=s.wifiConnected; d["internetAvailable"]=s.internetAvailable; d["timeSynced"]=s.timeSynced;
  d["weatherValid"]=s.weatherValid; d["temperature"]=s.temperature; d["feelsLike"]=s.feelsLike; d["weatherCode"]=s.weatherCode;
  if(!isnan(s.rainNext6h)) d["rainNext6h"]=s.rainNext6h; else d["rainNext6h"]=nullptr;
  d["airValid"]=s.airValid; d["aqi"]=s.aqi;
  d["uptimeSeconds"]=s.uptimeSeconds; d["freeHeap"]=s.freeHeap; d["minimumHeap"]=s.minimumHeap; d["rssi"]=s.rssi;
  d["latitude"]=s.latitude; d["longitude"]=s.longitude; d["brightness"]=s.brightness; d["alwaysOnDisplay"]=s.alwaysOnDisplay; d["nightDim"]=s.nightDim;
  JsonObject c=d["commute"].to<JsonObject>();
  c["valid"]=s.commute.valid; c["minutes"]=s.commute.minutes; c["km"]=s.commute.km; c["ageMinutes"]=s.commute.ageMinutes;
  c["destination"]=s.commute.destination; c["origin"]=s.commute.origin; c["originApproximate"]=s.commute.originApproximate; c["error"]=s.commute.error;
  char config[400]={}; JsonDocument cc(&psram);
  if(app_get_commute_config(config,sizeof config) && !deserializeJson(cc,config)) d["commuteConfig"]=cc.as<JsonObject>(); else d["commuteConfig"].to<JsonObject>();
  hubInto(d,"hub");
  return jsonReply(r,"200 OK",d);
}
esp_err_t hubGetHandler(httpd_req_t *r) {
  if(!authenticate(r,false)) return ESP_OK;
  JsonDocument d(&psram); hubInto(d,nullptr); d["product"]="Hearth Home"; return jsonReply(r,"200 OK",d);
}
bool safeText(const char *value,size_t maximum) {
  if(!value || strlen(value)>maximum) return false;
  for(const unsigned char *p=reinterpret_cast<const unsigned char*>(value);*p;++p) if(*p<32) return false;
  return true;
}
esp_err_t hubPostHandler(httpd_req_t *r) {
  if(!authenticate(r,true)) return ESP_OK;
  JsonDocument q(&psram); if(!readJson(r,q,2048)) return ESP_OK;
  const char *op=q["op"] | ""; const int kind=q["kind"] | -1; const int id=q["id"] | -1;
  bool ok=false; char problem[96]="That change could not be applied.";
  if(!strcmp(op,"listAdd")) { const char *t=q["text"] | ""; ok=(kind==0||kind==1) && safeText(t,200) && *t && hub_list_add(ListKind(kind),t); if(!ok) snprintf(problem,sizeof problem,"Enter some text. Lists hold up to %d items.",HUB_LIST_MAX); }
  else if(!strcmp(op,"listToggle")) ok=(kind==0||kind==1) && id>0 && hub_list_toggle(ListKind(kind),id);
  else if(!strcmp(op,"listRemove")) ok=(kind==0||kind==1) && id>0 && hub_list_remove(ListKind(kind),id);
  else if(!strcmp(op,"listClear")) { ok=kind==0||kind==1; if(ok) hub_list_clear_done(ListKind(kind)); }
  else if(!strcmp(op,"dueDone")) { ok=id>0 && hub_due_done(id); if(!ok) snprintf(problem,sizeof problem,"This item cannot be completed yet. Check the display clock."); }
  else if(!strcmp(op,"dueUndo")) ok=id>0 && hub_due_undo(id);
  else if(!strcmp(op,"dueRemove")) ok=id>0 && hub_due_remove(id);
  else if(!strcmp(op,"checksSet")) {
    JsonArrayConst items=q["items"].as<JsonArrayConst>(); const char *list[HUB_CHECK_MAX]; uint8_t n=0; ok=!items.isNull() && items.size()<=HUB_CHECK_MAX;
    for(JsonVariantConst v:items) { if(!v.is<const char*>() || !safeText(v.as<const char*>(),60)) { ok=false; break; } list[n++]=v.as<const char*>(); }
    if(ok) ok=hub_check_set(list,n); else snprintf(problem,sizeof problem,"Use up to %d short checklist items.",HUB_CHECK_MAX);
  }
  else if(!strcmp(op,"dueSave")) {
    JsonObjectConst it=q["item"].as<JsonObjectConst>(); DueItem d{};
    const char *k=it["kind"] | "reminder", *rep=it["repeat"] | "once", *title=it["title"] | "";
    if(!safeText(title,100)) { snprintf(problem,sizeof problem,"The title contains unsupported characters."); }
    else {
      d.id=it["id"] | 0; d.kind=!strcmp(k,"bill")?DueKind::Bill:!strcmp(k,"bin")?DueKind::Bin:DueKind::Reminder;
      d.repeat=!strcmp(rep,"days")?Repeat::EveryDays:!strcmp(rep,"monthly")?Repeat::Monthly:!strcmp(rep,"weekly")?Repeat::Weekly:Repeat::Once;
      strlcpy(d.title,title,sizeof d.title); d.amount=it["amount"].is<float>()?it["amount"].as<float>():NAN;
      d.interval=constrain(it["interval"] | 1,0,1000); d.monthDay=constrain(it["monthDay"] | 1,0,40); d.weekday=constrain(it["weekday"] | 0,0,9);
      d.anchor=it["anchor"] | 0; d.lastDone=-1;
      ok=hub_due_upsert(d,problem,sizeof problem);
    }
  }
  if(!ok) return error(r,"400 Bad Request",problem);
  JsonDocument d(&psram); hubInto(d,"hub"); return jsonReply(r,"200 OK",d);
}
esp_err_t netGetHandler(httpd_req_t *r) {
  if(!authenticate(r,false)) return ESP_OK;
  JsonDocument d(&psram); netInto(d); return jsonReply(r,"200 OK",d);
}
esp_err_t netPostHandler(httpd_req_t *r) {
  if(!authenticate(r,true)) return ESP_OK;
  JsonDocument q(&psram); if(!readJson(r,q,512)) return ESP_OK;
  const char *op=q["op"] | ""; bool ok=false; const char *problem="That change could not be applied.";
  if(!strcmp(op,"name")) { const char *n=q["name"] | ""; ok=safeText(n,60) && netwatch_name_device(q["mac"] | "",n); }
  else if(!strcmp(op,"forget")) ok=netwatch_forget_device(q["mac"] | "");
  else if(!strcmp(op,"ackAll")) { netwatch_ack_all(); ok=true; }
  else if(!strcmp(op,"speed")) { netwatch_request_speedtest(); ok=true; }
  else if(!strcmp(op,"scan")) { netwatch_request_scan(); ok=true; }
  else if(!strcmp(op,"guest")) {
    const char *s=q["ssid"] | "", *p=q["password"] | "";
    ok=safeText(s,32) && safeText(p,63) && netwatch_set_guest(s,p);
    if(!ok) problem="Use a network name up to 32 bytes and a password of 8 to 63 characters, or no password.";
  }
  if(!ok) return error(r,"400 Bad Request",problem);
  JsonDocument reply(&psram); JsonDocument inner(&psram); netInto(inner); reply["net"]=inner.as<JsonObject>();
  return jsonReply(r,"200 OK",reply);
}
esp_err_t settingsHandler(httpd_req_t *r) {
  if(!authenticate(r,true)) return ESP_OK;
  JsonDocument q; if(!readJson(r,q)) return ESP_OK;
  if(!q.is<JsonObject>()) return error(r,"400 Bad Request","Send an object with the settings to change.");
  JsonVariant cityValue=q["city"], brightnessValue=q["brightness"], alwaysOn=q["alwaysOnDisplay"], night=q["nightDim"];
  const char *city=cityValue | ""; int brightness=brightnessValue | -1;
  if(!cityValue.isUnbound() && (!cityValue.is<const char*>() || !*city || !safeText(city,47))) return error(r,"400 Bad Request","Enter a city up to 47 bytes.");
  if(!brightnessValue.isUnbound() && (!brightnessValue.is<int>() || brightness<10 || brightness>100)) return error(r,"400 Bad Request","Choose a brightness from 10 to 100.");
  if((!alwaysOn.isUnbound() && !alwaysOn.is<bool>()) || (!night.isUnbound() && !night.is<bool>())) return error(r,"400 Bad Request","Display switches must be true or false.");
  UiSnapshot s{}; app_get_snapshot(s);
  if(!brightnessValue.isUnbound()) { char v[4]; snprintf(v,sizeof v,"%d",brightness); app_dispatch(UiAction::SetBrightness,v,""); }
  if(!cityValue.isUnbound() && strcmp(city,s.city)!=0) app_dispatch(UiAction::SetLocation,city,"");
  if(!alwaysOn.isUnbound()) app_dispatch(UiAction::SetAlwaysOn,alwaysOn.as<bool>()?"1":"0","");
  if(!night.isUnbound()) app_dispatch(UiAction::SetNightDim,night.as<bool>()?"1":"0","");
  JsonDocument reply; reply["accepted"]=true; return jsonReply(r,"202 Accepted",reply);
}
esp_err_t commuteHandler(httpd_req_t *r) {
  if(!authenticate(r,true)) return ESP_OK;
  JsonDocument q; if(!readJson(r,q,512)) return ESP_OK;
  if(q["refresh"] | false) { app_dispatch(UiAction::RefreshCommute); JsonDocument reply; reply["accepted"]=true; return jsonReply(r,"202 Accepted",reply); }
  const char *dest=q["destination"] | "", *origin=q["origin"] | "";
  if(!safeText(dest,120) || strlen(dest)<2 || !safeText(origin,120)) return error(r,"400 Bad Request","Enter a destination of 2 to 120 characters.");
  JsonDocument c; c["destination"]=dest; c["origin"]=origin;
  // Optional route computed by the browser page.
  for(const char *k:{"destLat","destLon","originLat","originLon","minutes","km"}) if(q[k].is<double>()) c[k]=q[k].as<double>();
  for(const char *k:{"destinationName","originName"}) { const char *v=q[k] | ""; if(*v && safeText(v,47)) c[k]=v; }
  char out[500]; if(!serializeJson(c,out,sizeof out) || measureJson(c)>=sizeof out) return error(r,"400 Bad Request","Commute details are too long.");
  app_dispatch(UiAction::SetCommute,"",out);
  JsonDocument reply; reply["accepted"]=true; return jsonReply(r,"202 Accepted",reply);
}

esp_err_t pairHandler(httpd_req_t *r) {
  if(!sameOrigin(r)) return error(r,"403 Forbidden","Pair from this device's browser page.");
  uint64_t now=nowMs();
  if(now<pairBlockedUntil) return error(r,"429 Too Many Requests","Wait one minute before trying again.");
  if(now-pairWindow>60000) {pairWindow=now;pairFailures=0;}
  JsonDocument request; if(!readJson(r,request,256)) return ESP_OK;
  UiSnapshot snapshot{}; if(!app_get_snapshot(snapshot)) return error(r,"503 Service Unavailable","Device is starting.");
  const char *code=request["code"] | "";
  if(strlen(code)!=6 || !equalSecret(code,snapshot.adminCode)) {
    if(++pairFailures>=5) pairBlockedUntil=now+60000;
    return error(r,"401 Unauthorized","The code does not match. Check Settings → Browser on the display.");
  }
  pairFailures=0;
  Session *selected=&sessions[0];
  for(auto &s:sessions) if(!s.token[0] || now-s.used>IDLE_MS || now-s.created>LIFE_MS) {selected=&s;break;} else if(s.used<selected->used) selected=&s;
  randomHex(selected->token,32); randomHex(selected->csrf,32); selected->created=selected->used=now; vaultStore();
  char cookie[160]; snprintf(cookie,sizeof(cookie),"hearth_session=%s; Path=/; HttpOnly; Secure; SameSite=Strict; Max-Age=28800",selected->token);
  httpd_resp_set_hdr(r,"Set-Cookie",cookie);
  JsonDocument reply; reply["csrf"]=selected->csrf; reply["paired"]=true;
  return jsonReply(r,"200 OK",reply);
}

esp_err_t wifiHandler(httpd_req_t *r) {
  if(!authenticate(r,true)) return ESP_OK;
  JsonDocument request; if(!readJson(r,request,512)) return ESP_OK;
  const char *ssid=request["ssid"] | "", *password=request["password"] | "";
  size_t passwordLen=strlen(password);
  if(!*ssid || strlen(ssid)>32 || passwordLen>63 || (passwordLen>0 && passwordLen<8)) return error(r,"400 Bad Request","Use a network name up to 32 bytes and a password of 8 to 63 characters, or none for an open network.");
  app_dispatch(UiAction::ConnectWifi,ssid,password);
  request.clear(); JsonDocument reply; reply["accepted"]=true;
  return jsonReply(r,"202 Accepted",reply);
}

esp_err_t otaHandler(httpd_req_t *r) {
  if(!authenticate(r,true)) return ESP_OK;
  const esp_partition_t *partition=esp_ota_get_next_update_partition(nullptr);
  if(!partition) return error(r,"409 Conflict","No inactive update slot is available.");
  if(r->content_len<1024 || size_t(r->content_len)>MAX_OTA || size_t(r->content_len)>partition->size || header(r,"Content-Type",80)!="application/octet-stream")
    return error(r,"413 Payload Too Large","Upload an application .bin between 1 KB and 5 MB.");
  esp_ota_handle_t ota=0; esp_err_t result=esp_ota_begin(partition,r->content_len,&ota);
  if(result!=ESP_OK) return error(r,"503 Service Unavailable","Unable to prepare the inactive update slot.");
  uint8_t buffer[4096]; size_t remaining=r->content_len;
  constexpr size_t PREFIX_SIZE=sizeof(esp_image_header_t)+sizeof(esp_image_segment_header_t)+sizeof(uint32_t);
  uint8_t prefix[PREFIX_SIZE]; size_t prefixLength=0; bool imageChecked=false;
  while(remaining) {
    int received=httpd_req_recv(r,reinterpret_cast<char*>(buffer),remaining>sizeof(buffer)?sizeof(buffer):remaining);
    if(received<=0) {esp_ota_abort(ota); return error(r,"408 Request Timeout","Upload interrupted. Current firmware remains active.");}
    if(prefixLength<PREFIX_SIZE) {
      size_t take=PREFIX_SIZE-prefixLength; if(take>size_t(received)) take=received;
      memcpy(prefix+prefixLength,buffer,take);prefixLength+=take;
    }
    if(!imageChecked && prefixLength==PREFIX_SIZE) {
      esp_image_header_t image{};memcpy(&image,prefix,sizeof(image));
      uint32_t applicationMagic=0;memcpy(&applicationMagic,prefix+sizeof(esp_image_header_t)+sizeof(esp_image_segment_header_t),sizeof(applicationMagic));
      if(image.magic!=ESP_IMAGE_HEADER_MAGIC || image.chip_id!=ESP_CHIP_ID_ESP32S3 || applicationMagic!=ESP_APP_DESC_MAGIC_WORD) {
        esp_ota_abort(ota);return error(r,"400 Bad Request","Choose an ESP32-S3 application image, not a bootloader or full-flash backup.");
      }
      imageChecked=true;
    }
    result=esp_ota_write(ota,buffer,received);
    if(result!=ESP_OK) {esp_ota_abort(ota); return error(r,"400 Bad Request","Image rejected. Current firmware remains active.");}
    remaining-=received;
  }
  result=esp_ota_end(ota);
  if(result!=ESP_OK) return error(r,"400 Bad Request","Image verification failed. Current firmware remains active.");
  if(esp_ota_set_boot_partition(partition)!=ESP_OK) return error(r,"500 Internal Server Error","Unable to activate the verified update.");
  JsonDocument reply; reply["verified"]=true; reply["restarting"]=true;
  esp_err_t sent=jsonReply(r,"200 OK",reply);
  // The queued reboot action gives the response two seconds to leave the socket.
  app_dispatch(UiAction::Reboot,"2000",""); return sent;
}

int hardwareRng(void *, unsigned char *out, size_t len) {esp_fill_random(out,len);return 0;}
bool certificate() {
  nvs_handle_t nvs; if(nvs_open("aura_tls",NVS_READWRITE,&nvs)!=ESP_OK) return false;
  size_t certLength=sizeof(certPem), keyLength=sizeof(keyPem);
  if(nvs_get_str(nvs,"certificate",certPem,&certLength)==ESP_OK && nvs_get_str(nvs,"private_key",keyPem,&keyLength)==ESP_OK) {nvs_close(nvs);return true;}
  memset(certPem,0,sizeof(certPem));memset(keyPem,0,sizeof(keyPem));
  mbedtls_pk_context key; mbedtls_pk_init(&key);
  mbedtls_x509write_cert crt; mbedtls_x509write_crt_init(&crt);
  int result=mbedtls_pk_setup(&key,mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
  if(!result) result=mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1,mbedtls_pk_ec(key),hardwareRng,nullptr);
  mbedtls_x509write_crt_set_version(&crt,MBEDTLS_X509_CRT_VERSION_3);
  mbedtls_x509write_crt_set_md_alg(&crt,MBEDTLS_MD_SHA256);
  mbedtls_x509write_crt_set_subject_key(&crt,&key); mbedtls_x509write_crt_set_issuer_key(&crt,&key);
  const char *subject="CN=aura-desk.local,O=AURA Desk";
  if(!result) result=mbedtls_x509write_crt_set_subject_name(&crt,subject);
  if(!result) result=mbedtls_x509write_crt_set_issuer_name(&crt,subject);
  uint8_t serial[16];esp_fill_random(serial,sizeof(serial));serial[0]&=0x7F;serial[0]|=1;
  if(!result) result=mbedtls_x509write_crt_set_serial_raw(&crt,serial,sizeof(serial));
  if(!result) result=mbedtls_x509write_crt_set_validity(&crt,"20260101000000","20401231235959");
  if(!result) result=mbedtls_x509write_crt_set_basic_constraints(&crt,0,-1);
  if(!result) result=mbedtls_x509write_crt_set_key_usage(&crt,MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
  // DER GeneralNames: one DNS-name entry for the advertised mDNS hostname.
  const unsigned char san[]={0x30,0x11,0x82,0x0f,'a','u','r','a','-','d','e','s','k','.','l','o','c','a','l'};
  if(!result) result=mbedtls_x509write_crt_set_extension(&crt,MBEDTLS_OID_SUBJECT_ALT_NAME,MBEDTLS_OID_SIZE(MBEDTLS_OID_SUBJECT_ALT_NAME),0,san,sizeof(san));
  if(!result) result=mbedtls_pk_write_key_pem(&key,reinterpret_cast<unsigned char*>(keyPem),sizeof(keyPem));
  if(!result) result=mbedtls_x509write_crt_pem(&crt,reinterpret_cast<unsigned char*>(certPem),sizeof(certPem),hardwareRng,nullptr);
  mbedtls_x509write_crt_free(&crt);mbedtls_pk_free(&key);
  bool saved=false;
  if(!result && nvs_set_str(nvs,"private_key",keyPem)==ESP_OK && nvs_set_str(nvs,"certificate",certPem)==ESP_OK && nvs_commit(nvs)==ESP_OK) saved=true;
  nvs_close(nvs);
  if(!saved) {memset(keyPem,0,sizeof(keyPem));memset(certPem,0,sizeof(certPem));}
  return saved;
}
void registerEndpoint(const char *uri,httpd_method_t method,esp_err_t(*handler)(httpd_req_t*)) {
  httpd_uri_t endpoint{}; endpoint.uri=uri;endpoint.method=method;endpoint.handler=handler;
  if(httpd_register_uri_handler(server,&endpoint)!=ESP_OK) Serial.println("[web] Endpoint registration failed");
}
} // namespace

void web_service_start() {
  if(server) return;
  if(esp_reset_reason()==ESP_RST_SW && vault.magic==0x48454152u && vault.sum==vaultSum(vault)) {
    memcpy(sessions,vault.saved,sizeof(sessions));
    for(auto &s:sessions) if(s.token[0]) s.created=s.used=nowMs();   // uptime restarted; give each a fresh window
    vaultStore();
  } else vault.magic=0;
  if(!certificate()) {Serial.println("[web] Device certificate unavailable");return;}
  httpd_ssl_config_t config=HTTPD_SSL_CONFIG_DEFAULT();
  config.httpd.stack_size=16384;config.httpd.max_open_sockets=2;config.httpd.max_uri_handlers=14;
  config.httpd.lru_purge_enable=true;
  config.httpd.recv_wait_timeout=10;config.httpd.send_wait_timeout=10;
  config.servercert=reinterpret_cast<const uint8_t*>(certPem);config.servercert_len=strlen(certPem)+1;
  config.prvtkey_pem=reinterpret_cast<const uint8_t*>(keyPem);config.prvtkey_len=strlen(keyPem)+1;
  if(httpd_ssl_start(&server,&config)!=ESP_OK) {server=nullptr;Serial.println("[web] HTTPS server could not start");return;}
  registerEndpoint("/",HTTP_GET,rootHandler);registerEndpoint("/api/pair",HTTP_POST,pairHandler);
  registerEndpoint("/api/status",HTTP_GET,statusHandler);registerEndpoint("/api/settings",HTTP_POST,settingsHandler);
  registerEndpoint("/api/wifi",HTTP_POST,wifiHandler);registerEndpoint("/api/commute",HTTP_POST,commuteHandler);
  registerEndpoint("/api/hub",HTTP_GET,hubGetHandler);registerEndpoint("/api/hub",HTTP_POST,hubPostHandler);
  registerEndpoint("/api/net",HTTP_GET,netGetHandler);registerEndpoint("/api/net",HTTP_POST,netPostHandler);
  registerEndpoint("/api/ota",HTTP_POST,otaHandler);
  Serial.println("[web] Local HTTPS management ready");
}
void web_service_poll() {}
bool web_service_running() {return server!=nullptr;}
