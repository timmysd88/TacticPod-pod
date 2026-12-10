#include "../tcb3/harness.cpp"
#include "../../src/recording_storage_authority.cpp"
#include "../../src/reset_markers.cpp"

RecordingStorage::Authority authority;
const uint64_t authorityUid=0x0123456789abcdefULL;
char authorityErrorText[96]{};
extern "C" unsigned authorityBegin(unsigned unused){
  (void)unused;init(0);authority=RecordingStorage::Authority{};
  authority.begin(model,nowMs,authorityUid);return unsigned(authority.state());
}
extern "C" unsigned authorityTick(unsigned ticks){
  while(ticks-- && authority.state()==RecordingStorage::State::Checking)
    authority.update(++nowMs);
  return unsigned(authority.state());
}
extern "C" unsigned authorityEpoch(unsigned unused){(void)unused;return authority.epoch();}
extern "C" unsigned authorityFirst(unsigned unused){(void)unused;return authority.firstEpoch();}
extern "C" unsigned authorityError(unsigned unused){
  (void)unused;memset(authorityErrorText,0,sizeof(authorityErrorText));
  if(authority.error())strncpy(authorityErrorText,authority.error(),sizeof(authorityErrorText)-1);
  return authority.state()==RecordingStorage::State::Fault;
}
