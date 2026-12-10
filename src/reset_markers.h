#pragma once
#include "tcb3_store.h"

namespace RecordingStorageInit { class Engine; }

namespace ResetMarkers {
constexpr uint32_t RangeSize=10000, Bytes=2*Tcb3::Sector;
enum class Result:uint8_t { Working, Ready, Uninitialized, Exhausted, Fault };

// Isolated engine: the caller owns an awake flash and reserves sectors 0 and 1.
// Provisioning is private to the explicitly authorized storage initializer.
class Store {
public:
  void begin(Tcb3::Port port,uint32_t now);
  void update(uint32_t now);
  bool advance(uint32_t now);
  Result result() const {return outcome;}
  uint32_t epoch() const {return outcome==Result::Ready || outcome==Result::Exhausted?first+generation:0;}
  uint32_t firstEpoch() const {return first;}
  uint32_t generationIndex() const {return generation;}
  const char* error() const {return problem;}
private:
  friend class RecordingStorageInit::Engine;
  bool provision(Tcb3::Port port,uint32_t firstEpoch,bool authorised,uint32_t now);
  enum class Phase:uint8_t {Read,Erase,EraseWait,Blank,Prepare,PrepareWait,VerifyPrepare,Commit,CommitWait,VerifyCommit};
  struct Marker {uint32_t first=0,generation=0;bool present=false,committed=false;};
  Tcb3::Port port{};
  Marker markers[2]{};
  uint8_t page[Tcb3::Page]{},scratch[64]{};
  uint32_t first=0,generation=0,nextGeneration=0,address=0,offset=0,started=0;
  unsigned slot=0,active=0;
  Phase phase=Phase::Read;
  Result outcome=Result::Uninitialized;
  const char* problem=nullptr;
  bool sectorBlank=true;
  void fail(const char*);
  void select();
  bool parse(bool commit);
  void encode(bool commit,uint32_t value);
  bool idle(uint32_t now,unsigned timeout);
  void ready();
};
}
