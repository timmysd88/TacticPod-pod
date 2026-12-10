#include "recording_storage_authority.h"
#include <string.h>

namespace RecordingStorage {
namespace {
constexpr uint32_t BeginMagic=0x31464e49,CompleteMagic=0x31444e49;
bool blank(const uint8_t* p,unsigned n){while(n--)if(*p++!=255)return false;return true;}
bool validRecord(const uint8_t* p,uint32_t magic){
  return Tcb3::validPage(p) && Tcb3::get(p)==magic && Tcb3::get(p+4)==1 &&
    Tcb3::get(p+20)==ResetMarkers::RangeSize && blank(p+24,224);
}
}
void Authority::fail(State state,const char* why){current=state;problem=why;}
bool Authority::readPage(uint32_t address,uint8_t* out){
  for(unsigned i=0;i<Tcb3::Page;i+=64)
    if(!port.read(port.context,address+i,out+i,64))return false;
  return true;
}
void Authority::begin(Tcb3::Port p,uint32_t now,uint64_t deviceUid){
  port=p;uid=deviceUid;recordUid=0;first=started=0;index=offset=0;
  memset(kinds,Blank,sizeof(kinds));mismatch=hasComplete=false;
  problem=nullptr;phase=Phase::Transaction;current=State::Checking;
  if(!port.read || !port.status || !uid){fail(State::Fault,"storage authority port or identity unavailable");return;}
  markers=ResetMarkers::Store{};
  started=now;
}
void Authority::classifyTransaction(){
  bool allBlank=true;
  for(unsigned i=0;i<16;++i)allBlank=allBlank && kinds[i]==Blank;
  if(allBlank){phase=Phase::LegacyProbe;index=0;return;}

  if(kinds[0]==LegacyHeader){
    for(unsigned i=1;i<16;++i)
      if(kinds[i]==Begin || kinds[i]==Complete || kinds[i]==TransactionCorrupt){
        fail(State::Ambiguous,"provisioning record follows legacy data");return;
      }
    fail(State::Legacy,"legacy recording storage");return;
  }

  if(kinds[0]!=Begin){
    if(kinds[0]==Blank && (kinds[1]==LegacyHeader)){
      fail(State::Legacy,"legacy recording storage");return;
    }
    if(kinds[0]==Corrupt || kinds[0]==Complete || kinds[0]==Blank){
      fail(State::Ambiguous,"invalid or incomplete provisioning record");return;
    }
  }

  bool sawBlank=false;
  for(unsigned i=1;i<16;++i){
    if(kinds[i]==Begin){fail(State::Ambiguous,"duplicate provisioning BEGIN");return;}
    if(kinds[i]==Complete){
      if(sawBlank){fail(State::Ambiguous,"gap before provisioning COMPLETE");return;}
      hasComplete=true;
      if(i+1<16){
        for(unsigned j=i+1;j<16;++j)
          if(kinds[j]!=Blank){fail(State::Ambiguous,"data after provisioning COMPLETE");return;}
      }
      break;
    }
    sawBlank=sawBlank||kinds[i]==Blank;
  }
  if(kinds[0]!=Begin){fail(State::Ambiguous,"missing provisioning BEGIN");return;}
  if(mismatch){fail(State::Ambiguous,"provisioning identity or epoch range mismatch");return;}
  if(!hasComplete){fail(State::Interrupted,"provisioning transaction incomplete");return;}
  phase=Phase::Markers;index=0;markers.begin(port,started);
}
void Authority::classifyMarkers(){
  const ResetMarkers::Result result=markers.result();
  if(result==ResetMarkers::Result::Working)return;
  if(result==ResetMarkers::Result::Fault){
    fail(State::Ambiguous,markers.error()?markers.error():"invalid reset marker metadata");return;
  }
  if(result==ResetMarkers::Result::Uninitialized){
    if(hasComplete)fail(State::Ambiguous,"COMPLETE provisioning record has no reset markers");
    else fail(State::Unprovisioned,"recording storage is not provisioned");
    return;
  }
  if(!hasComplete){
    fail(State::Ambiguous,"reset markers exist without a permanent provisioning record");return;
  }
  if(markers.firstEpoch()!=first || markers.epoch()<first ||
     markers.epoch()-first>=ResetMarkers::RangeSize){
    fail(State::Ambiguous,"reset marker range disagrees with provisioning record");return;
  }
  if(result==ResetMarkers::Result::Exhausted)
    fail(State::Exhausted,"provisioned reset epoch range exhausted");
  else current=State::Provisioned;
}
void Authority::update(uint32_t now){
  if(current!=State::Checking)return;
  const int status=port.status(port.context);
  if(status<0 || status==255 || (status&3)){
    fail(State::Fault,"flash busy or invalid during storage authority check");return;
  }
  if(phase==Phase::Transaction){
    if(index>=16){classifyTransaction();return;}
    if(!readPage(TransactionAddress+index*Tcb3::Page,page)){
      fail(State::Fault,"provisioning transaction read failed");return;
    }
    PageKind kind=Corrupt;
    if(blank(page,sizeof(page)))kind=Blank;
    else if(validRecord(page,BeginMagic) || validRecord(page,CompleteMagic)){
      kind=Tcb3::get(page)==BeginMagic?Begin:Complete;
      const uint64_t pageUid=uint64_t(Tcb3::get(page+8))|(uint64_t(Tcb3::get(page+12))<<32);
      if(kind==Begin){
        if(index!=0){kind=Corrupt;}
        else{recordUid=pageUid;first=Tcb3::get(page+16);}
      }else if(index==0){kind=Corrupt;}
      else if(pageUid!=recordUid || Tcb3::get(page+16)!=first){kind=Corrupt;}
      if(pageUid!=uid || (kind==Begin && Tcb3::get(page+20)!=ResetMarkers::RangeSize))
        mismatch=true;
    }else if(Tcb3::get(page)==BeginMagic || Tcb3::get(page)==CompleteMagic)
      kind=TransactionCorrupt;
    else if(index==0 && (Tcb3::get(page)==Tcb3::Header ||
                           Tcb3::get(page)==0x31485054 || Tcb3::get(page)==0x32485054))
      kind=LegacyHeader;
    kinds[index++]=kind;
    return;
  }
  if(phase==Phase::LegacyProbe){
    if(!readPage(index*Tcb3::Sector,page)){fail(State::Fault,"legacy storage probe failed");return;}
    const uint32_t magic=Tcb3::get(page);
    if(magic==0x31504d52 || magic==0x31434d52){
      phase=Phase::Markers;index=0;markers.begin(port,now);return;
    }
    if(magic==Tcb3::ResetMagic || magic==Tcb3::Header ||
       magic==0x31485054 || magic==0x32485054){
      fail(State::Legacy,"legacy recording storage");return;
    }
    if(index++==0)return;
    phase=Phase::Markers;index=0;markers.begin(port,now);return;
  }
  markers.update(now);
  if(markers.result()!=ResetMarkers::Result::Working)classifyMarkers();
}
}
