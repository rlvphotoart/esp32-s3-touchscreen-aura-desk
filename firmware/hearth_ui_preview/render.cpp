// Host visual check of the real Hearth Home LVGL interface. Fixture data only;
// nothing here ships in the firmware. Writes one PPM per page and runs a few
// touch interactions against the real hub logic.
#include <lvgl.h>
#include "ui.h"
#include "hub.h"
#include "netwatch.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include <ctime>
#include <string>
#include <cstdlib>

static unsigned char pixels[480*480*3];
static lv_color_t draw_buffer[480*48];
static lv_point_t touch_point{}; static bool touch_pressed=false;
static void read_touch(lv_indev_drv_t *,lv_indev_data_t *d) { d->point=touch_point; d->state=touch_pressed?LV_INDEV_STATE_PR:LV_INDEV_STATE_REL; }
static void flush(lv_disp_drv_t *drv,const lv_area_t *a,lv_color_t *data) {
  for(int y=a->y1;y<=a->y2;y++) for(int x=a->x1;x<=a->x2;x++) { uint32_t c=lv_color_to32(*data++);
    if(x>=0&&x<480&&y>=0&&y<480) { unsigned char *p=&pixels[(y*480+x)*3]; p[0]=(c>>16)&255; p[1]=(c>>8)&255; p[2]=c&255; } }
  lv_disp_flush_ready(drv);
}
static void pump(int ms=60) { for(int i=0;i<ms/5;i++) { lv_tick_inc(5); lv_timer_handler(); } }
static void save(const char *name) {
  lv_obj_invalidate(lv_scr_act()); pump(80);
  const char *dir=std::getenv("HEARTH_PREVIEW_OUT"); std::string path=std::string(dir&&*dir?dir:".")+"/"+name+".ppm";
  FILE *f=std::fopen(path.c_str(),"wb"); std::fprintf(f,"P6\n480 480\n255\n"); std::fwrite(pixels,1,sizeof pixels,f); std::fclose(f);
  std::printf("rendered %s\n",name);
}
static void tap(int x,int y) { touch_point={(lv_coord_t)x,(lv_coord_t)y}; touch_pressed=true; pump(80); touch_pressed=false; pump(120); }
static UiAction last_action; static int actions=0;
static void callback(UiAction a,const char *,const char *) { last_action=a; actions++; }

// ---- netwatch fixture -----------------------------------------------------
static NetSnapshot fx{};
static uint32_t netrev=1;
bool netwatch_get(NetSnapshot &o) { o=fx; return true; }
uint32_t netwatch_revision() { return netrev; }
void netwatch_request_speedtest() { fx.speedRunning=true; netrev++; }
void netwatch_request_scan() { fx.scanning=true; netrev++; }
void netwatch_ack_all() { for(int i=0;i<fx.deviceCount;i++) fx.devices[i].known=true; fx.newCount=0; netrev++; }
void netwatch_format_mac(const uint8_t m[6],char *o,size_t n) { std::snprintf(o,n,"%02x:%02x:%02x:%02x:%02x:%02x",m[0],m[1],m[2],m[3],m[4],m[5]); }
void netwatch_format_ip(uint32_t ip,char *o,size_t n) { const uint8_t *b=(const uint8_t*)&ip; std::snprintf(o,n,"%u.%u.%u.%u",b[0],b[1],b[2],b[3]); }
bool netwatch_guest_qr(char *o,size_t n) { if(!fx.guestSsid[0]) return false; std::snprintf(o,n,"WIFI:T:WPA;S:%s;P:%s;;",fx.guestSsid,fx.guestPass); return true; }
static void device(const char *name,int last,int ipLast,bool online,bool known,bool gw=false,bool self=false) {
  auto &d=fx.devices[fx.deviceCount++]; d=NetDevice{}; std::snprintf(d.name,sizeof d.name,"%s",name);
  for(int i=0;i<6;i++) d.mac[i]=(uint8_t)(0x30+ipLast*7+i*13); d.ip=(192)|(168<<8)|(1<<16)|((uint32_t)ipLast<<24);
  d.online=online; d.known=known; d.gateway=gw; d.self=self; d.lastSeen=time(nullptr)-last; d.firstSeen=d.lastSeen-86400;
  fx.onlineCount+=online; fx.newCount+=!known;
}
static void net_fixture() {
  const int64_t now=time(nullptr);
  fx.monitoring=true; fx.online=true; fx.latencyMs=14; fx.uptime24=99.4f; fx.uptime7d=99.86f; fx.outages24=1; fx.downSeconds24=420;
  for(int h=0;h<24;h++) fx.hourly[h]=h<3?255:(h==17?88:100);
  fx.outageCount=3; fx.outages[0]={now-5*3600,420,false,0}; fx.outages[1]={now-3*86400,95,false,1}; fx.outages[2]={now-5*86400,1800,false,0};
  fx.speedMbps=18.6f; fx.speedAt=now-7200; std::snprintf(fx.speedNote,sizeof fx.speedNote,"23.3 MB over 10.0 s");
  fx.scanAt=now-300; fx.baselineDone=true;
  device("Router",30,1,true,true,true); device("This display",0,50,true,true,false,true); device("Phone",40,20,true,true);
  device("MacBook Pro",60,21,true,true); device("",90,57,true,false); device("Xiaomi TV Box",120,30,true,true);
  device("Windows laptop",9000,33,false,true);
  std::snprintf(fx.guestSsid,sizeof fx.guestSsid,"Home Guests"); std::snprintf(fx.guestPass,sizeof fx.guestPass,"guest-sample-pass");
}
static void model_fixture(UiSnapshot &s) {
  std::memset(&s,0,sizeof s);
  std::snprintf(s.clock,sizeof s.clock,"07:42"); std::snprintf(s.date,sizeof s.date,"Friday, 11 December");
  std::snprintf(s.city,sizeof s.city,"Bucharest"); std::snprintf(s.ssid,sizeof s.ssid,"Home-WiFi"); std::snprintf(s.ip,sizeof s.ip,"192.168.1.50");
  std::snprintf(s.browserUrl,sizeof s.browserUrl,"https://192.168.1.50"); std::snprintf(s.adminCode,sizeof s.adminCode,"482913");
  std::snprintf(s.firmware,sizeof s.firmware,"Hearth Home 1.0.0"); std::snprintf(s.message,sizeof s.message,"Up to date.");
  s.wifiConnected=s.timeSynced=s.internetAvailable=true; s.weatherValid=s.airValid=true; s.nightDim=true; s.brightness=80;
  s.temperature=2.4f; s.feelsLike=-1.2f; s.humidity=86; s.wind=18; s.rain=40; s.rainNext6h=65; s.aqi=32; s.weatherCode=61; s.hour=7; s.minute=42;
  s.forecast[0]={"Today",0.5f,5,70,61}; s.rssi=-58; s.uptimeSeconds=3600*5; s.freeHeap=162000; s.minimumHeap=121000; s.psramBytes=8*1048576;
  s.today=hub_days_from_civil(2026,12,11);
  auto &c=s.commute; c.configured=c.valid=true; std::snprintf(c.destination,sizeof c.destination,"Centrul Tehnic Titu");
  std::snprintf(c.origin,sizeof c.origin,"Bucharest"); c.originApproximate=true; c.minutes=58; c.km=63.4f; c.ageMinutes=6;
  s.wifiCount=3; std::snprintf(s.networks[0].ssid,33,"Home-WiFi"); s.networks[0].rssi=-52; s.networks[0].secure=true;
  std::snprintf(s.networks[1].ssid,33,"Neighbour-5G"); s.networks[1].rssi=-71; s.networks[1].secure=true; std::snprintf(s.networks[2].ssid,33,"Home Guests"); s.networks[2].rssi=-55; s.networks[2].secure=true;
}
static void hub_fixture(int32_t today) {
  std::remove("/tmp/hearth_preview.json"); hub_init("/tmp/hearth_preview.json"); hub_set_today(today,8);
  char e[80]; auto add=[&](DueKind k,Repeat r,const char *t,float amount,int interval,int md,int wd,int32_t anchor){ DueItem d{}; d.kind=k; d.repeat=r; std::snprintf(d.title,sizeof d.title,"%s",t); d.amount=amount; d.interval=interval; d.monthDay=md; d.weekday=wd; d.anchor=anchor; if(!hub_due_upsert(d,e,sizeof e)) std::printf("fixture error %s\n",e); };
  add(DueKind::Bill,Repeat::Monthly,"Rent",2450,1,10,0,today-3);
  add(DueKind::Reminder,Repeat::EveryDays,"Water the plants",NAN,3,1,0,today);
  add(DueKind::Bin,Repeat::Weekly,"Recycling",NAN,2,1,6,today-13);
  add(DueKind::Bill,Repeat::Monthly,"Electricity \xE2\x80\xA2 Enel",312.4f,1,18,0,today);
  add(DueKind::Reminder,Repeat::Monthly,"Replace water filter",NAN,1,28,0,today);
  add(DueKind::Bin,Repeat::Weekly,"General waste",NAN,1,1,2,today-20);
  for(const char *t:{"Milk","Eggs","Coffee beans","AA batteries","Dish soap"}) hub_list_add(ListKind::Shopping,t);
  for(const char *t:{"Book the car service","Send the lease to ANAF"}) hub_list_add(ListKind::Todo,t);
  HubSnapshot h; hub_get(h); hub_list_toggle(ListKind::Shopping,h.lists[0][1].id);
  hub_check_toggle(0); hub_check_toggle(2);
}
int main() {
  lv_init();
  static lv_disp_draw_buf_t buf; lv_disp_draw_buf_init(&buf,draw_buffer,nullptr,480*48);
  static lv_disp_drv_t drv; lv_disp_drv_init(&drv); drv.hor_res=480; drv.ver_res=480; drv.flush_cb=flush; drv.draw_buf=&buf; lv_disp_drv_register(&drv);
  static lv_indev_drv_t in; lv_indev_drv_init(&in); in.type=LV_INDEV_TYPE_POINTER; in.read_cb=read_touch; lv_indev_drv_register(&in);
  UiSnapshot s; model_fixture(s); net_fixture(); hub_fixture(s.today);
  ui_init(callback); save("00_welcome");
  ui_update(s); pump(); save("01_door");
  tap(90,312); save("02_door_check_toggled");  // a checklist chip
  ui_show_page(1); pump(); save("03_house_due");
  tap(240,86); save("04_house_shopping");
  tap(240,140); save("05_add_item");
  ui_show_page(1); pump(); tap(388,86); save("06_house_todo");
  ui_show_page(2); pump(); save("07_network");
  ui_show_page(10); pump(); save("08_devices");
  ui_show_page(11); pump(); save("09_guest_qr");
  ui_show_page(12); pump(); save("10_outages");
  ui_show_page(3); pump(); save("11_settings");
  ui_show_page(4); pump(); save("12_wifi");
  ui_show_page(7); pump(); save("13_browser");
  ui_show_page(8); pump(); save("14_about");
  // Night, offline and edge states
  UiSnapshot n=s; n.hour=23; n.minute=15; std::snprintf(n.clock,16,"23:15"); n.weatherCode=0; n.temperature=-4; n.feelsLike=-8; n.rainNext6h=0; n.forecast[0].rain=0;
  n.commute.valid=false; std::snprintf(n.commute.error,sizeof n.commute.error,"Route service unavailable. Retrying soon.");
  fx.online=false; fx.outageCount=4; for(int i=3;i>0;i--) fx.outages[i]=fx.outages[i-1]; fx.outages[0]={time(nullptr)-720,720,true,0}; netrev++;
  ui_show_page(0); ui_update(n); pump(); save("15_door_night_outage");
  UiSnapshot hot=s; hot.temperature=31; hot.feelsLike=33; hot.weatherCode=1; hot.rainNext6h=5; hot.forecast[0].rain=5; hot.hour=14;
  fx.online=true; fx.outages[0].ongoing=false; netrev++;
  ui_update(hot); pump(); save("16_door_summer");
  // Interaction checks against the real hub
  HubSnapshot h; hub_get(h); int before=0; for(int i=0;i<h.checkCount;i++) before+=h.checks[i].done;
  std::printf("checklist done=%d (expected 1 after toggling chip 0 off)\n",before);
  std::printf("actions dispatched=%d\n",actions);
  return 0;
}
