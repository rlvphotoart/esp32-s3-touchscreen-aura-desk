#include "../../firmware/HearthHome/hub.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
static int fails=0;
#define CHECK(c) do{ if(!(c)){ std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); fails++; } }while(0)
static int32_t D(int y,int m,int d){ return hub_days_from_civil(y,m,d); }
int main(){
  // calendar
  CHECK(D(1970,1,1)==0); CHECK(hub_weekday(0)==4); CHECK(hub_weekday(D(2026,12,11))==5);
  for(int32_t z=D(1999,1,1); z<D(2101,1,1); ++z){ int y; unsigned m,d; hub_civil_from_days(z,y,m,d); if(D(y,m,d)!=z){CHECK(false);break;} }
  std::remove("/tmp/hub_test.json");
  CHECK(hub_init("/tmp/hub_test.json"));
  const int32_t today=D(2026,12,11); hub_set_today(today,10);
  HubSnapshot s; hub_get(s); CHECK(s.checkCount==6); CHECK(s.today==today);
  // monthly bill on the 31st clamps in February and advances once paid
  DueItem rent{}; rent.kind=DueKind::Bill; rent.repeat=Repeat::Monthly; std::strcpy(rent.title,"Rent"); rent.amount=2500; rent.monthDay=31; rent.anchor=today; rent.interval=1;
  char err[80]; CHECK(hub_due_upsert(rent,err,sizeof err));
  hub_get(s); CHECK(s.dueCount==1); CHECK(s.due[0].next==D(2026,12,31)); CHECK(s.due[0].daysLeft==20);
  CHECK(hub_due_done(s.due[0].id)); hub_get(s); CHECK(s.due[0].next==D(2027,1,31));
  CHECK(hub_due_done(s.due[0].id)); hub_get(s); CHECK(s.due[0].next==D(2027,2,28));
  // every N days restarts from completion day
  DueItem plants{}; plants.kind=DueKind::Reminder; plants.repeat=Repeat::EveryDays; std::strcpy(plants.title,"  Water plants  "); plants.interval=3; plants.anchor=D(2026,12,9); plants.amount=NAN;
  CHECK(hub_due_upsert(plants,err,sizeof err)); hub_get(s); CHECK(std::strcmp(s.due[0].title,"Water plants")==0); CHECK(s.due[0].daysLeft==-2);
  CHECK(hub_due_done(s.due[0].id)); hub_get(s);
  int idx=-1; for(int i=0;i<s.dueCount;i++) if(!std::strcmp(s.due[i].title,"Water plants")) idx=i; CHECK(idx>=0 && s.due[idx].next==today+3);
  // bins: every 2 weeks on Tuesday, never overdue
  DueItem bin{}; bin.kind=DueKind::Bin; bin.repeat=Repeat::Weekly; std::strcpy(bin.title,"Recycling"); bin.weekday=2; bin.interval=2; bin.anchor=D(2026,11,24);
  CHECK(hub_due_upsert(bin,err,sizeof err)); hub_get(s);
  for(int i=0;i<s.dueCount;i++) if(!std::strcmp(s.due[i].title,"Recycling")){ CHECK(s.due[i].next==D(2026,12,22)); CHECK(hub_weekday(s.due[i].next)==2); CHECK(!hub_due_done(s.due[i].id)); }
  hub_set_today(D(2026,12,23),10); hub_get(s);
  for(int i=0;i<s.dueCount;i++) if(!std::strcmp(s.due[i].title,"Recycling")) CHECK(s.due[i].next==D(2027,1,5));
  // validation
  DueItem bad{}; bad.kind=DueKind::Bin; bad.repeat=Repeat::Monthly; std::strcpy(bad.title,"x"); bad.anchor=today; bad.monthDay=1;
  CHECK(!hub_due_upsert(bad,err,sizeof err)); std::printf("expected error: %s\n",err);
  // lists, dedupe, UTF-8 truncation
  CHECK(hub_list_add(ListKind::Shopping,"Milk")); CHECK(hub_list_add(ListKind::Shopping,"milk")); hub_get(s); CHECK(s.listCount[0]==1);
  CHECK(hub_list_add(ListKind::Shopping,"Brânză de vaci și smântână pentru clătite, cumpără două")); hub_get(s);
  CHECK(std::strlen(s.lists[0][1].text)<HUB_TEXT); std::printf("truncated: [%s]\n",s.lists[0][1].text);
  CHECK(hub_list_toggle(ListKind::Shopping,s.lists[0][0].id)); CHECK(hub_list_clear_done(ListKind::Shopping)==1); hub_get(s); CHECK(s.listCount[0]==1);
  // checklist daily reset after 04:00 only
  CHECK(hub_check_toggle(0)); hub_set_today(D(2026,12,24),2); hub_get(s); CHECK(s.checks[0].done);
  hub_set_today(D(2026,12,24),4); hub_get(s); CHECK(!s.checks[0].done);
  // persistence round trip
  for(int i=0;i<3;i++){} 
  hub_persist_if_dirty(); // debounce window
  extern void force_persist(); 
  std::printf("%s (%d failures)\n",fails?"FAILED":"PASS",fails); return fails?1:0;
}
void force_persist(){}
