// Hearth Home touchscreen interface: 480x480, dark, built for a hallway.
#include "ui.h"
#include "hub.h"
#include "netwatch.h"
#include <lvgl.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <ctime>

namespace {
constexpr uint32_t BG=0x0E1116, CARD=0x171B22, RAISED=0x1F242D, LINE=0x272D37, INK=0xEDEFF3,
  MUTED=0x8A93A3, FAINT=0x5A6271, AMBER=0xF2B45C, AMBER_DIM=0x3A2C14, GREEN=0x5CC48C,
  GREEN_DIM=0x163325, RED=0xEF6B6B, RED_DIM=0x3B1D22, BLUE=0x79A8FF, BLUE_DIM=0x16263F;

enum Page { DOOR, HOUSE, NET, SETTINGS, WIFI, PASSWORD, LOCATION, BROWSER, ABOUT,
  WELCOME, DEVICES, GUEST, OUTAGES, ADD_ITEM, PAGE_COUNT };
enum Command { C_SCAN=100, C_CONNECT, C_SHOW_PASSWORD, C_BRIGHTNESS, C_ALWAYS_ON, C_NIGHT,
  C_SAVE_LOCATION, C_EXPLORE, C_FORGET, C_REBOOT, C_TAB_DUE, C_TAB_SHOP, C_TAB_TODO,
  C_ADD, C_CLEAR_DONE, C_SPEED, C_NETSCAN, C_ACK_ALL, C_COMMUTE, C_CHECK_RESET };

UiActionCallback dispatch=nullptr;
UiSnapshot model{};
HubSnapshot *hub=nullptr;
NetSnapshot *net=nullptr;
Page page=WELCOME;
int house_tab=0;
bool first_snapshot=true, password_visible=false;
char chosen_ssid[33]{};
uint32_t shown_hub_rev=0, shown_net_rev=0;
int shown_day=-2;
lv_coord_t list_scroll=0;

struct Widgets {
  lv_obj_t *clock, *date, *temp, *feels, *weather_icon, *chips, *commute_time, *commute_km,
    *commute_note, *commute_title, *net_pill, *net_pill_text, *due_pill_text, *message, *network_list,
    *ssid, *password, *keyboard, *show, *city, *brightness, *brightness_value, *always_on,
    *night, *connect_button, *detail, *list, *uptime, *latency, *outage_note, *speed,
    *speed_note, *devices, *devices_note, *bars, *add_input, *status_pill, *status_text, *code;
} w{};
int last_icon_code=-999;

lv_color_t color(uint32_t c) { return lv_color_hex(c); }
void send(UiAction action,const char *a="",const char *b="") { if(dispatch) dispatch(action,a,b); }
lv_obj_t *panel(lv_obj_t *parent,int x,int y,int width,int height,uint32_t bg=BG,int radius=0,bool border=false) {
  lv_obj_t *o=lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o,x,y); lv_obj_set_size(o,width,height);
  lv_obj_set_style_bg_color(o,color(bg),0); lv_obj_set_style_bg_opa(o,LV_OPA_COVER,0);
  lv_obj_set_style_radius(o,radius,0);
  lv_obj_set_style_border_color(o,color(LINE),0); lv_obj_set_style_border_width(o,border?1:0,0);
  lv_obj_clear_flag(o,LV_OBJ_FLAG_SCROLLABLE); lv_obj_clear_flag(o,LV_OBJ_FLAG_CLICKABLE);
  return o;
}
lv_obj_t *text(lv_obj_t *parent,int x,int y,int width,int height,const char *value,
               const lv_font_t *font=&lv_font_montserrat_16,uint32_t fg=INK) {
  lv_obj_t *o=lv_label_create(parent);
  lv_obj_set_pos(o,x,y); lv_obj_set_size(o,width,height);
  lv_label_set_long_mode(o,LV_LABEL_LONG_DOT);
  lv_label_set_text(o,value?value:"");
  lv_obj_set_style_text_font(o,font,0); lv_obj_set_style_text_color(o,color(fg),0);
  lv_obj_clear_flag(o,LV_OBJ_FLAG_CLICKABLE);
  return o;
}
lv_obj_t *wrap(lv_obj_t *o) { lv_label_set_long_mode(o,LV_LABEL_LONG_WRAP); return o; }
lv_obj_t *right(lv_obj_t *o) { lv_obj_set_style_text_align(o,LV_TEXT_ALIGN_RIGHT,0); return o; }
lv_obj_t *centered(lv_obj_t *o) { lv_obj_set_style_text_align(o,LV_TEXT_ALIGN_CENTER,0); return o; }
lv_obj_t *spaced(lv_obj_t *o) { lv_obj_set_style_text_letter_space(o,1,0); return o; }
void set(lv_obj_t *o,const char *value) {
  if(o && std::strcmp(lv_label_get_text(o),value?value:"")!=0) lv_label_set_text(o,value?value:"");
}
void recolor(lv_obj_t *o,uint32_t fg) { if(o) lv_obj_set_style_text_color(o,color(fg),0); }
void show(Page p);
void refresh();
void action(lv_event_t *event);
void press_style(lv_obj_t *o,uint32_t bg) {
  lv_obj_set_style_bg_color(o,color(bg==CARD?RAISED:bg==AMBER?0xD99C45:bg==BG?CARD:0x2A303A),LV_STATE_PRESSED);
  lv_obj_set_style_transform_zoom(o,248,LV_STATE_PRESSED);
}
lv_obj_t *button(lv_obj_t *parent,int x,int y,int width,int height,const char *caption,int command,
                 uint32_t bg=AMBER,uint32_t fg=0x1B1408,const lv_font_t *font=&lv_font_montserrat_16,int radius=14) {
  lv_obj_t *o=lv_btn_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o,x,y); lv_obj_set_size(o,width,height);
  lv_obj_set_style_bg_color(o,color(bg),0); lv_obj_set_style_bg_opa(o,LV_OPA_COVER,0);
  lv_obj_set_style_radius(o,radius,0); press_style(o,bg);
  lv_obj_add_event_cb(o,action,LV_EVENT_CLICKED,reinterpret_cast<void *>(static_cast<intptr_t>(command)));
  lv_obj_t *label=text(o,8,0,width-16,height,caption,font,fg);
  centered(label); lv_obj_set_height(label,LV_SIZE_CONTENT); lv_obj_align(label,LV_ALIGN_CENTER,0,0);
  return o;
}
void clickable(lv_obj_t *o,int command,uint32_t bg=CARD) {
  lv_obj_add_flag(o,LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(o,action,LV_EVENT_CLICKED,reinterpret_cast<void *>(static_cast<intptr_t>(command)));
  press_style(o,bg);
}
lv_obj_t *scroller(int x,int y,int width,int height) {
  lv_obj_t *o=panel(lv_scr_act(),x,y,width,height,BG);
  lv_obj_add_flag(o,LV_OBJ_FLAG_SCROLLABLE); lv_obj_set_scroll_dir(o,LV_DIR_VER);
  lv_obj_set_style_bg_color(o,color(LINE),LV_PART_SCROLLBAR); lv_obj_set_style_bg_opa(o,LV_OPA_COVER,LV_PART_SCROLLBAR);
  lv_obj_set_style_width(o,3,LV_PART_SCROLLBAR);
  return o;
}
lv_obj_t *pill(lv_obj_t *parent,int x,int y,const char *caption,uint32_t bg,uint32_t fg,const lv_font_t *font=&lv_font_montserrat_14,int height=32) {
  lv_point_t size; lv_txt_get_size(&size,caption,font,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
  lv_obj_t *p=panel(parent,x,y,size.x+28,height,bg,height/2);
  lv_obj_t *t=text(p,14,0,size.x+2,height,caption,font,fg); lv_obj_set_height(t,LV_SIZE_CONTENT); lv_obj_align(t,LV_ALIGN_LEFT_MID,14,0);
  return p;
}
void title(const char *value,Page back=PAGE_COUNT) {
  if(back!=PAGE_COUNT) {
    button(lv_scr_act(),12,12,48,48,LV_SYMBOL_LEFT,back,BG,INK,&lv_font_montserrat_20);
    text(lv_scr_act(),68,22,300,34,value,&lv_font_montserrat_24);
  } else text(lv_scr_act(),24,18,300,38,value,&lv_font_montserrat_30);
}
void dock(Page selected) {
  lv_obj_t *bar=panel(lv_scr_act(),0,420,480,60,BG);
  panel(bar,0,0,480,1,LINE);
  const char *icons[]={LV_SYMBOL_GPS,LV_SYMBOL_HOME,LV_SYMBOL_WIFI,LV_SYMBOL_SETTINGS};
  const char *names[]={"Door","House","Network","Settings"};
  for(int i=0;i<4;i++) {
    lv_obj_t *b=lv_btn_create(bar); lv_obj_remove_style_all(b);
    lv_obj_set_pos(b,i*120,1); lv_obj_set_size(b,120,59); lv_obj_set_style_bg_opa(b,LV_OPA_TRANSP,0);
    lv_obj_set_style_bg_color(b,color(CARD),LV_STATE_PRESSED); lv_obj_set_style_bg_opa(b,LV_OPA_COVER,LV_STATE_PRESSED);
    lv_obj_add_event_cb(b,action,LV_EVENT_CLICKED,reinterpret_cast<void *>(static_cast<intptr_t>(i)));
    const uint32_t fg=selected==i?INK:FAINT;
    centered(text(b,0,9,120,22,icons[i],&lv_font_montserrat_20,selected==i?AMBER:FAINT));
    centered(text(b,0,34,120,16,names[i],&lv_font_montserrat_12,fg));
  }
}
// ---- small helpers ----------------------------------------------------------
void day_label(int32_t next,int32_t today,char *out,size_t n) {
  const int32_t dl=next-today;
  if(dl<-1) std::snprintf(out,n,"%d days late",(int)-dl);
  else if(dl==-1) std::snprintf(out,n,"1 day late");
  else if(dl==0) std::snprintf(out,n,"Today");
  else if(dl==1) std::snprintf(out,n,"Tomorrow");
  else if(dl<7) { static const char *d[]={"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"}; std::snprintf(out,n,"%s",d[hub_weekday(next)]); }
  else { static const char *m[]={"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    int y; unsigned mo,d; hub_civil_from_days(next,y,mo,d); std::snprintf(out,n,"%u %s",d,m[mo-1]); }
}
void ago(char *out,size_t n,int64_t when) {
  const int64_t s=(int64_t)time(nullptr)-when;
  if(when<=0 || s<0) std::snprintf(out,n,"not yet");
  else if(s<90) std::snprintf(out,n,"just now");
  else if(s<5400) std::snprintf(out,n,"%d min ago",(int)(s/60));
  else if(s<172800) std::snprintf(out,n,"%d h ago",(int)(s/3600));
  else std::snprintf(out,n,"%d days ago",(int)(s/86400));
}
void duration(char *out,size_t n,uint32_t s) {
  if(s<90) std::snprintf(out,n,"%u s",(unsigned)s); else if(s<5400) std::snprintf(out,n,"%u min",(unsigned)(s/60));
  else std::snprintf(out,n,"%u h %u min",(unsigned)(s/3600),(unsigned)(s%3600/60));
}
void sun(lv_obj_t *p,int x,int y,int size,uint32_t fg) {
  panel(p,x+size/4,y+size/4,size/2,size/2,fg,LV_RADIUS_CIRCLE);
  panel(p,x+size/2-1,y,2,size/6,fg,1); panel(p,x+size/2-1,y+size*5/6,2,size/6,fg,1);
  panel(p,x,y+size/2-1,size/6,2,fg,1); panel(p,x+size*5/6,y+size/2-1,size/6,2,fg,1);
}
void weather_glyph(int code) {
  if(!w.weather_icon || code==last_icon_code) return;
  last_icon_code=code; lv_obj_clean(w.weather_icon); lv_obj_update_layout(w.weather_icon);
  const int size=lv_obj_get_width(w.weather_icon);
  const bool night=model.hour>=0 && (model.hour>=19 || model.hour<7);
  if(code<0) { panel(w.weather_icon,size/4,size/2-1,size/2,2,FAINT,1); return; }
  if(code==0) { if(night) { panel(w.weather_icon,size/5,size/5,size*3/5,size*3/5,0xC9CFDA,LV_RADIUS_CIRCLE); panel(w.weather_icon,size*2/5,size/8,size*3/5,size*3/5,BG,LV_RADIUS_CIRCLE); } else sun(w.weather_icon,0,0,size,AMBER); return; }
  if(code<=2 && !night) sun(w.weather_icon,size/3,0,size*2/3,AMBER);
  const uint32_t cloud=code<=3?0x9AA6B8:0x6F7A8C; const int base=size*6/10;
  panel(w.weather_icon,size/10,base-size/5,size*8/10,size/4,cloud,size/8);
  panel(w.weather_icon,size/5,base-size*4/10,size*4/10,size*4/10,cloud,LV_RADIUS_CIRCLE);
  panel(w.weather_icon,size*5/10,base-size*3/10,size*3/10,size*3/10,cloud,LV_RADIUS_CIRCLE);
  if(code==45||code==48) { panel(w.weather_icon,size/10,size*8/10,size*8/10,2,FAINT,1); panel(w.weather_icon,size/5,size*9/10,size*6/10,2,FAINT,1); }
  else if((code>=71&&code<=77)||code==85||code==86) for(int i=0;i<3;i++) panel(w.weather_icon,size*(3+i*2)/10,size*8/10,5,5,INK,3);
  else if(code>=51) for(int i=0;i<3;i++) panel(w.weather_icon,size*(3+i*2)/10,size*8/10,2,size/6,BLUE,1);
}
const char *condition(int code) {
  if(code==0) return "Clear"; if(code<=2) return "Partly cloudy"; if(code==3) return "Overcast";
  if(code==45||code==48) return "Fog"; if(code>=51&&code<=57) return "Drizzle"; if(code>=61&&code<=67) return "Rain";
  if(code>=71&&code<=77) return "Snow"; if(code>=80&&code<=82) return "Showers"; if(code>=85&&code<=86) return "Snow showers";
  if(code>=95) return "Thunderstorm"; return "Weather";
}
struct Advice { const char *text; uint32_t bg, fg; };
int advice(Advice *out,int max) {
  int n=0; auto add=[&](const char *t,uint32_t bg,uint32_t fg){ if(n<max) out[n++]={t,bg,fg}; };
  if(!model.weatherValid) { add("Weather pending",CARD,MUTED); return n; }
  const int code=model.weatherCode; const float feels=model.feelsLike;
  const float rain=std::isnan(model.rainNext6h)?model.forecast[0].rain:model.rainNext6h;
  const bool wet=(code>=51&&code<=67)||(code>=80&&code<=82)||code>=95||rain>=40;
  const bool snow=(code>=71&&code<=77)||code==85||code==86;
  if(model.temperature<=1.5f && (wet||snow)) add(LV_SYMBOL_WARNING "  Icy roads",RED_DIM,RED);
  if(wet) add("Umbrella",BLUE_DIM,BLUE);
  if(snow) add("Snow boots",BLUE_DIM,BLUE);
  if(feels<3) add("Warm coat",AMBER_DIM,AMBER); else if(feels<12) add("Jacket",AMBER_DIM,AMBER);
  if(model.wind>=40) add("Windy",CARD,INK);
  if(model.airValid && model.aqi>60) add("Poor air",RED_DIM,RED);
  if(feels>=28) add("Take water",AMBER_DIM,AMBER);
  if(!n) add(LV_SYMBOL_OK "  Nothing extra needed",GREEN_DIM,GREEN);
  return n;
}
// ---- DOOR ----------------------------------------------------------------
void check_event(lv_event_t *e) {
  const auto i=static_cast<uint8_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(e)));
  hub_check_toggle(i); refresh();
}
void build_door() {
  w.clock=text(lv_scr_act(),24,12,260,60,"--:--",&lv_font_montserrat_48);
  w.date=text(lv_scr_act(),26,72,270,22,"",&lv_font_montserrat_16,MUTED);
  w.weather_icon=panel(lv_scr_act(),298,22,46,46,BG);
  w.temp=right(text(lv_scr_act(),340,16,116,52,"--",&lv_font_montserrat_44));
  w.feels=right(text(lv_scr_act(),226,74,230,20,"",&lv_font_montserrat_14,MUTED));
  w.chips=panel(lv_scr_act(),16,108,448,34,BG);
  // Commute
  lv_obj_t *c=panel(lv_scr_act(),16,154,448,98,CARD,22); clickable(c,C_COMMUTE);
  w.commute_title=spaced(text(c,20,14,300,16,"DRIVE",&lv_font_montserrat_12,MUTED));
  w.commute_time=text(c,18,34,220,50,"--",&lv_font_montserrat_40);
  w.commute_km=right(text(c,240,30,188,26,"",&lv_font_montserrat_20));
  w.commute_note=wrap(right(text(c,200,58,228,34,"",&lv_font_montserrat_12,MUTED)));
  // Checklist
  lv_obj_t *k=panel(lv_scr_act(),16,262,448,110,CARD,22);
  spaced(text(k,20,12,250,16,"BEFORE YOU GO",&lv_font_montserrat_12,MUTED));
  int done=0; for(int i=0;i<hub->checkCount;i++) done+=hub->checks[i].done;
  char count[16]; std::snprintf(count,sizeof count,"%d of %d",done,hub->checkCount);
  right(text(k,300,11,128,18,count,&lv_font_montserrat_14,done==hub->checkCount&&done?GREEN:MUTED));
  const int cols=hub->checkCount>6?4:3, gap=8, cw=(448-32-gap*(cols-1))/cols;
  for(int i=0;i<hub->checkCount && i<8;i++) {
    const bool d=hub->checks[i].done; const int col=i%cols,row=i/cols;
    lv_obj_t *b=lv_btn_create(k); lv_obj_remove_style_all(b);
    lv_obj_set_pos(b,16+col*(cw+gap),36+row*36); lv_obj_set_size(b,cw,30);
    lv_obj_set_style_radius(b,15,0); lv_obj_set_style_bg_opa(b,LV_OPA_COVER,0);
    lv_obj_set_style_bg_color(b,color(d?GREEN_DIM:RAISED),0); press_style(b,RAISED);
    lv_obj_add_event_cb(b,check_event,LV_EVENT_CLICKED,reinterpret_cast<void *>(static_cast<uintptr_t>(i)));
    char cap[40]; std::snprintf(cap,sizeof cap,d?LV_SYMBOL_OK " %s":"%s",hub->checks[i].text);
    lv_obj_t *t=centered(text(b,4,0,cw-8,18,cap,&lv_font_montserrat_14,d?GREEN:INK)); lv_obj_align(t,LV_ALIGN_CENTER,0,0);
  }
  if(!hub->checkCount) wrap(text(k,20,40,408,40,"Add checklist items from the browser page.",&lv_font_montserrat_14,MUTED));
  // Status strip
  lv_obj_t *np=panel(lv_scr_act(),16,380,150,32,CARD,16); clickable(np,NET); w.net_pill=np;
  w.net_pill_text=text(np,14,8,130,18,"",&lv_font_montserrat_14,MUTED);
  lv_obj_t *dp=panel(lv_scr_act(),174,380,290,32,CARD,16); clickable(dp,HOUSE);
  w.due_pill_text=text(dp,14,8,266,18,"",&lv_font_montserrat_14,MUTED);
  dock(DOOR);
}
void door_status() {
  // Network pill
  if(!model.wifiConnected) { set(w.net_pill_text,"Wi-Fi offline"); recolor(w.net_pill_text,RED); }
  else if(net->monitoring && !net->online) {
    char t[40]; if(net->outageCount && net->outages[0].ongoing) { char d[16]; duration(d,sizeof d,net->outages[0].seconds); std::snprintf(t,sizeof t,"Down %s",d); } else std::snprintf(t,sizeof t,"Internet down");
    set(w.net_pill_text,t); recolor(w.net_pill_text,RED);
  } else if(net->newCount && net->baselineDone) { char t[32]; std::snprintf(t,sizeof t,"%u new device%s",net->newCount,net->newCount==1?"":"s"); set(w.net_pill_text,t); recolor(w.net_pill_text,AMBER); }
  else { set(w.net_pill_text,model.internetAvailable?"Internet OK":"Connecting"); recolor(w.net_pill_text,model.internetAvailable?GREEN:MUTED); }
  // Due pill
  char line[96]=""; int dueNow=0; const DueItem *binSoon=nullptr;
  for(int i=0;i<hub->dueCount;i++) { const auto &d=hub->due[i]; if(d.next<0 || hub->today<0) continue;
    if(d.kind==DueKind::Bin) { if(d.daysLeft<=1 && !binSoon) binSoon=&d; } else if(d.daysLeft<=0) dueNow++; }
  if(hub->today<0) std::snprintf(line,sizeof line,"Waiting for the clock");
  else if(dueNow && binSoon) std::snprintf(line,sizeof line,"%d due  \xE2\x80\xA2  %s %s",dueNow,binSoon->title,binSoon->daysLeft==0?"today":"tomorrow");
  else if(dueNow) std::snprintf(line,sizeof line,"%d thing%s due today",dueNow,dueNow==1?"":"s");
  else if(binSoon) std::snprintf(line,sizeof line,binSoon->daysLeft==0?"%s collection today":"%s tomorrow - put it out tonight",binSoon->title);
  else std::snprintf(line,sizeof line,LV_SYMBOL_OK "  Nothing due today");
  set(w.due_pill_text,line); recolor(w.due_pill_text,dueNow?AMBER:binSoon?BLUE:MUTED);
}
// ---- HOUSE ---------------------------------------------------------------
void due_done_event(lv_event_t *e) { hub_due_done(static_cast<uint16_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(e)))); refresh(); }
void list_toggle_event(lv_event_t *e) { hub_list_toggle(ListKind(house_tab-1),static_cast<uint16_t>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(e)))); refresh(); }
void build_house() {
  title("House");
  right(text(lv_scr_act(),250,30,210,16,"Edit everything from the browser",&lv_font_montserrat_12,FAINT));
  const char *names[]={"Due","Shopping","To-do"};
  int counts[3]={0,0,0};
  for(int i=0;i<hub->dueCount;i++) if(hub->due[i].next>=0 && (hub->due[i].daysLeft<=0 || (hub->due[i].kind==DueKind::Bin && hub->due[i].daysLeft<=1))) counts[0]++;
  for(int k=0;k<2;k++) for(int i=0;i<hub->listCount[k];i++) counts[k+1]+=!hub->lists[k][i].done;
  lv_obj_t *seg=panel(lv_scr_act(),16,64,448,44,CARD,22);
  for(int i=0;i<3;i++) {
    char cap[32]; if(counts[i]) std::snprintf(cap,sizeof cap,"%s  %d",names[i],counts[i]); else std::snprintf(cap,sizeof cap,"%s",names[i]);
    lv_obj_t *b=button(seg,4+i*147,4,146,36,cap,C_TAB_DUE+i,house_tab==i?INK:CARD,house_tab==i?BG:MUTED,&lv_font_montserrat_14,18);
    (void)b;
  }
  w.list=scroller(16,118,448,298);
  char buf[96];
  if(house_tab==0) {
    int y=0;
    for(int i=0;i<hub->dueCount;i++) {
      const auto &d=hub->due[i]; if(d.next<0) continue;
      lv_obj_t *row=panel(w.list,0,y,448,64,CARD,18);
      const bool late=d.daysLeft<0, now=d.daysLeft==0;
      day_label(d.next,hub->today,buf,sizeof buf);
      const uint32_t bg=late?RED_DIM:now?AMBER_DIM:d.kind==DueKind::Bin&&d.daysLeft<=1?BLUE_DIM:RAISED;
      const uint32_t fg=late?RED:now?AMBER:d.kind==DueKind::Bin&&d.daysLeft<=1?BLUE:MUTED;
      lv_obj_t *b=panel(row,12,16,104,32,bg,16); lv_obj_t *t=centered(text(b,4,0,96,18,buf,&lv_font_montserrat_14,fg)); lv_obj_align(t,LV_ALIGN_CENTER,0,0);
      text(row,128,12,d.kind==DueKind::Bin?300:216,24,d.title,&lv_font_montserrat_18);
      if(d.kind==DueKind::Bill && !std::isnan(d.amount)) std::snprintf(buf,sizeof buf,"Bill \xE2\x80\xA2 %.2f RON",d.amount);
      else if(d.kind==DueKind::Bin) std::snprintf(buf,sizeof buf,d.daysLeft==1?"Bin collection \xE2\x80\xA2 put it out tonight":"Bin collection");
      else if(d.repeat==Repeat::EveryDays) std::snprintf(buf,sizeof buf,"Every %u day%s",d.interval,d.interval==1?"":"s");
      else if(d.repeat==Repeat::Monthly) std::snprintf(buf,sizeof buf,"Monthly on day %u",d.monthDay);
      else if(d.repeat==Repeat::Weekly) std::snprintf(buf,sizeof buf,d.interval==1?"Weekly":"Every %u weeks",d.interval);
      else std::snprintf(buf,sizeof buf,"One time");
      text(row,128,38,d.kind==DueKind::Bin?300:216,16,buf,&lv_font_montserrat_12,MUTED);
      if(d.kind!=DueKind::Bin) {
        lv_obj_t *done=lv_btn_create(row); lv_obj_remove_style_all(done);
        lv_obj_set_pos(done,352,12); lv_obj_set_size(done,84,40); lv_obj_set_style_radius(done,20,0);
        lv_obj_set_style_bg_opa(done,LV_OPA_COVER,0); lv_obj_set_style_bg_color(done,color(d.daysLeft<=0?AMBER:RAISED),0); press_style(done,d.daysLeft<=0?AMBER:RAISED);
        lv_obj_add_event_cb(done,due_done_event,LV_EVENT_CLICKED,reinterpret_cast<void *>(static_cast<uintptr_t>(d.id)));
        lv_obj_t *dt=centered(text(done,0,0,84,18,"Done",&lv_font_montserrat_14,d.daysLeft<=0?0x1B1408:INK)); lv_obj_align(dt,LV_ALIGN_CENTER,0,0);
      }
      y+=72;
    }
    if(!y) {
      lv_obj_t *e=panel(w.list,0,0,448,150,CARD,18);
      text(e,20,20,400,26,"Nothing scheduled yet",&lv_font_montserrat_20);
      wrap(text(e,20,56,408,80,"Open the browser page (Settings > Browser) to add bills, recurring chores like watering plants, and your bin collection days.",&lv_font_montserrat_14,MUTED));
    }
  } else {
    const int k=house_tab-1; int y=0;
    lv_obj_t *add=panel(w.list,0,0,448,52,RAISED,18); clickable(add,C_ADD,RAISED);
    text(add,20,15,300,22,LV_SYMBOL_PLUS "   Add an item",&lv_font_montserrat_16,AMBER);
    y=60; int checked=0;
    for(int i=0;i<hub->listCount[k];i++) {
      const auto &it=hub->lists[k][i]; checked+=it.done;
      lv_obj_t *row=panel(w.list,0,y,448,52,CARD,16); lv_obj_add_flag(row,LV_OBJ_FLAG_CLICKABLE); press_style(row,CARD);
      lv_obj_add_event_cb(row,list_toggle_event,LV_EVENT_CLICKED,reinterpret_cast<void *>(static_cast<uintptr_t>(it.id)));
      lv_obj_t *box=panel(row,16,14,24,24,it.done?GREEN:CARD,12); lv_obj_set_style_border_width(box,it.done?0:2,0); lv_obj_set_style_border_color(box,color(FAINT),0);
      if(it.done) { lv_obj_t *ok=centered(text(box,0,3,24,18,LV_SYMBOL_OK,&lv_font_montserrat_14,BG)); (void)ok; }
      lv_obj_t *t=text(row,54,15,380,24,it.text,&lv_font_montserrat_18,it.done?FAINT:INK);
      if(it.done) lv_obj_set_style_text_decor(t,LV_TEXT_DECOR_STRIKETHROUGH,0);
      y+=58;
    }
    if(!hub->listCount[k]) { text(w.list,4,y+10,440,22,k==0?"Your shopping list is empty.":"No tasks. Enjoy the quiet.",&lv_font_montserrat_16,MUTED); }
    if(checked) button(w.list,0,y+4,448,46,"Remove checked items",C_CLEAR_DONE,RAISED,MUTED,&lv_font_montserrat_14,16);
  }
  lv_obj_update_layout(w.list); lv_obj_scroll_to_y(w.list,list_scroll,LV_ANIM_OFF);
  dock(HOUSE);
}
// ---- NETWORK -------------------------------------------------------------
void build_net() {
  title("Network");
  w.status_pill=panel(lv_scr_act(),330,24,134,30,CARD,15);
  w.status_text=centered(text(w.status_pill,0,6,134,18,"",&lv_font_montserrat_14,MUTED));
  lv_obj_t *c=panel(lv_scr_act(),16,66,448,140,CARD,22);
  spaced(text(c,20,14,260,16,"INTERNET \xE2\x80\xA2 LAST 24 HOURS",&lv_font_montserrat_12,MUTED));
  w.uptime=text(c,18,32,200,46,"--",&lv_font_montserrat_40);
  w.latency=right(text(c,220,34,208,20,"",&lv_font_montserrat_16));
  w.outage_note=right(text(c,190,58,238,18,"",&lv_font_montserrat_14,MUTED));
  w.bars=panel(c,20,88,408,36,CARD);
  lv_obj_t *s=panel(lv_scr_act(),16,216,220,98,CARD,22); clickable(s,C_SPEED);
  spaced(text(s,18,14,190,16,"DOWNLOAD SPEED",&lv_font_montserrat_12,MUTED));
  w.speed=text(s,18,34,190,34,"--",&lv_font_montserrat_28);
  w.speed_note=text(s,18,70,190,16,"",&lv_font_montserrat_12,MUTED);
  lv_obj_t *d=panel(lv_scr_act(),244,216,220,98,CARD,22); clickable(d,DEVICES);
  spaced(text(d,18,14,190,16,"DEVICES",&lv_font_montserrat_12,MUTED));
  w.devices=text(d,18,34,190,34,"--",&lv_font_montserrat_28);
  w.devices_note=text(d,18,70,190,16,"",&lv_font_montserrat_12,MUTED);
  lv_obj_t *g=panel(lv_scr_act(),16,324,220,84,CARD,22); clickable(g,GUEST);
  text(g,18,18,190,22,"Guest Wi-Fi",&lv_font_montserrat_18);
  text(g,18,46,190,16,net->guestSsid[0]?"Show QR code":"Set up in browser",&lv_font_montserrat_12,MUTED);
  lv_obj_t *o=panel(lv_scr_act(),244,324,220,84,CARD,22); clickable(o,OUTAGES);
  text(o,18,18,190,22,"Outage log",&lv_font_montserrat_18);
  char buf[40]; std::snprintf(buf,sizeof buf,"%u recorded",net->outageCount);
  text(o,18,46,190,16,buf,&lv_font_montserrat_12,MUTED);
  dock(NET);
}
void net_values() {
  char buf[96];
  if(!net->monitoring) { set(w.status_text,model.wifiConnected?"Starting":"Wi-Fi offline"); recolor(w.status_text,model.wifiConnected?MUTED:RED); }
  else { set(w.status_text,net->online?"\xE2\x80\xA2  Online":"\xE2\x80\xA2  Down"); recolor(w.status_text,net->online?GREEN:RED); }
  if(std::isnan(net->uptime24)) set(w.uptime,"--"); else { std::snprintf(buf,sizeof buf,net->uptime24>=99.95f?"100%%":"%.1f%%",net->uptime24); set(w.uptime,buf); }
  if(net->latencyMs>=0) std::snprintf(buf,sizeof buf,"%ld ms latency",(long)net->latencyMs); else std::snprintf(buf,sizeof buf,"No response");
  set(w.latency,buf);
  if(net->outages24) { char d[20]; duration(d,sizeof d,net->downSeconds24); std::snprintf(buf,sizeof buf,"%u outage%s \xE2\x80\xA2 %s down",net->outages24,net->outages24==1?"":"s",d); }
  else std::snprintf(buf,sizeof buf,std::isnan(net->uptime24)?"Collecting data":"No outages today");
  set(w.outage_note,buf); recolor(w.outage_note,net->outages24?AMBER:MUTED);
  if(w.bars) { lv_obj_clean(w.bars); for(int h=0;h<24;h++) { const uint8_t v=net->hourly[h];
      const int height=v==255?4:std::max(4,v*36/100); const uint32_t c=v==255?LINE:v>=99?GREEN:v>=90?AMBER:RED;
      panel(w.bars,h*17,36-height,13,height,c,3); } }
  if(net->speedRunning) { set(w.speed,"Testing"); set(w.speed_note,"About 15 seconds"); }
  else if(std::isnan(net->speedMbps)) { set(w.speed,"--"); set(w.speed_note,"Tap to measure"); }
  else { std::snprintf(buf,sizeof buf,"%.1f Mbps",net->speedMbps); set(w.speed,buf); char a[24]; ago(a,sizeof a,net->speedAt); std::snprintf(buf,sizeof buf,"%s \xE2\x80\xA2 tap to retest",a); set(w.speed_note,buf); }
  if(!net->scanAt) { set(w.devices,net->scanning?"Scanning":"--"); set(w.devices_note,"First scan soon"); }
  else { std::snprintf(buf,sizeof buf,"%u online",net->onlineCount); set(w.devices,buf);
    if(net->newCount) std::snprintf(buf,sizeof buf,"%u new \xE2\x80\xA2 tap to review",net->newCount); else std::snprintf(buf,sizeof buf,"All known \xE2\x80\xA2 %u total",net->deviceCount);
    set(w.devices_note,buf); recolor(w.devices_note,net->newCount?AMBER:MUTED); }
}
void build_devices() {
  title("Devices",NET);
  button(lv_scr_act(),336,14,128,44,net->scanning?"Scanning...":LV_SYMBOL_REFRESH "  Scan",C_NETSCAN,CARD,INK,&lv_font_montserrat_14);
  w.list=scroller(16,70,448,net->newCount?290:338);
  int y=0; char buf[64];
  for(int i=0;i<net->deviceCount;i++) {
    const auto &d=net->devices[i];
    lv_obj_t *row=panel(w.list,0,y,448,58,CARD,16);
    panel(row,16,25,8,8,d.online?GREEN:LINE,4);
    const char *name=d.name[0]?d.name:d.gateway?"Router":"Unnamed device";
    text(row,36,9,300,22,name,&lv_font_montserrat_16,d.name[0]||d.gateway?INK:MUTED);
    char ip[16],mac[18]; netwatch_format_ip(d.ip,ip,sizeof ip); netwatch_format_mac(d.mac,mac,sizeof mac);
    if(d.online) std::snprintf(buf,sizeof buf,"%s  \xE2\x80\xA2  %s",ip,mac+9); else { char a[20]; ago(a,sizeof a,d.lastSeen); std::snprintf(buf,sizeof buf,"Seen %s  \xE2\x80\xA2  %s",a,mac+9); }
    text(row,36,33,300,16,buf,&lv_font_montserrat_12,MUTED);
    if(!d.known) pill(row,370,13,"New",BLUE_DIM,BLUE,&lv_font_montserrat_12,30);
    y+=64;
  }
  if(!net->deviceCount) wrap(text(w.list,4,10,440,60,net->scanning?"Looking for devices on your network...":"No scan yet. Tap Scan to look for devices.",&lv_font_montserrat_16,MUTED));
  if(net->newCount) button(lv_scr_act(),16,368,448,46,"Mark all as known",C_ACK_ALL,AMBER,0x1B1408,&lv_font_montserrat_16,16);
  dock(NET);
}
void build_guest() {
  title("Guest Wi-Fi",NET);
  char payload[220];
  if(!netwatch_guest_qr(payload,sizeof payload)) {
    lv_obj_t *c=panel(lv_scr_act(),16,80,448,180,CARD,22);
    text(c,20,20,400,26,"No guest network saved",&lv_font_montserrat_20);
    wrap(text(c,20,58,408,100,"Open the browser page, go to Network and enter your guest network name and password. Visitors then scan the code here to join.",&lv_font_montserrat_14,MUTED));
    dock(NET); return;
  }
  lv_obj_t *frame=panel(lv_scr_act(),110,66,260,260,0xFFFFFF,20);
#if LV_USE_QRCODE
  lv_obj_t *qr=lv_qrcode_create(frame,232,lv_color_hex(0x0E1116),lv_color_hex(0xFFFFFF));
  lv_qrcode_update(qr,payload,std::strlen(payload)); lv_obj_center(qr);
#endif
  centered(text(lv_scr_act(),16,336,448,26,net->guestSsid,&lv_font_montserrat_20));
  char buf[96]; std::snprintf(buf,sizeof buf,net->guestPass[0]?"Password  %s":"Open network",net->guestPass);
  centered(text(lv_scr_act(),16,366,448,40,buf,&lv_font_montserrat_16,MUTED));
  dock(NET);
}
void build_outages() {
  title("Outage log",NET);
  w.list=scroller(16,70,448,342); int y=0; char buf[96],d[24];
  for(int i=0;i<net->outageCount;i++) {
    const auto &o=net->outages[i]; lv_obj_t *row=panel(w.list,0,y,448,58,CARD,16);
    struct tm t{}; const time_t s=(time_t)o.start; localtime_r(&s,&t); strftime(buf,sizeof buf,"%a %d %b, %H:%M",&t);
    text(row,18,9,260,22,buf,&lv_font_montserrat_16);
    text(row,18,33,260,16,o.cause?"Wi-Fi connection lost":"Internet unreachable",&lv_font_montserrat_12,MUTED);
    duration(d,sizeof d,o.seconds); std::snprintf(buf,sizeof buf,o.ongoing?"Ongoing %s":"%s",d);
    right(text(row,250,18,180,22,buf,&lv_font_montserrat_16,o.ongoing?RED:AMBER));
    y+=64;
  }
  if(!net->outageCount) wrap(text(w.list,4,10,440,80,"No outages recorded. The display checks the internet every 20 seconds and logs any interruption longer than about 30 seconds.",&lv_font_montserrat_16,MUTED));
  dock(NET);
}
// ---- SETTINGS & setup ------------------------------------------------------
lv_obj_t *settings_row(lv_obj_t *parent,int y,const char *name,const char *value,int command) {
  lv_obj_t *o=panel(parent,0,y,448,64,CARD,18); clickable(o,command);
  text(o,20,11,330,22,name,&lv_font_montserrat_16);
  text(o,20,35,360,18,value,&lv_font_montserrat_12,MUTED);
  text(o,410,21,24,22,LV_SYMBOL_RIGHT,&lv_font_montserrat_16,FAINT);
  return o;
}
lv_obj_t *toggle(lv_obj_t *parent,int x,int y,bool on,int command) {
  lv_obj_t *s=lv_switch_create(parent); lv_obj_set_pos(s,x,y); lv_obj_set_size(s,56,30);
  lv_obj_set_style_bg_color(s,color(LINE),LV_PART_MAIN); lv_obj_set_style_bg_color(s,color(AMBER),LV_PART_INDICATOR|LV_STATE_CHECKED);
  lv_obj_set_style_bg_color(s,color(INK),LV_PART_KNOB);
  if(on) lv_obj_add_state(s,LV_STATE_CHECKED);
  lv_obj_add_event_cb(s,action,LV_EVENT_VALUE_CHANGED,reinterpret_cast<void *>(static_cast<intptr_t>(command)));
  return s;
}
void build_settings() {
  title("Settings");
  lv_obj_t *body=scroller(16,66,448,350); char buf[96];
  std::snprintf(buf,sizeof buf,"%s",model.wifiConnected?model.ssid:(model.ssid[0]?"Connecting...":"Not connected"));
  settings_row(body,0,"Wi-Fi",buf,WIFI);
  settings_row(body,72,"Weather location",model.city,LOCATION);
  lv_obj_t *d=panel(body,0,144,448,176,CARD,18);
  text(d,20,14,200,22,"Brightness",&lv_font_montserrat_16);
  std::snprintf(buf,sizeof buf,"%u%%",model.brightness); w.brightness_value=right(text(d,330,14,98,22,buf,&lv_font_montserrat_16,MUTED));
  w.brightness=lv_slider_create(d); lv_obj_set_pos(w.brightness,22,48); lv_obj_set_size(w.brightness,404,10);
  lv_slider_set_range(w.brightness,10,100); lv_slider_set_value(w.brightness,model.brightness,LV_ANIM_OFF);
  lv_obj_set_style_bg_color(w.brightness,color(LINE),LV_PART_MAIN); lv_obj_set_style_bg_color(w.brightness,color(AMBER),LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(w.brightness,color(INK),LV_PART_KNOB); lv_obj_set_style_pad_all(w.brightness,8,LV_PART_KNOB);
  lv_obj_add_event_cb(w.brightness,action,LV_EVENT_RELEASED,reinterpret_cast<void *>(static_cast<intptr_t>(C_BRIGHTNESS)));
  lv_obj_add_event_cb(w.brightness,action,LV_EVENT_VALUE_CHANGED,reinterpret_cast<void *>(static_cast<intptr_t>(C_BRIGHTNESS+1000)));
  text(d,20,78,330,22,"Always on",&lv_font_montserrat_16); text(d,20,100,330,16,"Otherwise dims after three minutes",&lv_font_montserrat_12,MUTED);
  w.always_on=toggle(d,370,80,model.alwaysOnDisplay,C_ALWAYS_ON);
  text(d,20,126,330,22,"Night mode",&lv_font_montserrat_16); text(d,20,148,330,16,"Nearly dark 23:00 to 06:00 until touched",&lv_font_montserrat_12,MUTED);
  w.night=toggle(d,370,128,model.nightDim,C_NIGHT);
  settings_row(body,328,"Browser companion",model.wifiConnected?model.browserUrl:"Needs Wi-Fi",BROWSER);
  settings_row(body,400,"About this display",model.firmware,ABOUT);
  dock(SETTINGS);
}
void build_network_list();
void build_wifi() {
  title("Wi-Fi",SETTINGS);
  button(lv_scr_act(),336,14,128,44,LV_SYMBOL_REFRESH "  Scan",C_SCAN,CARD,INK,&lv_font_montserrat_14);
  w.message=wrap(text(lv_scr_act(),20,70,440,36,"Looking for 2.4 GHz networks...",&lv_font_montserrat_14,MUTED));
  w.network_list=scroller(16,110,448,240);
  button(lv_scr_act(),16,360,448,50,"Enter a network manually",PASSWORD,CARD,INK);
  build_network_list(); send(UiAction::ScanWifi);
  dock(SETTINGS);
}
void select_network(lv_event_t *event) {
  const auto index=static_cast<unsigned>(reinterpret_cast<uintptr_t>(lv_event_get_user_data(event)));
  if(index<model.wifiCount && index<12) { std::snprintf(chosen_ssid,sizeof(chosen_ssid),"%s",model.networks[index].ssid); show(PASSWORD); }
}
void build_network_list() {
  if(!w.network_list) return;
  lv_obj_clean(w.network_list);
  for(unsigned i=0;i<model.wifiCount && i<12;i++) {
    const WifiEntry &n=model.networks[i];
    lv_obj_t *o=panel(w.network_list,0,i*62,448,56,CARD,16);
    text(o,18,8,330,22,n.ssid,&lv_font_montserrat_16);
    char detail[48]; std::snprintf(detail,sizeof(detail),"%s \xE2\x80\xA2 %d dBm",n.secure?"Secured":"Open",n.rssi);
    text(o,18,32,330,16,detail,&lv_font_montserrat_12,MUTED);
    text(o,410,17,24,22,LV_SYMBOL_RIGHT,&lv_font_montserrat_16,FAINT);
    lv_obj_add_flag(o,LV_OBJ_FLAG_CLICKABLE); press_style(o,CARD);
    lv_obj_add_event_cb(o,select_network,LV_EVENT_CLICKED,reinterpret_cast<void *>(static_cast<uintptr_t>(i)));
  }
  if(!model.wifiCount) text(w.network_list,4,12,440,24,model.scanning?"Scanning...":"No networks found yet.",&lv_font_montserrat_16,MUTED);
}
void focus_input(lv_event_t *event) { if(w.keyboard) lv_keyboard_set_textarea(w.keyboard,lv_event_get_target(event)); }
lv_obj_t *input(int x,int y,int width,const char *value,const char *placeholder,int maxlen) {
  lv_obj_t *o=lv_textarea_create(lv_scr_act());
  lv_obj_set_pos(o,x,y); lv_obj_set_size(o,width,48);
  lv_textarea_set_one_line(o,true); lv_textarea_set_max_length(o,maxlen);
  lv_textarea_set_text(o,value); lv_textarea_set_placeholder_text(o,placeholder);
  lv_obj_set_style_text_font(o,&lv_font_montserrat_16,0); lv_obj_set_style_text_color(o,color(INK),0);
  lv_obj_set_style_text_color(o,color(FAINT),LV_PART_TEXTAREA_PLACEHOLDER);
  lv_obj_set_style_bg_color(o,color(CARD),0); lv_obj_set_style_border_color(o,color(LINE),0);
  lv_obj_set_style_border_width(o,1,0); lv_obj_set_style_radius(o,12,0); lv_obj_set_style_pad_all(o,12,0);
  lv_obj_set_style_border_color(o,color(AMBER),LV_STATE_FOCUSED);
  lv_obj_set_style_bg_color(o,color(AMBER),LV_PART_CURSOR); lv_obj_set_style_bg_opa(o,LV_OPA_COVER,LV_PART_CURSOR);
  lv_obj_add_event_cb(o,focus_input,LV_EVENT_FOCUSED,nullptr); lv_obj_add_event_cb(o,focus_input,LV_EVENT_CLICKED,nullptr);
  return o;
}
void submit_add() {
  if(w.add_input && lv_textarea_get_text(w.add_input)[0]) {
    hub_list_add(ListKind(house_tab-1),lv_textarea_get_text(w.add_input));
    lv_textarea_set_text(w.add_input,"");
    hub_get(*hub); shown_hub_rev=hub->revision;
    char buf[64]; std::snprintf(buf,sizeof buf,"Added. Add another or press " LV_SYMBOL_LEFT " to finish.");
    set(w.message,buf);
  }
}
void keyboard_event(lv_event_t *event) {
  if(lv_event_get_code(event)==LV_EVENT_CANCEL) show(page==PASSWORD?WIFI:page==ADD_ITEM?HOUSE:SETTINGS);
  else if(lv_event_get_code(event)==LV_EVENT_READY) {
    if(page==PASSWORD && w.connect_button) lv_event_send(w.connect_button,LV_EVENT_CLICKED,nullptr);
    else if(page==LOCATION && w.city && lv_textarea_get_text(w.city)[0]) { send(UiAction::SetLocation,lv_textarea_get_text(w.city)); show(DOOR); }
    else if(page==ADD_ITEM) submit_add();
  }
}
void keyboard(lv_obj_t *target,int y=236,int height=244) {
  w.keyboard=lv_keyboard_create(lv_scr_act());
  lv_obj_set_align(w.keyboard,LV_ALIGN_TOP_LEFT); lv_obj_set_pos(w.keyboard,0,y); lv_obj_set_size(w.keyboard,480,height);
  lv_keyboard_set_mode(w.keyboard,LV_KEYBOARD_MODE_TEXT_LOWER); lv_keyboard_set_textarea(w.keyboard,target);
  lv_keyboard_set_popovers(w.keyboard,false);
  lv_obj_set_style_bg_color(w.keyboard,color(BG),LV_PART_MAIN); lv_obj_set_style_border_width(w.keyboard,0,LV_PART_MAIN);
  lv_obj_set_style_pad_all(w.keyboard,6,LV_PART_MAIN); lv_obj_set_style_pad_row(w.keyboard,6,LV_PART_MAIN); lv_obj_set_style_pad_column(w.keyboard,5,LV_PART_MAIN);
  lv_obj_set_style_bg_color(w.keyboard,color(RAISED),LV_PART_ITEMS); lv_obj_set_style_text_color(w.keyboard,color(INK),LV_PART_ITEMS);
  lv_obj_set_style_bg_color(w.keyboard,color(LINE),LV_PART_ITEMS|LV_STATE_PRESSED);
  lv_obj_set_style_bg_color(w.keyboard,color(0x2B323D),LV_PART_ITEMS|LV_STATE_CHECKED);
  lv_obj_set_style_text_color(w.keyboard,color(INK),LV_PART_ITEMS|LV_STATE_CHECKED);
  lv_obj_set_style_text_font(w.keyboard,&lv_font_montserrat_18,LV_PART_ITEMS);
  lv_obj_set_style_radius(w.keyboard,8,LV_PART_ITEMS); lv_obj_set_style_border_width(w.keyboard,0,LV_PART_ITEMS); lv_obj_set_style_shadow_width(w.keyboard,0,LV_PART_ITEMS);
  lv_obj_add_event_cb(w.keyboard,keyboard_event,LV_EVENT_READY,nullptr); lv_obj_add_event_cb(w.keyboard,keyboard_event,LV_EVENT_CANCEL,nullptr);
}
void build_password() {
  title("Join network",WIFI);
  w.ssid=input(16,72,448,chosen_ssid,"Network name",32);
  w.password=input(16,128,330,"","Password",64);
  lv_textarea_set_password_mode(w.password,true); lv_textarea_set_password_show_time(w.password,0); password_visible=false;
  w.show=button(lv_scr_act(),354,128,110,48,"Show",C_SHOW_PASSWORD,CARD,INK);
  w.connect_button=button(lv_scr_act(),16,184,140,44,"Connect",C_CONNECT);
  w.message=wrap(text(lv_scr_act(),168,186,296,44,"Your password stays on this display.",&lv_font_montserrat_12,MUTED));
  keyboard(chosen_ssid[0]?w.password:w.ssid);
}
void build_location() {
  title("Weather location",SETTINGS);
  w.city=input(16,72,448,model.city,"City, country",47);
  button(lv_scr_act(),16,130,140,44,"Save",C_SAVE_LOCATION);
  w.message=wrap(text(lv_scr_act(),168,130,296,48,"Used for weather and as the commute start until you add your street.",&lv_font_montserrat_12,MUTED));
  keyboard(w.city);
}
void build_add() {
  title(house_tab==1?"Add to shopping":"Add a task",HOUSE);
  w.add_input=input(16,72,448,"",house_tab==1?"Milk, bread, batteries...":"Call the plumber...",HUB_TEXT-1);
  button(lv_scr_act(),16,130,140,44,"Add",C_ADD+1000);
  w.message=wrap(text(lv_scr_act(),168,128,296,48,"Press Enter to add. Items sync with the browser page.",&lv_font_montserrat_12,MUTED));
  keyboard(w.add_input);
}
void build_browser() {
  title("Browser companion",SETTINGS);
  wrap(text(lv_scr_act(),20,72,440,44,"On a phone or computer on the same Wi-Fi, open this address:",&lv_font_montserrat_16,MUTED));
  w.detail=wrap(text(lv_scr_act(),20,122,440,32,model.wifiConnected?model.browserUrl:"Connect to Wi-Fi first",&lv_font_montserrat_24,AMBER));
  lv_obj_t *p=panel(lv_scr_act(),16,170,448,120,CARD,22);
  spaced(text(p,20,16,400,16,"PAIRING CODE",&lv_font_montserrat_12,MUTED));
  w.code=centered(text(p,0,44,448,60,model.adminCode,&lv_font_montserrat_48));
  lv_obj_set_style_text_letter_space(w.code,8,0);
  wrap(text(lv_scr_act(),20,304,440,100,"The page uses this display's own HTTPS certificate, so the browser may ask you to trust it once. From there you can manage lists, bills, reminders, bin days, your commute, guest Wi-Fi and device names.",&lv_font_montserrat_14,MUTED));
  dock(SETTINGS);
}
void build_about() {
  title("About",SETTINGS);
  lv_obj_t *body=scroller(16,70,448,346);
  text(body,4,0,440,40,"Hearth Home",&lv_font_montserrat_32);
  text(body,4,42,440,20,"Door \xE2\x80\xA2 House \xE2\x80\xA2 Network",&lv_font_montserrat_14,AMBER);
  w.detail=wrap(text(body,4,76,440,150,"",&lv_font_montserrat_14));
  wrap(text(body,4,232,440,130,"Weather: Open-Meteo regional model. Routes: OSRM on OpenStreetMap data, no live traffic. Places: Nominatim. Speed: Cloudflare, measured by this display over Wi-Fi. Device discovery uses ARP on your local network only.",&lv_font_montserrat_12,MUTED));
  button(body,0,370,214,48,"Restart",C_REBOOT,CARD,INK);
  button(body,226,370,214,48,"Forget Wi-Fi",C_FORGET,RED_DIM,RED);
  dock(SETTINGS);
}
void build_welcome() {
  text(lv_scr_act(),32,36,300,20,"HEARTH HOME",&lv_font_montserrat_14,AMBER);
  lv_obj_set_style_text_letter_space(lv_obj_get_child(lv_scr_act(),0),3,0);
  wrap(text(lv_scr_act(),32,110,416,120,"Everything you\nneed at the door.",&lv_font_montserrat_40));
  wrap(text(lv_scr_act(),32,232,416,70,"Weather and what to bring, your drive, the household list and a watch over your internet. Connect Wi-Fi to begin.",&lv_font_montserrat_16,MUTED));
  button(lv_scr_act(),32,330,416,56,"Connect Wi-Fi",WIFI);
  button(lv_scr_act(),32,396,416,48,"Continue offline",C_EXPLORE,BG,MUTED);
}
void show(Page p) {
  if(w.list && (page==HOUSE) && p==HOUSE) list_scroll=lv_obj_get_scroll_y(w.list); else if(p!=page) list_scroll=0;
  page=p; w=Widgets{}; last_icon_code=-999;
  lv_obj_clean(lv_scr_act());
  lv_obj_set_style_bg_color(lv_scr_act(),color(BG),0); lv_obj_set_style_bg_opa(lv_scr_act(),LV_OPA_COVER,0);
  lv_obj_clear_flag(lv_scr_act(),LV_OBJ_FLAG_SCROLLABLE);
  if(hub) hub_get(*hub); if(net) netwatch_get(*net);
  shown_hub_rev=hub_revision(); shown_net_rev=netwatch_revision(); shown_day=model.today;
  switch(p) {
    case DOOR: build_door(); break; case HOUSE: build_house(); break; case NET: build_net(); break;
    case SETTINGS: build_settings(); break; case WIFI: build_wifi(); break; case PASSWORD: build_password(); break;
    case LOCATION: build_location(); break; case BROWSER: build_browser(); break; case ABOUT: build_about(); break;
    case WELCOME: build_welcome(); break; case DEVICES: build_devices(); break; case GUEST: build_guest(); break;
    case OUTAGES: build_outages(); break; case ADD_ITEM: build_add(); break; default: build_door(); break;
  }
  refresh();
}
void action(lv_event_t *event) {
  const int command=static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
  if(command>=0 && command<PAGE_COUNT) { if(command==PASSWORD) chosen_ssid[0]=0; show(static_cast<Page>(command)); return; }
  char value[8];
  switch(command) {
    case C_SCAN: send(UiAction::ScanWifi); set(w.message,"Looking for 2.4 GHz networks..."); break;
    case C_CONNECT:
      if(w.ssid && lv_textarea_get_text(w.ssid)[0]) {
        if(std::strlen(lv_textarea_get_text(w.ssid))>32 || std::strlen(lv_textarea_get_text(w.password))>63) { set(w.message,"Names allow 32 bytes and passwords 63."); break; }
        send(UiAction::ConnectWifi,lv_textarea_get_text(w.ssid),lv_textarea_get_text(w.password)); set(w.message,"Connecting to your router...");
      } else set(w.message,"Enter a network name first.");
      break;
    case C_SHOW_PASSWORD: password_visible=!password_visible; lv_textarea_set_password_mode(w.password,!password_visible);
      set(lv_obj_get_child(w.show,0),password_visible?"Hide":"Show"); break;
    case C_BRIGHTNESS: std::snprintf(value,sizeof value,"%d",(int)lv_slider_get_value(w.brightness)); send(UiAction::SetBrightness,value); break;
    case C_BRIGHTNESS+1000: std::snprintf(value,sizeof value,"%d%%",(int)lv_slider_get_value(w.brightness)); set(w.brightness_value,value); break;
    case C_ALWAYS_ON: model.alwaysOnDisplay=lv_obj_has_state(w.always_on,LV_STATE_CHECKED); send(UiAction::SetAlwaysOn,model.alwaysOnDisplay?"1":"0"); break;
    case C_NIGHT: model.nightDim=lv_obj_has_state(w.night,LV_STATE_CHECKED); send(UiAction::SetNightDim,model.nightDim?"1":"0"); break;
    case C_SAVE_LOCATION: if(w.city && lv_textarea_get_text(w.city)[0]) { send(UiAction::SetLocation,lv_textarea_get_text(w.city)); show(DOOR); } break;
    case C_EXPLORE: send(UiAction::ExploreOffline); show(DOOR); break;
    case C_FORGET: send(UiAction::ForgetWifi); show(WIFI); break;
    case C_REBOOT: send(UiAction::Reboot); break;
    case C_TAB_DUE: case C_TAB_SHOP: case C_TAB_TODO: house_tab=command-C_TAB_DUE; list_scroll=0; show(HOUSE); break;
    case C_ADD: show(ADD_ITEM); break;
    case C_ADD+1000: submit_add(); break;
    case C_CLEAR_DONE: hub_list_clear_done(ListKind(house_tab-1)); refresh(); break;
    case C_SPEED: if(!net->speedRunning) { netwatch_request_speedtest(); set(w.speed,"Testing"); set(w.speed_note,"About 15 seconds"); } break;
    case C_NETSCAN: netwatch_request_scan(); break;
    case C_ACK_ALL: netwatch_ack_all(); refresh(); break;
    case C_COMMUTE: send(UiAction::RefreshCommute); set(w.commute_note,"Refreshing the route..."); break;
  }
}
void door_values() {
  char buf[120];
  set(w.clock,model.timeSynced?model.clock:"--:--");
  set(w.date,model.timeSynced?model.date:"Waiting for network time");
  weather_glyph(model.weatherValid?model.weatherCode:-1);
  if(model.weatherValid) {
    std::snprintf(buf,sizeof buf,"%d\xC2\xB0",(int)lroundf(model.temperature)); set(w.temp,buf);
    const float rain=std::isnan(model.rainNext6h)?model.forecast[0].rain:model.rainNext6h;
    if(!std::isnan(rain) && rain>=20) std::snprintf(buf,sizeof buf,"%s \xE2\x80\xA2 feels %d\xC2\xB0 \xE2\x80\xA2 %d%% rain",condition(model.weatherCode),(int)lroundf(model.feelsLike),(int)lroundf(rain));
    else std::snprintf(buf,sizeof buf,"%s \xE2\x80\xA2 feels %d\xC2\xB0",condition(model.weatherCode),(int)lroundf(model.feelsLike));
    set(w.feels,buf);
  } else { set(w.temp,"--"); set(w.feels,model.internetAvailable?"Fetching weather":""); }
  // Advice chips: rebuilt only when the set changes.
  static char last[160]; Advice a[3]; const int n=advice(a,3); char key[160]="";
  for(int i=0;i<n;i++) { std::strncat(key,a[i].text,sizeof key-std::strlen(key)-2); std::strcat(key,"|"); }
  if(w.chips && (std::strcmp(key,last)!=0 || lv_obj_get_child_cnt(w.chips)==0)) {
    std::snprintf(last,sizeof last,"%s",key); lv_obj_clean(w.chips); int x=0;
    for(int i=0;i<n;i++) { lv_obj_t *p=pill(w.chips,x,0,a[i].text,a[i].bg,a[i].fg,&lv_font_montserrat_14,34); lv_obj_update_layout(p); x+=lv_obj_get_width(p)+8; }
  }
  // Commute
  const auto &c=model.commute;
  std::snprintf(buf,sizeof buf,"DRIVE TO %s",c.destination[0]?c.destination:"WORK");
  for(char *p=buf;*p;++p) if(*p>='a'&&*p<='z') *p-=32;
  set(w.commute_title,buf);
  if(c.valid) {
    if(c.minutes>=60) std::snprintf(buf,sizeof buf,"%ld h %02ld",(long)c.minutes/60,(long)c.minutes%60); else std::snprintf(buf,sizeof buf,"%ld min",(long)c.minutes);
    set(w.commute_time,buf);
    std::snprintf(buf,sizeof buf,"%.0f km",c.km); set(w.commute_km,buf);
    if(model.timeSynced && model.hour>=0) {
      // Arrival if leaving now, plus freshness.
      int arrive=(model.hour*60+model.minute+c.minutes)%1440; char age[24];
      if(c.ageMinutes<0 || c.ageMinutes>60) std::snprintf(age,sizeof age,"saved route"); else if(c.ageMinutes==0) std::snprintf(age,sizeof age,"just updated"); else std::snprintf(age,sizeof age,"%ld min old",(long)c.ageMinutes);
      std::snprintf(buf,sizeof buf,"Arrive ~%02d:%02d if you leave now\nTypical drive, no live traffic \xE2\x80\xA2 %s",arrive/60,arrive%60,age);
    } else std::snprintf(buf,sizeof buf,"Typical drive, no live traffic");
    set(w.commute_note,buf);
  } else {
    set(w.commute_time,"--"); set(w.commute_km,"");
    set(w.commute_note,c.error[0]?c.error:(model.internetAvailable?"Finding the route...":"Needs internet"));
  }
  door_status();
}
void refresh() {
  if(hub) { const uint32_t r=hub_revision(); if(r!=shown_hub_rev) { hub_get(*hub);
      if(page==HOUSE || page==DOOR) { show(page); return; } shown_hub_rev=r; } }
  if(net) { const uint32_t r=netwatch_revision(); if(r!=shown_net_rev) { netwatch_get(*net);
      if(page==DEVICES || page==OUTAGES || (page==GUEST)) { shown_net_rev=r; if(page!=GUEST) { show(page); return; } }
      shown_net_rev=r; } }
  if(model.today!=shown_day && (page==HOUSE)) { show(page); return; }
  switch(page) {
    case DOOR: door_values(); break;
    case NET: net_values(); break;
    case WIFI: {
      static uint32_t hash=0; uint32_t h=model.wifiCount*31+model.scanning;
      for(unsigned i=0;i<model.wifiCount;i++) for(const char *p=model.networks[i].ssid;*p;++p) h=h*33+*p;
      if(h!=hash) { hash=h; build_network_list(); }
      set(w.message,model.message); break;
    }
    case PASSWORD: if(model.wifiConnected && w.ssid && std::strcmp(model.ssid,lv_textarea_get_text(w.ssid))==0) { show(DOOR); return; }
      if(std::strstr(model.message,"Router")||std::strstr(model.message,"Connect")) set(w.message,model.message); break;
    case BROWSER: set(w.detail,model.wifiConnected?model.browserUrl:"Connect to Wi-Fi first"); set(w.code,model.adminCode); break;
    case ABOUT: {
      char buf[400]; std::snprintf(buf,sizeof buf,"Firmware  %s\nAddress   %s\nWi-Fi     %s \xE2\x80\xA2 %d dBm\nUptime    %lu min\nMemory    %lu KB free (min %lu KB)\nPSRAM     %lu MB\nStatus    %s",
        model.firmware,model.ip[0]?model.ip:"-",model.ssid[0]?model.ssid:"-",model.rssi,(unsigned long)model.uptimeSeconds/60,(unsigned long)model.freeHeap/1024,(unsigned long)model.minimumHeap/1024,(unsigned long)model.psramBytes/1048576,model.message);
      set(w.detail,buf); break;
    }
    default: break;
  }
}
} // namespace

void ui_init(UiActionCallback callback) {
  dispatch=callback;
  hub=static_cast<HubSnapshot*>(std::calloc(1,sizeof(HubSnapshot)));
  net=static_cast<NetSnapshot*>(std::calloc(1,sizeof(NetSnapshot)));
  if(net) { net->speedMbps=NAN; net->uptime24=net->uptime7d=NAN; net->latencyMs=-1; std::memset(net->hourly,255,sizeof net->hourly); }
  if(hub) hub->today=-1;
  show(WELCOME);
}
void ui_update(const UiSnapshot &snapshot) {
  model=snapshot;
  if(first_snapshot) { first_snapshot=false; if(!model.setupRequired) { show(DOOR); return; } }
  refresh();
}
void ui_show_page(int target) { if(target>=0 && target<PAGE_COUNT) show(static_cast<Page>(target)); }
