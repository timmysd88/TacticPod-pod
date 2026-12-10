#pragma once
#include "reset_markers.h"

namespace RecordingStorage {
constexpr uint32_t TransactionAddress=2*Tcb3::Sector;
constexpr uint32_t RecordingStart=3*Tcb3::Sector;

enum class State:uint8_t {
  Checking, Legacy, Unprovisioned, Interrupted, Provisioned, Exhausted, Ambiguous, Fault
};

// Read-only gate shared by recording, reset, discovery and export. The transaction
// sector is classified before the redundant marker store is allowed to authorize data.
class Authority {
public:
  void begin(Tcb3::Port,uint32_t now,uint64_t deviceUid);
  void update(uint32_t now);
  State state() const {return current;}
  uint32_t epoch() const {return markers.epoch();}
  uint32_t firstEpoch() const {return markers.firstEpoch();}
  uint32_t transactionFirst() const {return first;}
  const char* error() const {return problem;}
private:
  enum class Phase:uint8_t {Transaction,LegacyProbe,Markers};
  enum PageKind:uint8_t {Blank,Begin,Complete,LegacyHeader,Corrupt,TransactionCorrupt};
  Tcb3::Port port{};
  ResetMarkers::Store markers;
  uint8_t page[Tcb3::Page]{},scratch[64]{},kinds[16]{};
  uint64_t uid=0,recordUid=0;
  uint32_t first=0,started=0;
  unsigned index=0,offset=0;
  Phase phase=Phase::Transaction;
  State current=State::Checking;
  const char* problem=nullptr;
  bool mismatch=false,hasComplete=false;
  bool readPage(uint32_t,uint8_t*);
  void classifyTransaction();
  void classifyMarkers();
  void fail(State,const char*);
};
}
