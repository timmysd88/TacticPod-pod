#include "../tcb3/harness.cpp"
#include "../../src/recording_storage_init.cpp"
#include "../../src/reset_markers.cpp"

RecordingStorageInit::Engine initializer;
uint64_t requestedUid=0x0123456789abcdefULL,confirmedUid=0x0123456789abcdefULL;
uint32_t requestedEpoch=0x12345000,initInfo[4]{};
char initErrorText[96]{};
extern "C" unsigned initBegin(unsigned flags){
  init(0);initializer=RecordingStorageInit::Engine{};
  initializer.begin(model,nowMs,(flags&1)!=0,(flags&4)!=0,requestedUid,confirmedUid,
                    requestedEpoch,(flags&2)!=0);
  return unsigned(initializer.result());
}
uint32_t cutAfterOps=0;
extern "C" unsigned initTick(unsigned ticks){
  // cutAfterOps simulates power loss immediately after the Nth program/erase completes.
  while(ticks-- && initializer.result()==RecordingStorageInit::Result::Working){
    initializer.update(++nowMs);
    if(cutAfterOps && programs+eraseCalls>=cutAfterOps)break;
  }
  initInfo[0]=unsigned(initializer.result());initInfo[1]=initializer.erasedSectors();
  initInfo[2]=unsigned(initializer.error()!=nullptr);
  memset(initErrorText,0,sizeof(initErrorText));
  if(initializer.error())strncpy(initErrorText,initializer.error(),sizeof(initErrorText)-1);
  return initInfo[0];
}
extern "C" unsigned initState(unsigned unused){
  (void)unused;return unsigned(initializer.result());
}
