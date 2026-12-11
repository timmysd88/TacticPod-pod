#pragma once
#include <Arduino.h>
#include <TinyGPS++.h>
#include "gps_config.h"
#include "gps_power.h"

// Passive work owns UARTE0 before Serial1.begin() or after Serial1.end().
namespace GpsBoot {
class Controller {
 public:
  enum class Phase : uint8_t { Listen, Connect, ConnectStart, VersionTx, VersionWait,
    SleepTx, Disconnect, ObserveFlush, Observe, ObserveEnd, Finish, Done, Fault };
  enum class Operation : uint8_t { None, MonVerTx, PmreqTx, RxStart, RxStop,
    RxFlush, BaudStop, Handoff, Shutdown };
  struct Failure {
    Operation operation=Operation::None;
    Phase phase=Phase::Done;
    uint8_t events=0, stopEvents=0;
    bool released=false;
    uint32_t elapsed=0, requested=0, amount=0, stopAmount=0;
  };
  enum Event : uint8_t { TxStarted=1, EndTx=2, TxStopped=4, RxStopped=8, EndRx=16 };
  static constexpr uint32_t kWindowMs=1400, kBootDeadlineMs=6200;
  static constexpr uint32_t kDiscardMs=300, kObserveMs=1500, kObserveDeadlineMs=3500;
  Phase phase=Phase::Done;
  uint32_t rxBytes=0, completedAt=0;
  unsigned polls=0, sleeps=0;
  Failure failure, shutdownFailure;
  bool active() const {return phase<Phase::Done;}
  bool faulted() const {return phase==Phase::Fault;}
  bool transmitFailed() const {return phase==Phase::Done && txError;}
  const char* status() const {return reason;}
  void begin(uint8_t* buffer,TinyGPSPlus& validator,uint32_t now) {
    data=buffer;nmea=&validator;*nmea=TinyGPSPlus();GpsConfig::resetParser();
    phase=Phase::Listen;started=windowAt=now;window=0;awake=false;
    observed=false;observationComplete=false;observationBytes=0;rxError=uartError=txError=false;
    rxBytes=completedAt=polls=sleeps=txSize=0;txPending=false;
    reason="boot passive RX; power unmeasured";
    startHardware(now);
  }
  void observe(uint8_t* buffer,TinyGPSPlus& validator,uint32_t now) {
    data=buffer;nmea=&validator;*nmea=TinyGPSPlus();GpsConfig::resetParser();
    phase=Phase::ObserveFlush;started=at=observeStarted=now;window=0;awake=false;
    observed=false;observationComplete=false;observationBytes=0;rxError=uartError=txError=false;
    rxBytes=completedAt=polls=sleeps=txSize=0;txPending=false;
    reason="standby requested; passive observation pending";
    GpsPower::controller().requested();
    startHardware(now);
  }
 private:
  void startHardware(uint32_t now) {
    digitalWrite(PIN_SERIAL1_TX,HIGH);pinMode(PIN_SERIAL1_TX,OUTPUT);
    pinMode(PIN_SERIAL1_RX,INPUT);
    NVIC_DisableIRQ(UARTE0_UART0_IRQn);
    NRF_UARTE0->INTENCLR=0xffffffffUL;NRF_UARTE0->SHORTS=0;
    NRF_UARTE0->PSEL.TXD=0xffffffffUL;NRF_UARTE0->PSEL.RXD=44;
    NRF_UARTE0->CONFIG=0;NRF_UARTE0->BAUDRATE=baudRegister();
    NRF_UARTE0->ENABLE=UARTE_ENABLE_ENABLE_Enabled;
    startRx(now);
  }
 public:
  void cancel(uint32_t now) {if(active())finish("boot preempted; power unmeasured",now);}
  void onFrame(uint8_t cls,uint8_t id,const uint8_t* p,size_t n,uint32_t now) {
    if(phase!=Phase::VersionWait || uint32_t(now-at)>=650 ||
       uint32_t(now-started)>=kBootDeadlineMs || cls!=10 || id!=4)return;
    // Identify the supported firmware/protocol family, not the module silkscreen.
    bool protocol=false;
    const char expected[]="PROTVER=34.10";
    if(n>=40 && (n-40)%30==0)
      for(size_t i=40;i+30<=n;i+=30)
        if(!memcmp(p+i,expected,sizeof(expected)))protocol=true;
    if(!GpsPower::supported(p,n) || !protocol){
      finish("boot unsupported MON-VER; power unmeasured",now);return;
    }
    GpsPower::sleepPacket(tx);
    send(24,now);phase=Phase::SleepTx;++sleeps;
    reason="boot PMREQ transmitting; power unmeasured";
  }
  void update(uint32_t now) {
    if(!active())return;
    if(phase<=Phase::SleepTx && uint32_t(now-started)>=kBootDeadlineMs)
      finish("boot deadline; power unmeasured",now);
    if(phase>=Phase::ObserveFlush && phase<=Phase::ObserveEnd &&
       uint32_t(now-observeStarted)>=kObserveDeadlineMs)
      finish("passive observation deadline; power unmeasured",now);
    serviceRx(now);
    // A parsed MON-VER response may have started PMREQ using a later millis().
    now=millis();
    if(!active())return;
    if(phase==Phase::Finish){
      if(rx==Rx::Off && NRF_UARTE0->EVENTS_TXSTOPPED &&
         (!txPending || NRF_UARTE0->EVENTS_ENDTX)){
        if(failure.operation!=Operation::None && !failure.released){
          failure.released=true;failure.stopEvents=eventBits();failure.stopAmount=NRF_UARTE0->TXD.AMOUNT;
        }
        NRF_UARTE0->ENABLE=UARTE_ENABLE_ENABLE_Disabled;
        NRF_UARTE0->PSEL.TXD=NRF_UARTE0->PSEL.RXD=0xffffffffUL;
        NVIC_ClearPendingIRQ(UARTE0_UART0_IRQn);
        digitalWrite(PIN_SERIAL1_TX,HIGH);pinMode(PIN_SERIAL1_TX,OUTPUT);
        GpsConfig::resetParser();phase=Phase::Done;completedAt=now;
        if(uartError)GpsPower::controller().uartFault(reason);
        else if(observationComplete && observed)GpsPower::controller().continued();
        else if(observationComplete && !observationBytes && !rxError)GpsPower::controller().noOutput();
        else GpsPower::controller().defer(reason);
      }else if(uint32_t(now-finishAt)>=200){
        capture(shutdownFailure,Operation::Shutdown,now,finishAt);
        phase=Phase::Fault;reason="passive UART shutdown timeout; reset required; power unmeasured";
        GpsPower::controller().uartFault(reason);completedAt=now;
        // Keep DMA storage owned; never disable unacknowledged DMA.
      }
      return;
    }
    if(phase==Phase::Listen){
      if(awake && rx==Rx::Receiving){
        GpsConfig::resetParser();
        phase=Phase::Connect;handoff(now);
        reason="boot awake RX; preparing UART TX";
      }else if(!awake && uint32_t(now-windowAt)>=kWindowMs){
        if(window==3)finish("boot silent/unidentified; power unmeasured",now);
        else if(rx==Rx::Receiving)stopRx(now);
      }
    }else if(phase==Phase::Connect || phase==Phase::Disconnect){
      if(rx==Rx::Off && NRF_UARTE0->EVENTS_TXSTOPPED){
        NRF_UARTE0->ENABLE=UARTE_ENABLE_ENABLE_Disabled;
        NRF_UARTE0->PSEL.TXD=phase==Phase::Connect?43:0xffffffffUL;
        NRF_UARTE0->ENABLE=UARTE_ENABLE_ENABLE_Enabled;
        if(phase==Phase::Connect)phase=Phase::ConnectStart;
        else {phase=Phase::ObserveFlush;at=observeStarted=now;}
        startRx(now);
      }else if(uint32_t(now-at)>=500)faultFinish("boot UART handoff timeout; power unmeasured",now,Operation::Handoff,at);
    }else if(phase==Phase::ConnectStart && rx==Rx::Receiving){
      memset(tx,0,sizeof(tx));GpsPower::packet(tx,10,4,0);
      send(8,now);phase=Phase::VersionTx;++polls;
      reason="boot awake RX; identifying before standby";
    }else if(phase==Phase::VersionTx || phase==Phase::SleepTx){
      if(NRF_UARTE0->EVENTS_ENDTX && NRF_UARTE0->TXD.AMOUNT==txSize){
        txPending=false;
        if(phase==Phase::SleepTx){
          GpsPower::controller().requested();
          digitalWrite(PIN_SERIAL1_TX,HIGH);
          phase=Phase::Disconnect;handoff(now);
          reason="standby requested; passive observation pending";
        }else{phase=Phase::VersionWait;at=now;}
      }else if(NRF_UARTE0->EVENTS_ENDTX || uint32_t(now-at)>=50){
        const Operation op=phase==Phase::VersionTx?Operation::MonVerTx:Operation::PmreqTx;
        capture(failure,op,now,at);shutdownFailure=Failure();txError=true;
        finish("boot TX incomplete; power unmeasured",now);
      }
    }else if(phase==Phase::VersionWait && uint32_t(now-at)>=650)
      finish("boot MON-VER timeout; power unmeasured",now);
    else if(phase==Phase::ObserveFlush && uint32_t(now-at)>=kDiscardMs && rx==Rx::Receiving)
      stopRx(now);
    else if(phase==Phase::Observe && (observed || uint32_t(now-at)>=kObserveMs)){
      phase=Phase::ObserveEnd;
      if(rx==Rx::Starting || rx==Rx::Receiving)stopRx(now);
    }else if(phase==Phase::ObserveEnd && rx==Rx::Off){
      observationComplete=true;
      finish(observed?"continued valid output after standby request; physical power unknown":
             !observationBytes && !rxError?"no output observed after standby request; physical power unknown":
             "passive observation inconclusive; physical power unknown",now);
    }
  }
 private:
  enum class Rx : uint8_t { Starting, Receiving, Stopping, Drain, Flushing, BaudStop, Off };
  Rx rx=Rx::Off;
  uint8_t* data=nullptr;
  TinyGPSPlus* nmea=nullptr;
  uint8_t tx[24]{};
  unsigned window=0,txSize=0,count=0,cursor=0;
  uint32_t started=0,windowAt=0,at=0,rxAt=0,lastRxAt=0,finishAt=0,observeStarted=0;
  bool awake=false,rxSeen=false,flushed=false;
  bool observed=false,observationComplete=false,rxError=false,uartError=false,txError=false,txPending=false;
  uint32_t observationBytes=0;
  const char* reason="boot not started";
  uint32_t baudRegister() const {
    return window%2?UARTE_BAUDRATE_BAUDRATE_Baud9600:UARTE_BAUDRATE_BAUDRATE_Baud38400;
  }
  void send(unsigned size,uint32_t now) {
    txSize=size;txPending=true;at=now;
    NRF_UARTE0->EVENTS_ENDTX=0;
    NRF_UARTE0->EVENTS_TXSTARTED=0;
    NRF_UARTE0->EVENTS_TXSTOPPED=0;
    NRF_UARTE0->TXD.PTR=uint32_t(reinterpret_cast<uintptr_t>(tx));
    NRF_UARTE0->TXD.MAXCNT=size;NRF_UARTE0->TASKS_STARTTX=1;
  }
  void startRx(uint32_t now) {
    NRF_UARTE0->RXD.PTR=uint32_t(reinterpret_cast<uintptr_t>(data));
    NRF_UARTE0->RXD.MAXCNT=1024;
    NRF_UARTE0->EVENTS_ENDRX=NRF_UARTE0->EVENTS_RXSTARTED=NRF_UARTE0->EVENTS_RXDRDY=0;
    NRF_UARTE0->EVENTS_RXTO=0;
    NRF_UARTE0->EVENTS_ERROR=0;NRF_UARTE0->ERRORSRC=NRF_UARTE0->ERRORSRC;
    rx=Rx::Starting;rxAt=lastRxAt=now;rxSeen=false;
    NRF_UARTE0->TASKS_STARTRX=1;
  }
  void stopRx(uint32_t now) {
    rx=Rx::Stopping;rxAt=now;
    NRF_UARTE0->EVENTS_RXTO=0;NRF_UARTE0->TASKS_STOPRX=1;
  }
  void handoff(uint32_t now) {
    at=now;NRF_UARTE0->EVENTS_TXSTOPPED=0;NRF_UARTE0->TASKS_STOPTX=1;
    if(rx==Rx::Starting || rx==Rx::Receiving)stopRx(now);
  }
  void finish(const char* why,uint32_t now) {
    if(phase==Phase::Finish)return;
    phase=Phase::Finish;reason=why;finishAt=now;
    digitalWrite(PIN_SERIAL1_TX,HIGH);
    NRF_UARTE0->EVENTS_TXSTOPPED=0;NRF_UARTE0->TASKS_STOPTX=1;
    if(rx==Rx::Starting || rx==Rx::Receiving)stopRx(now);
  }
  uint8_t eventBits() const {
    return (NRF_UARTE0->EVENTS_TXSTARTED?TxStarted:0) |
      (NRF_UARTE0->EVENTS_ENDTX?EndTx:0) |
      (NRF_UARTE0->EVENTS_TXSTOPPED?TxStopped:0) |
      (NRF_UARTE0->EVENTS_RXTO?RxStopped:0) |
      (NRF_UARTE0->EVENTS_ENDRX?EndRx:0);
  }
  void capture(Failure& out,Operation op,uint32_t now,uint32_t start) {
    out=Failure();out.operation=op;out.phase=phase;out.elapsed=uint32_t(now-start);
    out.events=eventBits();out.requested=txSize;out.amount=NRF_UARTE0->TXD.AMOUNT;
  }
  void faultFinish(const char* why,uint32_t now,Operation op,uint32_t start) {
    if(phase==Phase::Finish){
      if(shutdownFailure.operation==Operation::None)capture(shutdownFailure,op,now,start);
      uartError=true;return;
    }
    capture(failure,op,now,start);shutdownFailure=Failure();
    uartError=true;finish(why,now);
  }
  void drain(bool isFlushed) {
    count=NRF_UARTE0->EVENTS_ENDRX?NRF_UARTE0->RXD.AMOUNT:0;
    cursor=0;flushed=isFlushed;rx=Rx::Drain;
    NRF_UARTE0->EVENTS_ENDRX=0;
  }
  void serviceRx(uint32_t now) {
    switch(rx){
      case Rx::Starting:
        if(NRF_UARTE0->EVENTS_RXSTARTED)rx=Rx::Receiving;
        else if(uint32_t(now-rxAt)>=100)faultFinish("passive UART RX start timeout; power unmeasured",now,Operation::RxStart,rxAt);
        break;
      case Rx::Receiving:
        if(NRF_UARTE0->EVENTS_ERROR){
          if(phase==Phase::Observe || phase==Phase::ObserveEnd)rxError=true;
          NRF_UARTE0->ERRORSRC=NRF_UARTE0->ERRORSRC;NRF_UARTE0->EVENTS_ERROR=0;
          *nmea=TinyGPSPlus();GpsConfig::resetParser();
        }
        if(NRF_UARTE0->EVENTS_RXDRDY){
          NRF_UARTE0->EVENTS_RXDRDY=0;rxSeen=true;lastRxAt=now;
        }
        // Stop only at an idle gap or a full DMA buffer, never on a fixed
        // per-byte polling cadence. RXTO precedes draining and FIFO flushing.
        if(NRF_UARTE0->EVENTS_ENDRX || (rxSeen && uint32_t(now-lastRxAt)>=5))stopRx(now);
        break;
      case Rx::Stopping:
        if(NRF_UARTE0->EVENTS_RXTO)drain(false);
        else if(uint32_t(now-rxAt)>=100)faultFinish("passive UART RX stop timeout; power unmeasured",now,Operation::RxStop,rxAt);
        break;
      case Rx::Drain:
        if(count>1024){faultFinish("passive UART RX DMA length invalid; power unmeasured",now,Operation::RxFlush,rxAt);count=0;}
        if(phase==Phase::Finish)cursor=count;
        for(unsigned budget=0;budget<64 && cursor<count;++budget){
          const uint8_t v=data[cursor++];++rxBytes;
          if(phase==Phase::ObserveFlush)continue;
          if(phase==Phase::Observe || phase==Phase::ObserveEnd)++observationBytes;
          if(!GpsConfig::consume(v) && nmea->encode(char(v)) && nmea->time.isUpdated()){
            if(phase==Phase::Observe || phase==Phase::ObserveEnd)observed=true;
            else if(phase==Phase::Listen){awake=true;GpsPower::controller().awake();}
          }
        }
        if(cursor<count)return;
        if(!flushed){
          NRF_UARTE0->RXD.PTR=uint32_t(reinterpret_cast<uintptr_t>(data));
          NRF_UARTE0->RXD.MAXCNT=1024;
          NRF_UARTE0->EVENTS_ENDRX=0;rx=Rx::Flushing;rxAt=now;
          NRF_UARTE0->TASKS_FLUSHRX=1;
        }else{
          rx=Rx::Off;
          if(phase!=Phase::Finish){
            if(phase==Phase::ObserveEnd || phase==Phase::Connect || phase==Phase::Disconnect)return;
            if(phase==Phase::ObserveFlush && uint32_t(now-at)>=kDiscardMs){
              *nmea=TinyGPSPlus();GpsConfig::resetParser();
              phase=Phase::Observe;at=now;
            }
            if(phase==Phase::Listen && !awake && uint32_t(now-windowAt)>=kWindowMs && window<3){
              rx=Rx::BaudStop;rxAt=now;NRF_UARTE0->EVENTS_TXSTOPPED=0;
              NRF_UARTE0->TASKS_STOPTX=1;return;
            }
            startRx(now);
          }
        }
        break;
      case Rx::Flushing:
        if(NRF_UARTE0->EVENTS_ENDRX)drain(true);
        else if(uint32_t(now-rxAt)>=100)faultFinish("passive UART RX flush timeout; power unmeasured",now,Operation::RxFlush,rxAt);
        break;
      case Rx::BaudStop:
        if(NRF_UARTE0->EVENTS_TXSTOPPED){
          rx=Rx::Off;
          if(phase!=Phase::Finish){
            ++window;windowAt=now;NRF_UARTE0->ENABLE=UARTE_ENABLE_ENABLE_Disabled;
            NRF_UARTE0->BAUDRATE=baudRegister();
            NRF_UARTE0->ENABLE=UARTE_ENABLE_ENABLE_Enabled;
            *nmea=TinyGPSPlus();GpsConfig::resetParser();startRx(now);
          }
        }else if(uint32_t(now-rxAt)>=100)faultFinish("passive UART baud TX stop timeout; power unmeasured",now,Operation::BaudStop,rxAt);
        break;
      case Rx::Off:break;
    }
  }
};
}
