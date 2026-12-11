#pragma once
#include <stddef.h>
#include <stdint.h>

namespace GpsReceiver {
struct DiagnosticStatus {
  bool fresh;
  bool receivedBytes;
  unsigned long bytes;
  unsigned long checksumOk;
  unsigned long checksumFail;
};
DiagnosticStatus diagnosticStatus();
void begin();    // Reusable boot passively identifies an awake receiver before standby.
void update();
bool handleCommand(const char* line);
bool hasFreshFix();
// Standby support: MAX-M10S software standby, VCC/V_IO remain supplied.
bool busy();      // Start-up profile, scan, config or rate measurement still running.
bool suspend();   // Guarded PMREQ then UART stop; false on ownership/TX failure.
void resume();    // Deliberate recording/diagnostic wake, not USB system wake.
// True while SCAN, CONFIG or profile changes require flash/recording idle.
bool uartScanBusy();
bool uartScanActive();
bool configurationActive();
bool profileAuditActive();
bool wakeActive();  // Bounded UART wake/baud recovery after standby (reusable only).
// TCB READ admission: only operator-started SCAN, CONFIG or 10HZ TEST/RESTORE
// conflict. Automatic wake/audit/start-up work is UART1-only and muted during export.
bool exportConflict();
// Deferred field start: fresh RAM audit/recovery must finish before capture.
bool prepareRecording();
bool recordingReady();
bool preparationFailed();
#if TACTICPOD_REUSABLE
bool bleQuarantined();
bool bleMonitorPreemptible();
void updatePassive();
void bootOnFrame(uint8_t cls,uint8_t id,const uint8_t* payload,size_t length);
#endif
}
