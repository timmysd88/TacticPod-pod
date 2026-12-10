#pragma once
#include "reset_markers.h"

namespace RecordingStorageInit {
// Flash map (4 KiB sectors): 0 = reset marker A, 1 = reset marker B,
// 2 = provisioning transaction record, recording region 0x003000..0xFFEFFF,
// diagnostic sector 0xFFF000 (never touched).
constexpr uint32_t FenceSector=2*Tcb3::Sector, RecordingStart=3*Tcb3::Sector;

enum class Result:uint8_t { Working, Complete, Unauthorised, InvalidRange, IdentityMismatch, Busy, Fault,
                            AlreadyProvisioned };

// One-time provisioning, explicitly authorized. Never called by boot or recording startup.
// Sector 2 is never erased once a BEGIN record is durable. Page 0 holds BEGIN (device,
// epoch range); the first valid later page is COMPLETE. Torn pages are skipped, so every
// retry writes a fresh page. Order: BEGIN -> erase/verify sectors 0,1,3.. -> provision and
// verify generation 0 -> COMPLETE. Markers are non-authoritative until COMPLETE exists.
// A COMPLETE record means "provisioned": all later requests, including recovery and
// factory reprovisioning, are refused with AlreadyProvisioned.
class Engine {
public:
  void begin(Tcb3::Port,uint32_t now,bool authorised,bool operationIdle,uint64_t deviceUid,
             uint64_t confirmedUid,uint32_t firstEpoch,bool explicitRecovery=false);
  void update(uint32_t now);
  Result result() const {return outcome;}
  const char* error() const {return problem;}
  uint32_t erasedSectors() const {return erased;}
private:
  enum class Phase:uint8_t {Inspect,MarkerScan,Scan,Erase,EraseWait,RecordWrite,RecordWait,RecordVerify,
    Provision,VerifyMarker};
  Tcb3::Port port{};
  ResetMarkers::Store markers;
  uint8_t page[Tcb3::Page]{},scratch[64]{},kind[16]{};
  uint64_t uid=0;
  uint32_t first=0,nowStarted=0,sector=0,offset=0,erased=0;
  Phase phase=Phase::Inspect;
  Result outcome=Result::Fault;
  const char* problem=nullptr;
  bool recoveryRequested=false,mismatch=false,tornBegin=false,fenceErase=false,justErased=false;
  uint8_t index=0,recordPage=0,nextPage=0;
  void fail(const char*);
  bool idle(uint32_t now,unsigned timeout);
  bool readPage(uint32_t at,uint8_t* out);
  void makeRecord(bool complete);
  void decide();
};
}
