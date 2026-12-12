#include <Arduino.h>
#include <Adafruit_TinyUSB.h>
#include <TinyGPS++.h>
#include <string.h>
#include "gps_receiver.h"
#include "flash_write_test.h"
#include "recorder.h"
#include "gps_uart_scan.h"
#include "gps_uart_config.h"
#include "gps_rate.h"
#include "gps_config.h"
#include "gps_uart_tx.h"
#include "gps_profile.h"
#include "ram_observations.h"
#include "compact_recorder.h"
#include "tcb3_session.h"
#if TACTICPOD_REUSABLE
#include "gps_power.h"
#include "gps_boot.h"
#include "battery_runtime.h"
#if TACTICPOD_BLE
#include "ble_runtime.h"
#endif
#endif

// Verified in Seeed_XIAO_nRF52840/variant.h and cores/nRF5/Uart.cpp:
// Serial1 = UARTE0, RX = D7/P1.12, TX = D6/P1.11.
static_assert(PIN_SERIAL1_RX == 7 && PIN_SERIAL1_TX == 6,
              "GPS wiring requires the XIAO D7 RX / D6 TX UART variant");

namespace {
constexpr uint32_t kFreshMs = 5000;
TinyGPSPlus gps;
TinyGPSCustom gpQuality(gps, "GPGGA", 6), gnQuality(gps, "GNGGA", 6);
TinyGPSCustom gpRmc(gps, "GPRMC", 2), gnRmc(gps, "GNRMC", 2);
TinyGPSCustom gpHdop(gps, "GPGGA", 8), gnHdop(gps, "GNGGA", 8);
TinyGPSCustom gpSats(gps, "GPGGA", 7), gnSats(gps, "GNGGA", 7);
bool suspended = false;
bool printing = false, receivedByte = false, receivedValid = false;
bool startupPending = false, startupNoCommunication = false;
#if TACTICPOD_REUSABLE
bool profileRequested=false, profileRunning=false, profileFailed=false;
bool resumeAfterBoot=false;
const char* pendingDiagnostic=nullptr;
struct PowerIo {
  bool txReady(){return GpsUartTx::ready();}
  size_t write(const uint8_t* p,size_t n){
    if(n==1){
      // AMOUNT survives a UART restart. A repeated wake byte must not match
      // stale DMA completion, or a stalled TX could reach a blocking write.
      const uint8_t wake[]={0xff,0xff};
      const size_t count=NRF_UARTE0->TXD.AMOUNT==1?2:1;
      return GpsUartTx::write(wake,count)==count?1:0;
    }
    return GpsUartTx::write(p,n);
  }
  void baud(uint32_t value){
    Serial1.end();GpsUartTx::resetIdle();GpsConfig::resetParser();
    Serial1.begin(value);
  }
} powerIo;
uint32_t profileRequestedAt=0, lastRmcMs=0;
unsigned slowRmc=0;
#endif
bool fixKnown = false, fixReported = false, hdopPresent = false, satsPresent = false;
uint32_t startedAt = 0, lastByteAt = 0, lastValidAt = 0, lastFixAt = 0;
uint32_t byteCount = 0, lastReportAt = 0;
char output[1280];
size_t outputLength = 0, outputPosition = 0;
constexpr uint32_t kRawDurationMs = 10000;
constexpr size_t kRawCapacity = GpsUartConfig::kRawBufferBytes;
enum class RawPhase { Idle, Capture, Dump, Summary };
RawPhase rawPhase = RawPhase::Idle;
uint8_t rawBytes[kRawCapacity];
uint32_t rawStartedAt = 0, rawTotal = 0, rawValidSentences = 0;
size_t rawStored = 0, rawCursor = 0, rawPendingAdvance = 0;
TinyGPSPlus rawValidator;  // Fresh state prevents pre-capture fragments counting.
#if TACTICPOD_REUSABLE
GpsBoot::Controller boot;
GpsBoot::Controller standbyObserver;
GpsBoot::Controller chargingObserver;
bool chargingFault=false, chargingUsb=false, chargingStarted=false;
bool chargingCooldown=false;
uint32_t chargingAt=0,chargingCooldownAt=0,chargingUsbEpoch=0,chargingObserverEpoch=0;
unsigned chargingAttempts=0;
constexpr uint32_t kChargingIntervalMs=10000;
constexpr unsigned kChargingMaxAttempts=3;
bool passiveActive() {return boot.active() || standbyObserver.active() || chargingObserver.active();}
bool passiveFaulted() {return boot.faulted() || standbyObserver.faulted() ||
  chargingObserver.faulted() || chargingFault;}
#endif
// Not a UBX packet or NMEA command. Disconnect GPS UART wires and bridge D6-D7
// before explicitly running this temporary hardware diagnostic.
const uint8_t kLoopPattern[] = {
  'T','A','C','T','I','C','P','O','D','_','U','A','R','T','_','9','6','0','0',
  0x00, 0x55, 0xAA, 0xFF, 0x01, 0x7F, 0x0D, 0x0A, 0x33, 0xCC, 0x5A, 0xA5, '!'
};
// The legacy "9600" in this fixed pattern is test data, not a baud setting.
static_assert(sizeof(kLoopPattern) <= SERIAL_BUFFER_SIZE, "One UART DMA batch only");
enum class LoopPhase { Idle, Quiet, Receive, Report };
LoopPhase loopPhase = LoopPhase::Idle;
uint32_t loopStartedAt = 0, loopSent = 0, loopReceived = 0, loopMismatches = 0, loopDiscarded = 0;
bool loopPassed = false;
const char* loopReason = "";

bool uartTxReady() {
  return GpsUartTx::ready();
}

void text(const char* value) {
  while (*value && outputLength + 1 < sizeof(output)) output[outputLength++] = *value++;
  output[outputLength] = 0;
}
void number(uint32_t value) {
  char digits[11]; char* end = digits + 10; *end = 0;
  do { *--end = '0' + value % 10; value /= 10; } while (value);
  text(end);
}
void decimal(double value, unsigned places) {
  if (value < 0) { text("-"); value = -value; }
  uint32_t scale = 1;
  for (unsigned i = 0; i < places; ++i) scale *= 10;
  const uint32_t scaled = uint32_t(value * scale + 0.5);
  number(scaled / scale); text(".");
  for (uint32_t divisor = scale / 10; divisor; divisor /= 10) {
    char digit[2] = {char('0' + (scaled / divisor) % 10), 0}; text(digit);
  }
}
void twoDigits(unsigned value) { if (value < 10) text("0"); number(value); }
bool fresh(bool valid, uint32_t age) { return valid && age <= kFreshMs; }
bool liveFix() {
  const uint32_t now = millis();
  const bool nmeaFresh = receivedValid && uint32_t(now - lastValidAt) <= kFreshMs;
  const bool positionFresh = fresh(gps.location.isValid(), gps.location.age());
  return nmeaFresh && positionFresh && fixKnown && fixReported &&
    uint32_t(now - lastFixAt) <= kFreshMs;
}

void updateFix(TinyGPSCustom& field, bool rmc) {
  if (!field.isUpdated()) return;
  const char* value = field.value();
  fixKnown = *value != 0;
  // RMC 'V' and GGA quality 0 explicitly invalidate an older cached position.
  fixReported = rmc ? value[0] == 'A' : value[0] >= '1' && value[0] <= '5';
  lastFixAt = millis();
}
void pollUart() {
  // Bound parser work each loop. No waiting for characters or sentence completion.
  for (unsigned budget = 0; budget < 64 && Serial1.available(); ++budget) {
    const int value = Serial1.read();
    if (value < 0) break;
    if (loopPhase == LoopPhase::Quiet) {
      ++loopDiscarded;  // Count pre-existing/noisy input instead of hiding it.
      continue;
    }
    if (loopPhase == LoopPhase::Receive) {
      if (loopReceived >= sizeof(kLoopPattern) || uint8_t(value) != kLoopPattern[loopReceived]) ++loopMismatches;
      ++loopReceived;
      continue;  // Test echoes must not pollute GPS/parser/capture statistics.
    }
    const bool ubx = GpsConfig::consume(uint8_t(value));
    GpsRate::observe(uint8_t(value));
    // Tap the single UART reader BEFORE the normal parser. Every byte is
    // inspected, including NUL/binary/control bytes; neither parser owns RX.
    if (rawPhase == RawPhase::Capture && uint32_t(millis() - rawStartedAt) < kRawDurationMs) {
      ++rawTotal;
      if (rawStored < kRawCapacity) rawBytes[rawStored++] = uint8_t(value);
      if (!ubx && rawValidator.encode(char(value))) ++rawValidSentences;
    }
    if (ubx) { RamObservations::interruptFrame(); continue; }
    RamObservations::observe(uint8_t(value));
    receivedByte = true; lastByteAt = millis(); ++byteCount;
    if (gps.encode(char(value))) {
      receivedValid = true; lastValidAt = millis();
#if TACTICPOD_REUSABLE
      if(gpRmc.isUpdated() || gnRmc.isUpdated()) {
        const uint32_t gap=millis()-lastRmcMs;
        if(lastRmcMs && gap>250)++slowRmc;else slowRmc=0;
        lastRmcMs=millis();
        if(slowRmc==3 && GpsProfile::currentVerified()) {
          GpsProfile::invalidate("UNVERIFIED (RMC cadence lost; RAM audit required)");
          profileRequested=true;profileRequestedAt=millis();
        }
      }
#endif
      updateFix(gpQuality, false); updateFix(gnQuality, false);
      updateFix(gpRmc, true); updateFix(gnRmc, true);
      if (gpHdop.isUpdated()) hdopPresent = *gpHdop.value() != 0;
      if (gnHdop.isUpdated()) hdopPresent = *gnHdop.value() != 0;
      if (gpSats.isUpdated()) satsPresent = *gpSats.value() != 0;
      if (gnSats.isUpdated()) satsPresent = *gnSats.value() != 0;
    }
  }
}
#if TACTICPOD_REUSABLE
const char* uartOperation(GpsBoot::Controller::Operation op) {
  using Op=GpsBoot::Controller::Operation;
  switch(op){
    case Op::MonVerTx:return "MON-VER-TX";
    case Op::PmreqTx:return "PMREQ-TX";
    case Op::RxStart:return "RX-START";
    case Op::RxStop:return "RX-STOP";
    case Op::RxFlush:return "RX-FLUSH";
    case Op::BaudStop:return "BAUD-TX-STOP";
    case Op::Handoff:return "HANDOFF";
    case Op::Shutdown:return "SHUTDOWN";
    case Op::None:return "none";
  }
  return "unknown";
}
const char* uartPhase(GpsBoot::Controller::Phase phase) {
  using Phase=GpsBoot::Controller::Phase;
  switch(phase){
    case Phase::Listen:return "listen";
    case Phase::Connect:return "connect";
    case Phase::ConnectStart:return "connect-start";
    case Phase::VersionTx:return "version-tx";
    case Phase::VersionWait:return "version-wait";
    case Phase::SleepTx:return "sleep-tx";
    case Phase::Disconnect:return "disconnect";
    case Phase::ObserveFlush:return "observe-flush";
    case Phase::Observe:return "observe";
    case Phase::ObserveEnd:return "observe-end";
    case Phase::Finish:return "finish";
    case Phase::Done:return "done";
    case Phase::Fault:return "fault";
  }
  return "unknown";
}
void uartFailure(const char* owner,const GpsBoot::Controller::Failure& f) {
  using Controller=GpsBoot::Controller;
  if(f.operation==Controller::Operation::None)return;
  text("GPS UART ");text(owner);text(" op=");text(uartOperation(f.operation));
  text(" phase=");text(uartPhase(f.phase));text(" elapsed_ms=");number(f.elapsed);
  text(" requested=");number(f.requested);text(" amount_raw=");number(f.amount);
  text(" amount_valid=");number(f.requested && bool(f.events & Controller::EndTx));text("\n");
  text("GPS UART ");text(owner);text(" TXSTARTED=");number(bool(f.events & Controller::TxStarted));
  text(" ENDTX=");number(bool(f.events & Controller::EndTx));
  text(" TXSTOPPED=");number(bool(f.events & Controller::TxStopped));
  text(" RXTO=");number(bool(f.events & Controller::RxStopped));
  text(" ENDRX=");number(bool(f.events & Controller::EndRx));
  text(" released=");number(f.released);
  text(" stop_ENDTX=");number(bool(f.stopEvents & Controller::EndTx));
  text(" stop_amount_raw=");number(f.stopAmount);
  text(" stop_amount_valid=");number(f.requested && f.released && bool(f.stopEvents & Controller::EndTx));text("\n");
}
void buildUartStatus() {
  outputLength=outputPosition=0;
  text("GPS UART STATUS | snapshots are RAM-only; amount_raw is valid only when indicated\n");
  const GpsBoot::Controller* controllers[]={&boot,&standbyObserver,&chargingObserver};
  const char* names[]={"boot","standby","charging"};
  for(unsigned i=0;i<3;++i){
    const auto& c=*controllers[i];
    text("GPS UART ");text(names[i]);text(" current_phase=");text(uartPhase(c.phase));text("\n");
    uartFailure(names[i],c.failure);uartFailure(names[i],c.shutdownFailure);
  }
}
#endif
void buildStatus() {
  const uint32_t now = millis();
  outputLength = outputPosition = 0;
  const bool nmeaFresh = !suspended && receivedValid && uint32_t(now - lastValidAt) <= kFreshMs;
  const bool hasFix = !suspended && liveFix();
  text("GPS STATUS | UART=Serial1 RX:D7 TX:D6 38400 | NMEA=");
  text(nmeaFresh ? "VALID" : receivedValid ? "STALE" : "NONE");
  text(" | bytes="); number(byteCount);
  text(" | checksum_ok="); number(gps.passedChecksum());
  text(" | checksum_fail="); number(gps.failedChecksum());
  text(" | last_valid_message_age_ms=");
  if (receivedValid) number(now - lastValidAt); else text("N/A");
  text("\n");
#if TACTICPOD_REUSABLE
  text("GPS power: ");text(GpsPower::controller().error());
  if(GpsPower::controller().state==GpsPower::State::NoOutput ||
     GpsPower::controller().state==GpsPower::State::ContinuedOutput)
    text(" (historical; not live)");
  text("\n");
  text("GPS boot: ");text(boot.status());text(" | rx_bytes=");number(boot.rxBytes);
  text(" | MON-VER_polls=");number(boot.polls);text(" | PMREQ_requests=");number(boot.sleeps);
  text("\n");
  text("GPS charging observer: ");
  text(chargingFault || chargingObserver.faulted() ? "UART FAULT; reset required" :
       chargingAttempts>=kChargingMaxAttempts ? "recovery limit; reset required" :
       chargingObserver.active() ? "active" : "idle");
  text(" | MON-VER_polls_completed=");number(chargingAttempts);text(" | ");
  text(chargingObserver.status());text("\n");
#endif
  text("GPS configuration: "); text(GpsProfile::status()); text("\n");
  text("GPS last applied profile (historical): "); text(GpsProfile::lastApplied());text("\n");
  text("GPS RAM readback t_ms=");number(GpsProfile::checkedAt());text(" (snapshot, not proof of navigation cadence)\n");
  if (startupPending) text("GPS startup: waiting for valid NMEA and idle recording/diagnostics.\n");
  if (startupNoCommunication) text("GPS startup ERROR: no checksum-valid NMEA within 30s; settings unchanged.\n");
  if (*GpsProfile::error()) { text("GPS profile detail: "); text(GpsProfile::error()); text("\n"); }
#if TACTICPOD_REUSABLE
  if (suspended) {
    text("GPS UART suspended; cached status only, receiver power unmeasured.\n");
    if(passiveActive())text("GPS passive observation owns UART.\n");
  } else
#endif
  if (!receivedByte) {
    text(uint32_t(now - startedAt) >= kFreshMs ? "GPS ERROR: no UART data. " : "GPS waiting for UART data. ");
    text("Check GPS TX(T)->D7, GND, breakout supply and 38400 baud; no receiver configuration was sent.\n");
  } else if (uint32_t(now - lastByteAt) > kFreshMs) {
    text("GPS ERROR: UART data stopped; check power and TX wiring.\n");
  } else if (!nmeaFresh) {
    text("GPS ERROR: UART bytes received but no recent checksum-valid NMEA; check baud/output protocol.\n");
  }
  text("GPS fix=");
  text(hasFix ? "VALID" : !nmeaFresh ? "STALE/UNKNOWN" : fixKnown ? "NO FIX" : "UNKNOWN");
  text(" | lat=");
  if (gps.location.isValid()) decimal(gps.location.lat(), 6); else text("N/A");
  text(" | lon=");
  if (gps.location.isValid()) decimal(gps.location.lng(), 6); else text("N/A");
  text(" | position="); text(hasFix ? "CURRENT" : "LAST_KNOWN/UNAVAILABLE");
  text(" | satellites=");
  if (satsPresent && fresh(gps.satellites.isValid(), gps.satellites.age())) number(gps.satellites.value()); else text("N/A");
  text(" | HDOP=");
  if (hdopPresent && fresh(gps.hdop.isValid(), gps.hdop.age())) decimal(gps.hdop.hdop(), 2); else text("N/A");
  text("\nGPS speed_km/h=");
  if (hasFix && fresh(gps.speed.isValid(), gps.speed.age())) decimal(gps.speed.kmph(), 3); else text("N/A");
  text(" | UTC=");
  if (fresh(gps.time.isValid(), gps.time.age())) {
    twoDigits(gps.time.hour()); text(":"); twoDigits(gps.time.minute()); text(":"); twoDigits(gps.time.second()); text("Z");
  } else text("N/A");
  text(" | position_age_ms=");
  if (gps.location.isValid()) number(gps.location.age()); else text("N/A");
  text("\n");
  lastReportAt = now;
}
void flushOutput() {
  if (outputPosition == outputLength) return;
  size_t end = outputPosition;
  while (end < outputLength && output[end++] != '\n') {}
  const size_t length = end - outputPosition;
  // Every status line fits the core's 256-byte USB TX FIFO. Write only when
  // the entire line fits, so slow/disconnected USB never causes a wait loop.
  if (Serial.availableForWrite() < int(length)) return;
  outputPosition += Serial.write(reinterpret_cast<const uint8_t*>(output + outputPosition), length);
}

void serviceRawOutput() {
  if (rawPhase == RawPhase::Capture) {
    flushOutput();  // Nonblocking start acknowledgement; byte capture is RAM-only.
    return;
  }
  if (outputPosition == outputLength) {
    outputLength = outputPosition = 0;
    rawPendingAdvance = 0;
    if (rawPhase == RawPhase::Dump && rawCursor == rawStored) rawPhase = RawPhase::Summary;
    if (rawPhase == RawPhase::Dump) {
      text("GPS RAW | ");
      // Whole readable NMEA lines normally fit; limit binary expansion so each
      // output line remains below the existing 256-byte USB FIFO capacity.
      while (rawCursor + rawPendingAdvance < rawStored && outputLength < 186) {
        const uint8_t value = rawBytes[rawCursor + rawPendingAdvance++];
        if (value >= 0x20 && value <= 0x7E) {
          char literal[2] = {char(value), 0};
          if (value == '\\') text("\\");  // Escape literal backslashes too.
          text(literal);
        } else {
          const char hex[] = "0123456789ABCDEF";
          char escaped[5] = {'\\', 'x', hex[value >> 4], hex[value & 15], 0};
          text(escaped);
        }
        if (value == '\n') break;
      }
      text("\n");
    } else if (rawPhase == RawPhase::Summary) {
      text("GPS RAW END | duration_ms="); number(kRawDurationMs);
      text(" | total_bytes="); number(rawTotal);
      text(" | stored_bytes="); number(rawStored);
      text(" | omitted_bytes="); number(rawTotal - rawStored);
      text(" | valid_nmea="); text(rawValidSentences ? "YES" : "NO");
      text(" | valid_sentences="); number(rawValidSentences);
      if (rawTotal == 0) text(" | no UART data: check GPS TX->D7, power/GND and 38400 baud");
      text("\n");
    }
  }
  flushOutput();
  if (outputPosition == outputLength) {
    if (rawPhase == RawPhase::Dump) {
      rawCursor += rawPendingAdvance;
      rawPendingAdvance = 0;
    } else if (rawPhase == RawPhase::Summary) {
      rawPhase = RawPhase::Idle;
      lastReportAt = millis();  // Resume any previously enabled 1 Hz GPS output.
    }
  }
}

void finishLoopback(const char* reason) {
  loopPassed = loopSent == sizeof(kLoopPattern) && loopReceived == sizeof(kLoopPattern) &&
               loopMismatches == 0 && loopDiscarded == 0;
  loopReason = reason;
  loopPhase = LoopPhase::Report;
  outputLength = outputPosition = 0;
}

void serviceLoopback() {
  const uint32_t now = millis();
  if (loopPhase == LoopPhase::Quiet && uint32_t(now - loopStartedAt) >= 50) {
    if (loopDiscarded) { finishLoopback("RX not quiet; disconnect GPS and bridge D6-D7, then retry"); return; }
    if (!uartTxReady()) { finishLoopback("previous UART TX not complete; reset board before retrying"); return; }
    // One DMA-sized write, no flush(), no per-byte wait, no UART reinitialisation.
    loopSent = GpsUartTx::write(kLoopPattern, sizeof(kLoopPattern));
    loopStartedAt = now;
    loopPhase = LoopPhase::Receive;
    if (loopSent != sizeof(kLoopPattern)) finishLoopback("short UART write");
  } else if (loopPhase == LoopPhase::Receive && uint32_t(now - loopStartedAt) >= 1000) {
    finishLoopback(loopReceived == sizeof(kLoopPattern) && loopMismatches == 0 ?
                   "pattern matched" : "RX timeout/mismatch; check isolated D6-D7 bridge");
  }
}

void reportLoopback() {
  if (loopPhase != LoopPhase::Report) { flushOutput(); return; }
  if (outputPosition == outputLength) {
    outputLength = outputPosition = 0;
    text("UART LOOPBACK TEST "); text(loopPassed ? "PASS" : "FAIL");
    text(" | expected="); number(sizeof(kLoopPattern));
    text(" | tx_bytes="); number(loopSent);
    text(" | rx_bytes="); number(loopReceived);
    text(" | mismatches="); number(loopMismatches);
    text(" | pretest_discarded="); number(loopDiscarded);
    text(" | "); text(loopReason); text("\n");
  }
  flushOutput();
  if (outputPosition == outputLength) { loopPhase = LoopPhase::Idle; lastReportAt = millis(); }
}
}

namespace GpsReceiver {
#if TACTICPOD_REUSABLE
void bootOnFrame(uint8_t cls,uint8_t id,const uint8_t* payload,size_t length) {
  boot.onFrame(cls,id,payload,length,millis());
  chargingObserver.onFrame(cls,id,payload,length,millis());
}
#endif
DiagnosticStatus diagnosticStatus() {
  return {!suspended && receivedValid && uint32_t(millis() - lastValidAt) <= kFreshMs,
          receivedByte, byteCount, gps.passedChecksum(), gps.failedChecksum()};
}
bool hasFreshFix() { return !suspended && liveFix(); }
bool busy() {
  return startupPending ||
#if TACTICPOD_REUSABLE
         passiveActive() || passiveFaulted() || resumeAfterBoot || GpsPower::controller().active() ||
#endif
#if TACTICPOD_REUSABLE
         profileRequested || profileRunning || pendingDiagnostic ||
#endif
         GpsProfile::active() || GpsConfig::active() || GpsRate::active() ||
         GpsUartScan::active() || GpsUartScan::faulted() || rawPhase != RawPhase::Idle ||
         loopPhase != LoopPhase::Idle;
}
bool suspend() {
#if TACTICPOD_REUSABLE
  if(passiveActive() || passiveFaulted())return false;
#endif
  if (suspended) return true;
#if TACTICPOD_REUSABLE
  // Admission is checked here too, so callers cannot power down an owner.
  if(busy() || Recorder::exclusive() || Tcb3Session::exclusive() ||
     CompactRecorder::capturing() || RamObservations::capturing() || RamObservations::fastImu() ||
     !FlashWriteTest::diagnosticsAllowed() ||
     (!GpsProfile::standbySupported() && !GpsPower::controller().ready()) || !GpsUartTx::ready())return false;
  uint8_t command[24];GpsPower::sleepPacket(command);
  // One bounded DMA batch; 24 bytes take 6.25 ms at 38400. A short/uncertain
  // write triggers recovery, never another sleep request or a recording.
  const bool sent=GpsUartTx::write(command,sizeof(command))==sizeof(command);
  const uint32_t at=millis();
  while(!GpsUartTx::ready() && uint32_t(millis()-at)<20)delay(1);
  if(!sent || !GpsUartTx::ready()){
    GpsPower::controller().beginWake(millis());
    GpsProfile::invalidate("UNVERIFIED (standby TX failed)");return false;
  }
#endif
  // Preload the GPIO latch while UART still drives idle HIGH, so releasing
  // peripheral control cannot expose a LOW latch on the GPS wake input.
  digitalWrite(PIN_SERIAL1_TX, HIGH);
  Serial1.end();
  GpsUartTx::resetIdle();GpsConfig::resetParser();
  // Park our TX at the UART idle level instead of leaving the GPS RX input floating.
  pinMode(PIN_SERIAL1_TX, OUTPUT);
  suspended = true;
#if TACTICPOD_REUSABLE
  standbyObserver.observe(rawBytes,rawValidator,millis());
  GpsProfile::invalidate("UNVERIFIED (PMREQ standby requested; RAM lost)");
#endif
  return true;
}
void resume() {
  if (!suspended) return;
#if TACTICPOD_REUSABLE
  if(passiveFaulted()){profileFailed=true;return;}
  if(passiveActive()){
    if(boot.active())boot.cancel(millis());
    if(standbyObserver.active())standbyObserver.cancel(millis());
    if(chargingObserver.active())chargingObserver.cancel(millis());
    resumeAfterBoot=true;return;
  }
#endif
  Serial1.begin(GpsUartConfig::kNormalBaud);
  GpsUartTx::resetIdle();GpsConfig::resetParser();
  suspended = false;
  fixReported = false;
  receivedByte = false;
#if TACTICPOD_REUSABLE
  receivedValid=false;lastRmcMs=0;slowRmc=0;
  startupPending=false;startupNoCommunication=false;
  profileRequested=false;profileRunning=profileFailed=false;
  profileRequestedAt=startedAt=millis();
  GpsPower::controller().beginWake(millis());
  GpsProfile::invalidate("UNVERIFIED (UART wake; fresh RAM audit required)");
#endif
  if (startupNoCommunication) {
    startupNoCommunication = false; startupPending = true; receivedValid = false;
    startedAt = millis();
  }
}
void begin() {
  GpsProfile::invalidate("UNVERIFIED (receiver initialization; awaiting RAM readback)");
  startedAt = lastReportAt = millis();
  printing = false;
#if TACTICPOD_REUSABLE
  suspended=true;startupPending=startupNoCommunication=false;
  profileRequested=profileRunning=profileFailed=resumeAfterBoot=false;pendingDiagnostic=nullptr;
  // RAW's static RAM is borrowed until passive DMA is acknowledged stopped.
  boot.begin(rawBytes,rawValidator,millis());
  GpsPower::controller().defer(boot.status());
  return;
#endif
  Serial1.begin(GpsUartConfig::kNormalBaud);  // Verified pins; 38400 8N1, no PPS.
  startupPending = true; startupNoCommunication = false;
}
#if TACTICPOD_REUSABLE
void updatePassive() {
  const bool usb=BatteryRuntime::usbPresent();
  bool ble=false;
#if TACTICPOD_BLE
  ble=BleRuntime::active();
#endif
  uint32_t now=millis();
  if(usb!=chargingUsb){
    chargingUsb=usb;chargingStarted=false;chargingAt=now;++chargingUsbEpoch;
    if(usb)chargingAttempts=0;
  }
  if(usb && digitalRead(PIN_A0)==LOW){chargingStarted=true;chargingAt=now;}
  if(chargingObserver.active() &&
     (!usb || ble || digitalRead(PIN_A0)==LOW || Tcb3Session::exclusive() ||
      Recorder::exclusive()))
    chargingObserver.cancel(now);
  if(boot.active()){
    boot.update(now);
    if(!boot.active() && usb){chargingStarted=false;chargingAt=now;}
  }
  if(standbyObserver.active()){
    standbyObserver.update(now);
    if(!standbyObserver.active() && usb){chargingStarted=false;chargingAt=now;}
  }
  if(chargingObserver.active()){
    chargingObserver.update(now);
    if(!chargingObserver.active()){
      now=millis();
      if(chargingObserver.polls){
        chargingCooldown=true;chargingCooldownAt=now;
        if(usb && chargingObserverEpoch==chargingUsbEpoch)chargingAttempts+=chargingObserver.polls;
      }
      if(chargingObserver.transmitFailed()){chargingStarted=true;chargingAt=now;}
      if(chargingObserver.faulted() || GpsPower::controller().state==GpsPower::State::UartFault)
        chargingFault=true;
    }
  }
  if(passiveFaulted()){
    profileFailed=true;
    if(pendingDiagnostic && Serial && !Recorder::exporting()){
      Serial.println("GPS diagnostic refused: passive UART shutdown failed; reset required.");
      pendingDiagnostic=nullptr;
    }
    resumeAfterBoot=false;
  }else if(!passiveActive()){
    if(resumeAfterBoot){resumeAfterBoot=false;resume();}
    else if(pendingDiagnostic && !strcmp(pendingDiagnostic,"UART LOOPBACK TEST")){
      const char* command=pendingDiagnostic;pendingDiagnostic=nullptr;handleCommand(command);
    }
  }
  if(usb && !ble && suspended && !passiveActive() && !passiveFaulted() &&
     GpsPower::controller().state!=GpsPower::State::UartFault &&
     !bool(Serial1) && NRF_UARTE0->ENABLE==UARTE_ENABLE_ENABLE_Disabled &&
     !busy() && !Recorder::exclusive() && !Tcb3Session::exclusive() &&
     !CompactRecorder::capturing() && !RamObservations::capturing() &&
     !RamObservations::fastImu() && FlashWriteTest::diagnosticsAllowed() &&
     digitalRead(PIN_A0)!=LOW && chargingAttempts<kChargingMaxAttempts &&
     (!chargingCooldown || uint32_t(now-chargingCooldownAt)>=kChargingIntervalMs) &&
     (!chargingStarted ? uint32_t(now-chargingAt)>=1000 :
      uint32_t(now-chargingAt)>=kChargingIntervalMs)){
    chargingStarted=true;chargingAt=now;chargingObserverEpoch=chargingUsbEpoch;
    chargingObserver.begin(rawBytes,rawValidator,now);
  }
}
bool bleMonitorPreemptible() {
  return chargingObserver.active() && !boot.active() && !standbyObserver.active() &&
    !boot.faulted() && !standbyObserver.faulted() && !resumeAfterBoot &&
    !pendingDiagnostic && !profileRequested && !profileRunning &&
    !GpsPower::controller().active() && !GpsProfile::active() &&
    !GpsConfig::active() && !GpsRate::active() && !GpsUartScan::active() &&
    !GpsUartScan::faulted() && rawPhase==RawPhase::Idle && loopPhase==LoopPhase::Idle;
}
bool bleQuarantined() {
  return suspended && (chargingFault || chargingObserver.faulted()) &&
    !boot.active() && !boot.faulted() && !standbyObserver.active() &&
    !standbyObserver.faulted() && !chargingObserver.active() &&
    !resumeAfterBoot && !pendingDiagnostic && !profileRequested && !profileRunning &&
    !GpsPower::controller().active() && !GpsProfile::active() &&
    !GpsConfig::active() && !GpsRate::active() && !GpsUartScan::active() &&
    !GpsUartScan::faulted() && rawPhase==RawPhase::Idle && loopPhase==LoopPhase::Idle;
}
#endif
void update() {
#if TACTICPOD_REUSABLE
  updatePassive();
#endif
  if (suspended) {
#if TACTICPOD_REUSABLE
    if(Serial && !Recorder::exporting()){
      if(printing && outputPosition==outputLength && uint32_t(millis()-lastReportAt)>=1000)buildStatus();
      flushOutput();
    }
#endif
    return;
  }
#if TACTICPOD_REUSABLE
  auto& power=GpsPower::controller();
  if(pendingDiagnostic && (power.failed() || preparationFailed())){
    pendingDiagnostic=nullptr;
    if(Serial && !Recorder::exporting()){
      Serial.print("GPS diagnostic refused: wake/profile preparation failed: ");
      Serial.println(power.failed()?power.error():GpsProfile::status());
    }
  }
  if(power.active()){
    pollUart();power.update(powerIo,millis());
    if(power.ready()){
      // Diagnostics need verified UART only; recording still requires a full RAM audit.
      receivedValid=false;fixReported=false;lastRmcMs=0;slowRmc=0;
      if(pendingDiagnostic){
        const char* command=pendingDiagnostic;pendingDiagnostic=nullptr;
        handleCommand(command);
      }else{
        profileRequested=true;profileRunning=profileFailed=false;profileRequestedAt=millis();
      }
    }else if(power.failed()){
      power.restoreFailureUart(powerIo);
      profileRequested=profileRunning=false;profileFailed=true;
      GpsProfile::invalidate(power.error());
    }
    return;
  }
#endif
  GpsUartScan::update();
  if (!GpsUartScan::ownsReceiver()) pollUart();
#if TACTICPOD_REUSABLE
  const bool sensorCapture=CompactRecorder::capturing() ||
    (Recorder::exclusive() && !Recorder::faulted()) || Tcb3Session::exporting();
  // Periodic audits are for idle off-USB operation only. On VBUS (charging or
  // downloading) the system stays awake; recording still forces a fresh audit.
  if(!Serial && !BatteryRuntime::usbPresent() && !sensorCapture && !startupPending &&
     !profileRequested && !profileRunning && !profileFailed &&
     uint32_t(millis()-GpsProfile::checkedAt())>=15000) {
    profileRequested=true;profileRequestedAt=millis();
  }
  if(profileRunning && !GpsProfile::active()) {
    profileRunning=profileRequested=false;profileFailed=!GpsProfile::currentVerified();
  }
  if(profileRequested && !profileRunning && !sensorCapture && !startupPending) {
    if(!receivedValid && uint32_t(millis()-profileRequestedAt)>=30000) {
      profileRequested=false;profileFailed=true;
      GpsProfile::invalidate("UNVERIFIED (no receiver communication after wake/start)");
    } else if(receivedValid && uint32_t(millis()-lastValidAt)<=kFreshMs &&
              !GpsProfile::active() && !GpsConfig::active() && !GpsRate::active() &&
              !GpsUartScan::active() && rawPhase==RawPhase::Idle && loopPhase==LoopPhase::Idle &&
              GpsProfile::startCheck(true))profileRunning=true;
  }
#endif
  if (startupPending) {
    if (!receivedValid && uint32_t(millis() - startedAt) >= 30000) {
      startupPending = false; startupNoCommunication = true;
    } else if (receivedValid && uint32_t(millis() - lastValidAt) <= kFreshMs &&
               rawPhase == RawPhase::Idle && loopPhase == LoopPhase::Idle && !GpsRate::active() &&
               !GpsUartScan::active() && !GpsUartScan::faulted() && !GpsConfig::active() &&
               !GpsProfile::active() && GpsProfile::startStartup()) {
      startupPending = false;
    }
  }
  GpsConfig::update();
  GpsProfile::update();
  GpsRate::update();
  if (GpsUartScan::active() || GpsUartScan::faulted()) return;
  if (GpsRate::active()) return;  // Quiet reporting; UART/parser/recording continue.
  if (GpsConfig::active()) return;
  if (GpsProfile::active()) return;
  serviceLoopback();
  if (rawPhase == RawPhase::Capture && uint32_t(millis() - rawStartedAt) >= kRawDurationMs)
    rawPhase = RawPhase::Dump;
  if (!Serial || Recorder::exporting()) {
    outputLength = outputPosition = 0;
    rawPendingAdvance = 0;  // Unsent raw line will be regenerated, not lost.
    return;
  }
  if (rawPhase != RawPhase::Idle) {
    serviceRawOutput();
    return;
  }
  if (loopPhase != LoopPhase::Idle) {
    reportLoopback();
    return;
  }
  if (printing && outputPosition == outputLength && uint32_t(millis() - lastReportAt) >= 1000) buildStatus();
  flushOutput();
}
bool prepareRecording() {
#if TACTICPOD_REUSABLE
  if(pendingDiagnostic || GpsConfig::active() || GpsRate::active() || GpsUartScan::active() ||
     GpsUartScan::faulted() || rawPhase!=RawPhase::Idle || loopPhase!=LoopPhase::Idle ||
     (GpsProfile::active() && !GpsProfile::automaticStartup()))return false;
  if(passiveFaulted())return false;
  if(suspended)resume();
  if(resumeAfterBoot)return true;
  // Retry only after all existing diagnostic owners have been excluded.
  if(GpsPower::controller().failed())GpsPower::controller().beginWake(millis());
  profileFailed=false;
  if(!GpsPower::controller().active() && !profileRequested && !profileRunning) {
    profileRequested=true;profileRequestedAt=millis();
    if(GpsProfile::active())profileRunning=true;
  }
  return true;
#else
  return true;
#endif
}
bool recordingReady() {
#if TACTICPOD_REUSABLE
  return !suspended && !GpsPower::controller().active() && !GpsPower::controller().failed() &&
    !startupPending && !profileRequested && !profileRunning && GpsProfile::currentVerified();
#else
  return true;
#endif
}
bool preparationFailed() {
#if TACTICPOD_REUSABLE
  return profileFailed || startupNoCommunication;
#else
  return false;
#endif
}
bool handleCommand(const char* line) {
#if TACTICPOD_REUSABLE
  if(!strcmp(line,"GPS UART STATUS")){
    if(Recorder::exporting())return true;
    else if(rawPhase!=RawPhase::Idle || loopPhase!=LoopPhase::Idle)
      Serial.println("GPS UART STATUS refused: UART diagnostic output is active.");
    else buildUartStatus();
    return true;
  }
  if(suspended){
    const char* commands[]={"GPS RAW","GPS RATE","GPS SCAN","GPS CONFIG","GPS 10HZ TEST","GPS RESTORE","UART LOOPBACK TEST"};
    for(const char* command:commands)if(!strcmp(line,command)){
      if(passiveFaulted()){
        Serial.println("GPS diagnostic refused: passive UART shutdown failed; reset required.");return true;
      }
      if((!passiveActive() && busy()) || resumeAfterBoot || pendingDiagnostic ||
         Recorder::exclusive() || Tcb3Session::exclusive() ||
         CompactRecorder::capturing() || RamObservations::capturing() || RamObservations::fastImu() ||
         !FlashWriteTest::diagnosticsAllowed()){
        Serial.println("GPS diagnostic refused: recording/flash/UART busy.");return true;
      }
      if(passiveActive()){
        pendingDiagnostic=command;
        if(!strcmp(command,"UART LOOPBACK TEST")){
          if(boot.active())boot.cancel(millis());
          if(standbyObserver.active())standbyObserver.cancel(millis());
          if(chargingObserver.active())chargingObserver.cancel(millis());
        }
        else resume();
        Serial.println("GPS diagnostic queued: preempting boot suspension first.");return true;
      }
      if(!strcmp(command,"UART LOOPBACK TEST")){
        // The existing test requires disconnected GPS wires, so do not wait
        // for a receiver response or send a GPS wake/configuration command.
        Serial1.begin(GpsUartConfig::kNormalBaud);
        GpsUartTx::resetIdle();GpsConfig::resetParser();suspended=false;
        GpsPower::controller().uartDiagnostic();
      }else{
        resume();pendingDiagnostic=command;
        Serial.println("GPS diagnostic queued: waking and verifying receiver first.");return true;
      }
      break;
    }
  }
  if(GpsPower::controller().active() && (!strncmp(line,"GPS ",4) || !strcmp(line,"UART LOOPBACK TEST"))){
    Serial.println("GPS UART wake/recovery active; wait before diagnostics.");return true;
  }
#endif
  if (strcmp(line, "GPS 10HZ TEST") == 0 || strcmp(line, "GPS RESTORE") == 0) {
    const bool test = strcmp(line, "GPS 10HZ TEST") == 0;
    if (rawPhase != RawPhase::Idle || loopPhase != LoopPhase::Idle || GpsRate::active() ||
        GpsUartScan::active() || GpsUartScan::faulted() || GpsConfig::active() ||
        !(test ? GpsProfile::startTest() : GpsProfile::startRestore()))
      Serial.println("GPS profile command refused: recording/flash/UART busy, or snapshot unavailable/already retained. Stop recording; restore a saved test before another test.");
    else {
      startupPending = false; // Explicit TEST/RESTORE takes precedence for this boot.
      outputLength = outputPosition = 0;
    }
    return true;
  }
  if (GpsProfile::active() && (strcmp(line, "GPS CONFIG") == 0 || strcmp(line, "GPS RATE") == 0 ||
      strcmp(line, "GPS SCAN") == 0 || strcmp(line, "GPS RAW") == 0 || strcmp(line, "GPS STATUS") == 0 ||
      strcmp(line, "UART LOOPBACK TEST") == 0)) {
    Serial.println("GPS profile operation active; wait for GPS PROFILE END before another UART diagnostic.");
    return true;
  }
  if (strcmp(line, "GPS CONFIG") == 0) {
    if (rawPhase != RawPhase::Idle || loopPhase != LoopPhase::Idle || GpsRate::active() ||
        GpsUartScan::active() || GpsUartScan::faulted() || !GpsConfig::start())
      Serial.println("GPS CONFIG refused: wait for recording/flash/UART diagnostics to be stopped and idle.");
    else outputLength = outputPosition = 0;
    return true;
  }
  if (GpsConfig::active() && (strcmp(line, "GPS RATE") == 0 || strcmp(line, "GPS SCAN") == 0 ||
      strcmp(line, "GPS RAW") == 0 || strcmp(line, "GPS STATUS") == 0 || strcmp(line, "UART LOOPBACK TEST") == 0)) {
    Serial.println("GPS CONFIG active; wait for GPS CONFIG END before another UART diagnostic.");
    return true;
  }
  if (strcmp(line, "GPS RATE") == 0) {
    if (rawPhase != RawPhase::Idle || loopPhase != LoopPhase::Idle || GpsUartScan::active() || GpsUartScan::faulted() || !GpsRate::start())
      Serial.println("GPS RATE refused: rate/UART diagnostic or CSV export active; wait for its report.");
    else outputLength = outputPosition = 0;
    return true;
  }
  if (GpsRate::active() && (strcmp(line, "GPS SCAN") == 0 || strcmp(line, "GPS RAW") == 0 ||
      strcmp(line, "UART LOOPBACK TEST") == 0 || strcmp(line, "GPS STATUS") == 0)) {
    Serial.println("GPS RATE active; wait for GPS RATE END before another UART diagnostic.");
    return true;
  }
  if (strcmp(line, "GPS SCAN") == 0) {
    if (rawPhase != RawPhase::Idle || loopPhase != LoopPhase::Idle || !uartTxReady() || !GpsUartScan::start())
      Serial.println("GPS SCAN refused: recording/flash/UART busy, scanning or faulted; use RECORD STATUS and wait for STOPPED.");
    else {
      outputLength = outputPosition = 0;
      // Scan only starts with TX complete; its existing semaphore stays free
      // even if disabling UARTE resets the DMA AMOUNT register.
      GpsUartTx::resetIdle();
    }
    return true;
  }
  if ((GpsUartScan::active() || GpsUartScan::faulted()) &&
      (strcmp(line, "GPS RAW") == 0 || strcmp(line, "GPS STATUS") == 0 || strcmp(line, "UART LOOPBACK TEST") == 0)) {
    Serial.println("GPS UART scan active or restoration faulted; wait for GPS SCAN END (or reset if requested).");
    return true;
  }
  if (strcmp(line, "UART LOOPBACK TEST") == 0) {
    if (loopPhase != LoopPhase::Idle || rawPhase != RawPhase::Idle)
      Serial.println("UART LOOPBACK TEST refused: another UART diagnostic is active.");
    else if (Recorder::exporting()) Serial.println("UART LOOPBACK TEST refused during CSV export.");
    else {
      loopSent = loopReceived = loopMismatches = loopDiscarded = 0;
      loopStartedAt = millis(); loopPhase = LoopPhase::Quiet;
      outputLength = outputPosition = 0;
      text("UART LOOPBACK TEST: disconnect GPS TX/RX, bridge XIAO D6 TX to D7 RX. Testing Serial1 at unchanged 38400 baud.\n");
    }
    return true;
  }
  if (loopPhase != LoopPhase::Idle &&
      (strcmp(line, "GPS RAW") == 0 || strcmp(line, "GPS STATUS") == 0)) {
    Serial.println("UART loopback active; wait for its PASS/FAIL report before GPS RAW/STATUS.");
    return true;
  }
  if (strcmp(line, "GPS RAW") == 0) {
    if (rawPhase != RawPhase::Idle) Serial.println("GPS RAW already active or awaiting output; capture not restarted.");
    else if (Recorder::exporting()) Serial.println("GPS RAW refused during CSV export; UART reception continues.");
    else {
      rawTotal = rawValidSentences = 0;
      rawStored = rawCursor = rawPendingAdvance = 0;
      outputLength = outputPosition = 0;
      rawValidator = TinyGPSPlus();
      rawStartedAt = millis(); rawPhase = RawPhase::Capture;
      text("GPS RAW: capturing UART at 38400 baud for 10 seconds in RAM; escaped data and summary follow. GPS configuration unchanged.\n");
    }
    return true;
  }
  if (strcmp(line, "GPS ON") == 0) {
    printing = true; lastReportAt = millis();
#if TACTICPOD_REUSABLE
    Serial.println(suspended?"GPS printing ON (cached while suspended; no receiver wake).":
                            "GPS printing ON (once per second); UART reception stays at 38400 baud.");
#else
    Serial.println("GPS printing ON (once per second); UART reception stays at 38400 baud.");
#endif
    return true;
  }
  if (strcmp(line, "GPS OFF") == 0) {
    printing = false;
    if (rawPhase == RawPhase::Idle && loopPhase == LoopPhase::Idle) outputLength = outputPosition = 0;
#if TACTICPOD_REUSABLE
    Serial.println(suspended?"GPS printing OFF; receiver remains suspended.":"GPS printing OFF; UART reception continues.");
#else
    Serial.println("GPS printing OFF; UART reception continues.");
#endif
    return true;
  }
  if (strcmp(line, "GPS STATUS") == 0) {
    if (rawPhase != RawPhase::Idle) Serial.println("GPS RAW is active; wait for GPS RAW END before requesting GPS STATUS.");
    else if (Recorder::exporting()) Serial.println("GPS STATUS refused during CSV export; UART reception continues.");
    else buildStatus();
    return true;
  }
  return false;
}
// A completed UART fault must not lock the independent IMU/flash recorder.
bool uartScanActive() { return GpsUartScan::active(); }
bool configurationActive() { return GpsConfig::active(); }
bool profileAuditActive() { return GpsProfile::active(); }
bool wakeActive() {
#if TACTICPOD_REUSABLE
  return GpsPower::controller().active();
#else
  return false;
#endif
}
bool exportConflict() {
  return
#if TACTICPOD_REUSABLE
         pendingDiagnostic ||
#endif
         GpsUartScan::active() || GpsConfig::active() ||
         (GpsProfile::active() && !GpsProfile::automaticStartup());
}
bool uartScanBusy() {
#if TACTICPOD_REUSABLE
  if(GpsPower::controller().active())return true;
#endif
  return GpsUartScan::active() || GpsConfig::active() || GpsProfile::active();
}
}
