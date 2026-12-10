#include "recording_storage_init.h"
#include <string.h>

namespace RecordingStorageInit {
namespace {
constexpr uint32_t BeginMagic=0x31464e49,CompleteMagic=0x31444e49;
constexpr uint32_t MarkerPrepare=0x31504d52,MarkerCommit=0x31434d52;
constexpr uint32_t RecordingEnd=Tcb3::End;
enum Kind:uint8_t {Blank,Begin,Complete,Invalid};
bool blank(const uint8_t* p,unsigned n){while(n--)if(*p++!=255)return false;return true;}
bool validPage(const uint8_t* p,uint32_t magic){
  return Tcb3::validPage(p) && Tcb3::get(p)==magic && Tcb3::get(p+4)==1 &&
    Tcb3::get(p+20)==ResetMarkers::RangeSize && blank(p+32,216);
}
}
void Engine::fail(const char* message){problem=message;outcome=Result::Fault;}
bool Engine::idle(uint32_t now,unsigned timeout){
  const int status=port.status(port.context);
  if(status<0 || status==255 || (status&2)){fail("initialization flash status");return false;}
  if(status&1){if(timeout && uint32_t(now-nowStarted)>=timeout)fail("initialization flash timeout");return false;}
  return true;
}
bool Engine::readPage(uint32_t at,uint8_t* out){
  for(unsigned i=0;i<Tcb3::Page;i+=64)
    if(!port.read(port.context,at+i,out+i,64))return false;
  return true;
}
void Engine::makeRecord(bool complete){
  memset(page,255,sizeof(page));Tcb3::put(page,complete?CompleteMagic:BeginMagic);
  Tcb3::put(page+4,1);Tcb3::put(page+8,uid,8);Tcb3::put(page+16,first);
  Tcb3::put(page+20,ResetMarkers::RangeSize);Tcb3::put(page+248,~Tcb3::crc32(page,248));
  Tcb3::put(page+252,0xc0dec0deU);
}
void Engine::begin(Tcb3::Port p,uint32_t now,bool authorised,bool operationIdle,uint64_t deviceUid,
                   uint64_t confirmedUid,uint32_t initial,bool explicitRecovery){
  port=p;uid=deviceUid;first=initial;nowStarted=now;sector=offset=erased=0;
  problem=nullptr;phase=Phase::Inspect;recoveryRequested=explicitRecovery;
  mismatch=tornBegin=fenceErase=justErased=false;index=recordPage=nextPage=0;
  memset(kind,0,sizeof(kind));
  outcome=Result::Working;
  if(!port.read || !port.status || !port.program || !port.erase){fail("initialization port unavailable");return;}
  if(!authorised){outcome=Result::Unauthorised;problem="explicit authorization required";return;}
  if(!operationIdle){outcome=Result::Busy;problem="recording or download operation active";return;}
  if(!deviceUid || deviceUid!=confirmedUid){outcome=Result::IdentityMismatch;problem="confirmed device identity mismatch";return;}
  if(!initial || initial>0xfffffffeU-(ResetMarkers::RangeSize-1)){
    outcome=Result::InvalidRange;problem="invalid provisioned epoch range";return;
  }
}
void Engine::decide(){
  bool complete=false,junk=false;
  for(unsigned i=0;i<16;i++){
    junk=junk||kind[i]!=Blank;
    if(i && kind[i]==Begin){fail("ambiguous initialization record");return;}
    complete=complete||(i && kind[i]==Complete);
  }
  if(kind[0]==Complete || (complete && kind[0]!=Begin)){fail("ambiguous initialization record");return;}
  if(kind[0]==Begin){
    unsigned firstBlank=16;
    for(unsigned i=0;i<16;i++)if(kind[i]==Blank){firstBlank=i;break;}
    for(unsigned i=firstBlank;i<16;i++)
      if(kind[i]!=Blank){fail("ambiguous initialization record");return;}
    if(complete){outcome=Result::AlreadyProvisioned;problem="recording storage already provisioned";return;}
    if(mismatch){fail("initialization range or device mismatch");return;}
    if(!recoveryRequested){fail("explicit recovery required");return;}
    if(firstBlank==16){fail("initialization record exhausted");return;}
    nextPage=firstBlank;sector=0;offset=0;phase=Phase::Scan;return;
  }
  // No durable BEGIN: nothing destructive has happened, so this is a fresh provisioning.
  // Any other contents of sector 2 (legacy recording data, a torn BEGIN) are erased first.
  tornBegin=junk;index=0;phase=Phase::MarkerScan;
}void Engine::update(uint32_t now){
  if(outcome!=Result::Working)return;
  const bool waiting=phase==Phase::EraseWait || phase==Phase::RecordWait;
  if(!idle(now,waiting?3000:0))return;
  if(phase==Phase::Inspect){
    if(!readPage(FenceSector+index*Tcb3::Page,page)){fail("initialization record read failed");return;}
    uint8_t k=Invalid;
    if(blank(page,sizeof(page)))k=Blank;
    else if(validPage(page,BeginMagic) || validPage(page,CompleteMagic)){
      k=Tcb3::get(page)==BeginMagic?Begin:Complete;
      if(Tcb3::get(page+8)!=uint32_t(uid) || Tcb3::get(page+12)!=uint32_t(uid>>32) ||
         Tcb3::get(page+16)!=first)mismatch=true;
    }
    kind[index]=k;
    if(++index==16)decide();
    return;
  }
  if(phase==Phase::MarkerScan){
    // Any marker-page magic means the reset namespace may already hold committed epochs.
    if(!readPage((index/2)*Tcb3::Sector+(index%2)*Tcb3::Page,page)){fail("marker namespace read failed");return;}
    const uint32_t magic=Tcb3::get(page);
    if(magic==MarkerPrepare || magic==MarkerCommit){
      outcome=Result::AlreadyProvisioned;problem="recording storage already provisioned";return;
    }
    if(++index<4)return;
    if(tornBegin){sector=FenceSector;offset=0;fenceErase=true;phase=Phase::Erase;return;}
    makeRecord(false);recordPage=0;phase=Phase::RecordWrite;return;
  }
  if(phase==Phase::Scan){
    if(!fenceErase && sector==FenceSector){sector+=Tcb3::Sector;return;}
    if(!fenceErase && sector>=RecordingEnd){
      markers=ResetMarkers::Store{};
      if(!markers.provision(port,first,true,now)){fail("initial marker provisioning rejected");return;}
      phase=Phase::Provision;return;
    }
    if(!port.read(port.context,sector+offset,scratch,64)){fail("initialization scan read failed");return;}
    if(!blank(scratch,64)){
      if(justErased){fail("blank verification failed");return;}
      phase=Phase::Erase;return;
    }
    offset+=64;
    if(offset==Tcb3::Sector){
      offset=0;justErased=false;
      if(fenceErase){fenceErase=false;makeRecord(false);recordPage=0;phase=Phase::RecordWrite;}
      else sector+=Tcb3::Sector;
    }
    return;
  }
  if(phase==Phase::Erase){
    if(!port.erase(port.context,sector)){fail("initialization erase rejected");return;}
    if(!fenceErase)++erased;
    nowStarted=now;phase=Phase::EraseWait;return;
  }
  if(phase==Phase::EraseWait){offset=0;justErased=true;phase=Phase::Scan;return;}
  if(phase==Phase::RecordWrite){
    if(!port.program(port.context,FenceSector+recordPage*Tcb3::Page,page,Tcb3::Page)){
      fail("initialization record program rejected");return;
    }
    nowStarted=now;phase=Phase::RecordWait;return;
  }
  if(phase==Phase::RecordWait){offset=0;phase=Phase::RecordVerify;return;}
  if(phase==Phase::RecordVerify){
    if(!port.read(port.context,FenceSector+recordPage*Tcb3::Page+offset,scratch,64) ||
       memcmp(scratch,page+offset,64)){fail("initialization record verification failed");return;}
    offset+=64;if(offset<Tcb3::Page)return;
    if(recordPage==0){sector=0;offset=0;justErased=false;fenceErase=false;nextPage=1;phase=Phase::Scan;}
    else{outcome=Result::Complete;problem=nullptr;}
    return;
  }
  if(phase==Phase::Provision || phase==Phase::VerifyMarker){
    markers.update(now);
    if(markers.result()==ResetMarkers::Result::Working)return;
    if(markers.result()!=ResetMarkers::Result::Ready){fail(markers.error()?markers.error():"marker verification failed");return;}
    if(markers.epoch()!=first){fail("initial marker epoch mismatch");return;}
    if(phase==Phase::Provision){markers.begin(port,now);phase=Phase::VerifyMarker;return;}
    makeRecord(true);recordPage=nextPage;offset=0;phase=Phase::RecordWrite;
  }
}
}
