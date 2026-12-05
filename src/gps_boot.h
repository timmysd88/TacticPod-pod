#pragma once
#include <Arduino.h>
#include <TinyGPS++.h>
#include "gps_config.h"
#include "gps_power.h"

// Boot owns UARTE0 before Serial1.begin(). No BSP shutdown or wake bytes.
namespace GpsBoot {
class Controller {
 public:
  enum class Phase : uint8_t { Listen, VersionTx, VersionWait, SleepTx, Finish, Done, Fault };
  Phase phase=Phase::Done;
  uint32_t rxBytes=0, completedAt=0;
  unsigned polls=0, sleeps=0;
  bool active() const {return phase<Phase::Done;}
  bool faulted() const {return phase==Phase::Fault;}
  const char* status() const {return reason;}
  void begin(uint8_t* buffer,TinyGPSPlus& validator,uint32_t now) {
    data=buffer;nmea=&validator;*nmea=TinyGPSPlus();GpsConfig::resetParser();
    phase=Phase::Listen;started=windowAt=now;window=0;awake=false;slept=false;
    rxBytes=completedAt=polls=sleeps=0;reason="boot passive RX; power unmeasured";
    digitalWrite(PIN_SERIAL1_TX,HIGH);pinMode(PIN_SERIAL1_TX,OUTPUT);
    pinMode(PIN_SERIAL1_RX,INPUT);
    NVIC_DisableIRQ(UARTE0_UART0_IRQn);
    NRF_UARTE0->INTENCLR=0xffffffffUL;NRF_UARTE0->SHORTS=0;
    NRF_UARTE0->PSEL.TXD=0xffffffffUL;NRF_UARTE0->PSEL.RXD=44;
    NRF_UARTE0->CONFIG=0;NRF_UARTE0->BAUDRATE=baudRegister();
    NRF_UARTE0->ENABLE=UARTE_ENABLE_ENABLE_Enabled;
    startRx(now);
  }
  void cancel(uint32_t now) {if(active())finish("boot preempted; power unmeasured",now);}
  void onFrame(uint8_t cls,uint8_t id,const uint8_t* p,size_t n,uint32_t now) {
    if(phase!=Phase::VersionWait || uint32_t(now-at)>=650 ||
       uint32_t(now-started)>=4800 || cls!=10 || id!=4)return;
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
    if(phase!=Phase::Finish && uint32_t(now-started)>=4800)
      finish("boot deadline; power unmeasured",now);
    if(phase==Phase::Finish && uint32_t(now-finishAt)>=200){
      phase=Phase::Fault;reason="boot UART shutdown timeout; reset required; power unmeasured";
      completedAt=now;return; // Keep DMA storage owned; never disable unacknowledged DMA.
    }
    serviceRx(now);
    if(!active())return;
    if(phase==Phase::Finish){
      if(rx==Rx::Off && NRF_UARTE0->EVENTS_TXSTOPPED){
        NRF_UARTE0->ENABLE=UARTE_ENABLE_ENABLE_Disabled;
        NRF_UARTE0->PSEL.TXD=NRF_UARTE0->PSEL.RXD=0xffffffffUL;
        NVIC_ClearPendingIRQ(UARTE0_UART0_IRQn);
        digitalWrite(PIN_SERIAL1_TX,HIGH);pinMode(PIN_SERIAL1_TX,OUTPUT);
        GpsConfig::resetParser();phase=Phase::Done;completedAt=now;
        if(slept)GpsPower::controller().asleep();
        else GpsPower::controller().defer(reason);
      }
      return;
    }
    if(phase==Phase::Listen){
      if(awake && rx==Rx::Receiving){
        GpsConfig::resetParser();
        memset(tx,0,sizeof(tx));GpsPower::packet(tx,10,4,0);
        NRF_UARTE0->PSEL.TXD=43; // UART idle HIGH takes over the preloaded HIGH latch.
        send(8,now);phase=Phase::VersionTx;++polls;
        reason="boot awake RX; identifying before standby";
      }else if(!awake && uint32_t(now-windowAt)>=1400){
        if(window==2)finish("boot silent/unidentified; power unmeasured",now);
        else if(rx==Rx::Receiving)stopRx(now);
      }
    }else if(phase==Phase::VersionTx || phase==Phase::SleepTx){
      if(NRF_UARTE0->EVENTS_ENDTX && NRF_UARTE0->TXD.AMOUNT==txSize){
        if(phase==Phase::SleepTx){
          slept=true;finish("boot standby requested; current unmeasured",now);
        }else{phase=Phase::VersionWait;at=now;}
      }else if(uint32_t(now-at)>=50)finish("boot TX incomplete; power unmeasured",now);
    }else if(phase==Phase::VersionWait && uint32_t(now-at)>=650)
      finish("boot MON-VER timeout; power unmeasured",now);
  }
 private:
  enum class Rx : uint8_t { Starting, Receiving, Stopping, Drain, Flushing, BaudStop, Off };
  Rx rx=Rx::Off;
  uint8_t* data=nullptr;
  TinyGPSPlus* nmea=nullptr;
  uint8_t tx[24]{};
  unsigned window=0,txSize=0,count=0,cursor=0;
  uint32_t started=0,windowAt=0,at=0,rxAt=0,lastRxAt=0,finishAt=0;
  bool awake=false,slept=false,rxSeen=false,flushed=false;
  const char* reason="boot not started";
  uint32_t baudRegister() const {
    return window==1?UARTE_BAUDRATE_BAUDRATE_Baud9600:UARTE_BAUDRATE_BAUDRATE_Baud38400;
  }
  void send(unsigned size,uint32_t now) {
    txSize=size;at=now;NRF_UARTE0->EVENTS_ENDTX=0;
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
  void finish(const char* why,uint32_t now) {
    if(phase==Phase::Finish)return;
    phase=Phase::Finish;reason=why;finishAt=now;
    digitalWrite(PIN_SERIAL1_TX,HIGH);
    NRF_UARTE0->EVENTS_TXSTOPPED=0;NRF_UARTE0->TASKS_STOPTX=1;
    if(rx==Rx::Starting || rx==Rx::Receiving)stopRx(now);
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
        else if(uint32_t(now-rxAt)>=100)finish("boot RX start timeout; power unmeasured",now);
        break;
      case Rx::Receiving:
        if(NRF_UARTE0->EVENTS_ERROR){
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
        else if(uint32_t(now-rxAt)>=100)finish("boot RX stop timeout; power unmeasured",now);
        break;
      case Rx::Drain:
        if(count>1024){finish("boot RX DMA length invalid; power unmeasured",now);count=0;}
        if(phase==Phase::Finish)cursor=count;
        for(unsigned budget=0;budget<64 && cursor<count;++budget){
          const uint8_t v=data[cursor++];++rxBytes;
          if(!GpsConfig::consume(v) && nmea->encode(char(v)) && nmea->time.isUpdated())awake=true;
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
            if(phase==Phase::Listen && !awake && uint32_t(now-windowAt)>=1400 && window<2){
              rx=Rx::BaudStop;rxAt=now;NRF_UARTE0->EVENTS_TXSTOPPED=0;
              NRF_UARTE0->TASKS_STOPTX=1;return;
            }
            startRx(now);
          }
        }
        break;
      case Rx::Flushing:
        if(NRF_UARTE0->EVENTS_ENDRX)drain(true);
        else if(uint32_t(now-rxAt)>=100)finish("boot RX flush timeout; power unmeasured",now);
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
        }else if(uint32_t(now-rxAt)>=100)finish("boot baud TX stop timeout; power unmeasured",now);
        break;
      case Rx::Off:break;
    }
  }
};
}
