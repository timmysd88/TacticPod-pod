#include "reset_markers.h"
#include <string.h>

namespace ResetMarkers {
namespace {
constexpr uint32_t Prepared=0x31504d52,Committed=0x31434d52;
bool blank(const uint8_t* p,unsigned n){while(n--)if(*p++!=255)return false;return true;}
bool range(uint32_t first){return first && first<=0xfffffffeU-(RangeSize-1);}
}
void Store::fail(const char* message){problem=message;outcome=Result::Fault;}
void Store::begin(Tcb3::Port p,uint32_t now){
  port=p;markers[0]=Marker{};markers[1]=Marker{};
  first=generation=nextGeneration=address=offset=slot=active=0;started=now;
  phase=Phase::Read;outcome=Result::Working;problem=nullptr;sectorBlank=true;
  if(!port.read || !port.status)fail("marker read port unavailable");
}
bool Store::idle(uint32_t now,unsigned timeout){
  const int status=port.status(port.context);
  if(status<0 || status==255 || (status&2)){fail("marker flash status");return false;}
  if(status&1){if(uint32_t(now-started)>=timeout)fail("marker flash timeout");return false;}
  return true;
}
bool Store::parse(bool commit){
  auto& m=markers[slot];
  if(blank(page,sizeof(page)))return true;
  if(!Tcb3::validPage(page) || Tcb3::get(page)!=(commit?Committed:Prepared) ||
     Tcb3::get(page+4)!=1 || !range(Tcb3::get(page+8)) ||
     Tcb3::get(page+12)!=RangeSize || Tcb3::get(page+16)>=RangeSize ||
     (Tcb3::get(page+16)&1)!=slot || !blank(page+20,228)){
    fail("invalid marker page");return false;
  }
  if(commit){
    if(!m.present || m.first!=Tcb3::get(page+8) || m.generation!=Tcb3::get(page+16)){
      fail("marker commit does not match preparation");return false;
    }
    m.committed=true;
  }else{m.present=true;m.first=Tcb3::get(page+8);m.generation=Tcb3::get(page+16);}
  return true;
}
void Store::ready(){
  outcome=generation==RangeSize-1?Result::Exhausted:Result::Ready;
}
void Store::select(){
  const auto& a=markers[0];const auto& b=markers[1];
  if(!a.committed && !b.committed){
    if(a.present || b.present)fail("no committed marker authority");
    else outcome=Result::Uninitialized;
    return;
  }
  if(a.present && b.present &&
     (a.first!=b.first || (a.generation>b.generation?a.generation-b.generation:b.generation-a.generation)!=1)){
    fail("ambiguous marker generations");return;
  }
  active=b.committed && (!a.committed || b.generation>a.generation)?1:0;
  const auto& authority=markers[active];const auto& other=markers[1-active];
  if(other.present && !other.committed && other.generation!=authority.generation+1){
    fail("unexpected uncommitted marker");return;
  }
  first=authority.first;generation=authority.generation;ready();
}
void Store::encode(bool commit,uint32_t value){
  memset(page,255,sizeof(page));
  Tcb3::put(page,commit?Committed:Prepared);Tcb3::put(page+4,1);
  Tcb3::put(page+8,first);Tcb3::put(page+12,RangeSize);Tcb3::put(page+16,value);
  Tcb3::put(page+248,~Tcb3::crc32(page,248));Tcb3::put(page+252,0xc0dec0deU);
}
bool Store::advance(uint32_t now){
  if(outcome!=Result::Ready)return false;
  if(!port.program || !port.erase){fail("marker write port unavailable");return false;}
  slot=1-active;address=slot*Tcb3::Sector;offset=0;started=now;
  nextGeneration=generation+1;
  outcome=Result::Working;phase=Phase::Erase;return true;
}
bool Store::provision(Tcb3::Port p,uint32_t initial,bool authorised,uint32_t now){
  if(!authorised || !range(initial) || !p.read || !p.status || !p.program || !p.erase)
    return false;
  port=p;
  first=initial;generation=0;nextGeneration=0;slot=active=0;address=0;offset=0;started=now;
  outcome=Result::Working;phase=Phase::Erase;return true;
}
void Store::update(uint32_t now){
  if(outcome!=Result::Working)return;
  if(!idle(now,phase==Phase::EraseWait?3000:1000))return;
  if(phase==Phase::Read){
    if(!port.read(port.context,address+offset,scratch,sizeof(scratch))){fail("marker read failed");return;}
    sectorBlank=sectorBlank && blank(scratch,sizeof(scratch));
    if(offset<2*Tcb3::Page){
      memcpy(page+offset%Tcb3::Page,scratch,sizeof(scratch));
      if((offset+64)%Tcb3::Page==0 && !parse(offset>=Tcb3::Page))return;
    }else if(!blank(scratch,sizeof(scratch))){fail("unexpected marker sector contents");return;}
    offset+=64;
    if(offset==Tcb3::Sector){
      if(!markers[slot].present && !sectorBlank){fail("marker sector without preparation");return;}
      if(++slot==2){select();return;}
      address=Tcb3::Sector;offset=0;sectorBlank=true;
    }
    return;
  }
  if(phase==Phase::Erase){
    // Always re-erase the inactive sector, including after an interrupted erase.
    if(!port.erase(port.context,address)){fail("marker erase rejected");return;}
    started=now;phase=Phase::EraseWait;return;
  }
  if(phase==Phase::EraseWait){offset=0;phase=Phase::Blank;return;}
  if(phase==Phase::Blank){
    if(!port.read(port.context,address+offset,scratch,sizeof(scratch)) || !blank(scratch,sizeof(scratch))){
      fail("marker erase verification failed");return;
    }
    offset+=64;        if(offset==Tcb3::Sector){encode(false,nextGeneration);phase=Phase::Prepare;}return;
  }
  if(phase==Phase::Prepare || phase==Phase::Commit){
    const bool commit=phase==Phase::Commit;
    if(!port.program(port.context,address+(commit?Tcb3::Page:0),page,sizeof(page))){
      fail("marker program rejected");return;
    }
    started=now;phase=commit?Phase::CommitWait:Phase::PrepareWait;return;
  }
  if(phase==Phase::PrepareWait || phase==Phase::CommitWait){
    offset=0;phase=phase==Phase::PrepareWait?Phase::VerifyPrepare:Phase::VerifyCommit;return;
  }
  const bool commit=phase==Phase::VerifyCommit;
  if(!port.read(port.context,address+(commit?Tcb3::Page:0)+offset,scratch,sizeof(scratch)) ||
     memcmp(scratch,page+offset,sizeof(scratch))){fail("marker program verification failed");return;}
  offset+=64;if(offset<Tcb3::Page)return;
  if(!commit){encode(true,nextGeneration);phase=Phase::Commit;return;}
  // The predecessor remains intact until it is the inactive sector of a later advance.
  generation=nextGeneration;active=slot;ready();
}
}
