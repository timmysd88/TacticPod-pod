#define TACTICPOD_REUSABLE 1
#define TACTICPOD_BATTERY_SIM 1
#define TACTICPOD_TCB3_FLASH_ENABLED 1
#define TCB_SIM_FLASH_BYTES 0x1000000
#define TCB_SIM_USB_CAPACITY 2000000
#define TCB_SIM_CYCLE_HOOK reusableGpsService
#include <stdint.h>
struct ReusableMockFicr { uint32_t DEVICEID[2]; };
ReusableMockFicr reusableMockFicr={{0x89abcdefU,0x01234567U}};
#define NRF_FICR (&reusableMockFicr)
void reusableObservation(const uint8_t*,unsigned);
#define TCB_SIM_OBSERVATION reusableObservation
#include "../tcb3/integration.cpp"
#include "../../src/reset_markers.cpp"
#include "../../src/recording_storage_init.cpp"
#include "../../src/recording_storage_authority.cpp"
#include "../../src/battery_runtime.cpp"
void fillCurrentEpochHeaders(uint32_t first,uint32_t end,uint32_t sessionId,bool close=false){
  uint8_t header[Tcb3::Page];memcpy(header,SPI.memory+0xe000,sizeof(header));
  for(uint32_t at=first,sequence=0;at<end;at+=Tcb3::Sector,++sequence){
    Tcb3::put(header+4,sessionId);Tcb3::put(header+8,0);
    Tcb3::put(header+20,sequence);Tcb3::put(header+120,0x12345000);
    Tcb3::put(header+248,~Tcb3::crc32(header,248));memcpy(SPI.memory+at,header,sizeof(header));
  }
  if(close && end>first){
    uint8_t footer[Tcb3::Page];memset(footer,0xff,sizeof(footer));
    Tcb3::put(footer,Tcb3::Footer);Tcb3::put(footer+4,sessionId);
    Tcb3::put(footer+8,0);Tcb3::put(footer+12,160,2);Tcb3::put(footer+14,0,2);
    Tcb3::put(footer+16,0);Tcb3::put(footer+20,1);
    Tcb3::put(footer+24,Tcb3::get(header+24,8)+1,8);
    for(unsigned i=0;i<4;++i){
      Tcb3::put(footer+32+8*i,0,8);Tcb3::put(footer+64+8*i,0,8);
      Tcb3::put(footer+96+8*i,0,8);
    }
    for(unsigned i=128;i<148;i+=4)Tcb3::put(footer+i,0);
    Tcb3::put(footer+148,0);Tcb3::put(footer+152,0);Tcb3::put(footer+156,0);
    Tcb3::put(footer+248,~Tcb3::crc32(footer,248));Tcb3::put(footer+252,0xc0dec0de);
    memcpy(SPI.memory+end-Tcb3::Sector+15*Tcb3::Page,footer,sizeof(footer));
  }
}
// Recorder tests now receive real UBX replies from the independent receiver
// transaction model. No production GPS readiness check is bypassed.
struct PowerReceiver : ProfileModel::Receiver {
  bool sleeping=false,factoryWake=false,missing=false,rejectBaud=false,ignorePmreq=false,badAfterPmreq=false;
  bool bootOutput=true,bootBadChecksum=false,bootSilentVersion=false,bootBadProtocol=false;
  bool bootOtherSentence=false;
  uint32_t autonomousAt=0,lastBootOutput=0;
  unsigned bootHandled=0;
  unsigned sleeps=0,wakes=0,baudChanges=0;
  PowerReceiver():ProfileModel::Receiver(0){}
  void bootInput(const uint8_t* p,unsigned n){
    if(mockUarte.ENABLE!=8 || mockUarte.RXD.MAXCNT!=1024 || mockUarte.EVENTS_RXTO)return;
    const unsigned count=mockUarte.RXD.AMOUNT;
    if(count+n>1024){++invalid;return;}
    memcpy(reinterpret_cast<uint8_t*>(uintptr_t(mockUarte.RXD.PTR))+count,p,n);
    mockUarte.RXD.AMOUNT=count+n;mockUarte.EVENTS_RXDRDY=1;
    if(count+n==1024)mockUarte.EVENTS_ENDRX=1;
  }
  void bootService(){
    const bool matched=(db[22]==38400 && mockUarte.BAUDRATE==UARTE_BAUDRATE_BAUDRATE_Baud38400) ||
                       (db[22]==9600 && mockUarte.BAUDRATE==UARTE_BAUDRATE_BAUDRATE_Baud9600);
    if(bootHandled<mockUarte.rawWriteCalls && bootHandled<16){
      const unsigned n=mockUarte.rawSizes[bootHandled];
      const uint8_t* p=mockUarte.rawWrites[bootHandled++];
      if(mockUarte.stuckRawTx || missing || !matched)return;
      if(sleeping){++wakes;sleeping=false;}
      if(n==8 && p[2]==10 && p[3]==4 && !bootSilentVersion){
        uint8_t version[100]{};
        memcpy(version,"ROM SPG 5.10 (7b202e)",21);
        memcpy(version+40,scenario==104?"FWVER=SPG 5.20":"FWVER=SPG 5.10",14);
        memcpy(version+70,bootBadProtocol?"PROTVER=34.20":"PROTVER=34.10",13);
        const unsigned size=makeUbx(10,4,version,sizeof(version));
        bootInput(configFrame,size);
      }else if(n==24 && p[2]==2 && p[3]==0x41){
        uint8_t expected[24];GpsPower::sleepPacket(expected);
        if(memcmp(p,expected,24))++invalid;
        ++sleeps;if(!ignorePmreq)sleeping=true;
        if(badAfterPmreq)bootBadChecksum=true;
      }else if(n!=8 || p[2]!=10 || p[3]!=4)++invalid;
    }
    if(!passiveActive() || sleeping || missing || !bootOutput || !matched ||
       millis()<autonomousAt || uint32_t(millis()-lastBootOutput)<500)return;
    prepareRateNmea(false,millis(),false,false,!bootBadChecksum);
    if(bootOtherSentence)prepareNmea("",true);
    bootInput(reinterpret_cast<const uint8_t*>(sentence),strlen(sentence));
    Serial1.rx="";lastBootOutput=millis();
  }
  void service(){
    bootService();
    if(handled>=Serial1.writeCalls || handled>=256)return;
    const uint8_t* p=Serial1.writes[handled];const unsigned n=Serial1.writeSizes[handled];
    if(n==24 && p[2]==2 && p[3]==0x41){
      uint8_t a=0,b=0;for(unsigned i=2;i<22;++i){a+=p[i];b+=a;}
      if(p[4]!=16 || p[5] || p[6] || p[7] || p[8] || p[9] ||
         read(p+10,4) || read(p+14,4)!=6 || read(p+18,4)!=8 || a!=p[22] || b!=p[23])++invalid;
      ++handled;++sleeps;if(!ignorePmreq)sleeping=true;
      if(badAfterPmreq)bootBadChecksum=true;
      return;
    }
    if((n==1 || n==2) && p[0]==0xff && (n==1 || p[1]==0xff)){
      ++handled;++wakes;
      if(sleeping){memcpy(db,ProfileModel::initial,sizeof(db));if(factoryWake)db[22]=9600;}
      sleeping=false;return;
    }
    if(sleeping || missing || Serial1.baud!=db[22]){++handled;return;}
    if(n==20 && p[2]==6 && p[3]==0x8a && p[6]==0){
      ++handled;
      uint8_t a=0,b=0;for(unsigned i=2;i<18;++i){a+=p[i];b+=a;}
      if(p[4]!=12 || p[5] || p[7]!=1 || p[8] || p[9] ||
         read(p+10,4)!=0x40520001 || read(p+14,4)!=38400 || p[18]!=a || p[19]!=b){++invalid;return;}
      if(rejectBaud){ack(false);return;}
      db[22]=38400;++baudChanges;return; // Deliberately lose baud-change ACK.
    }
    ProfileModel::Receiver::service();
  }
} reusableReceiver;
bool reusableGpsEnabled=true;
void reusableGpsService(){
  if(!reusableGpsEnabled)return;
  reusableReceiver.service(); // Process outbound PMREQ even when the MCU UART just stopped.
  if(suspended || reusableReceiver.sleeping || reusableReceiver.missing || Serial1.baud!=reusableReceiver.db[22])return;
  if(!receivedValid || uint32_t(millis()-lastValidAt)>1000)validFix();
}
uint8_t protectedPrefix[0x39000],newWire[200000];unsigned newWireSize=0;
uint32_t reusableInfo[24]{};
void reusableObservation(const uint8_t* p,unsigned n){
  if(TcbDetail::owned && !TcbDetail::finishing && CompactRecorder::capturing()){
    if(newWireSize+n>sizeof(newWire))return;
    memcpy(newWire+newWireSize,p,n);newWireSize+=n;
  }
}
extern "C" unsigned reusableInit(){
  memset(SPI.memory,255,sizeof(SPI.memory));memset(SPI.finalSector,255,sizeof(SPI.finalSector));
  memset(SPI.memory+0xfff000,0xa5,4096);return 0;
}
extern "C" unsigned reusableCase(unsigned c){
  using namespace TcbDetail;
  memcpy(protectedPrefix,SPI.memory,sizeof(protectedPrefix));
  if(c==4)SPI.memory[0x3c040]=0;
  if(c==5)fillCurrentEpochHeaders(0x3c000,Tcb3Test::WriteEnd,61);
  Serial.connected=false;setup();startupPending=false;waitIdle();Serial.connected=true; // Commands arrive over an open port, which also holds standby off.
  if(owned || pending || SPI.programs || SPI.enables || RamObservations::capturing())return 1;
  if(!Tcb3Session::guardCommand("RECORD START") || !Tcb3Session::guardCommand("RECORD ERASE") ||
     !Tcb3Session::guardCommand("RECORD ERASE CONFIRM") || !Tcb3Session::guardCommand("ERASE FFF000"))return 2;
  Recorder::handleCommand("RECORD START");Recorder::handleCommand("RECORD ERASE");Recorder::handleCommand("RECORD ERASE CONFIRM");
  if(Recorder::recording() || Recorder::exclusive())return 6;
  if(SPI.programs || SPI.erases || SPI.enables)return 3;
  BatteryRuntime::inject(4000,true);
  if(c==1 || c==2){
    BatteryRuntime::monitor().calibrate(1000000);BatteryRuntime::monitor().cell(true);
    for(unsigned n=0;n<40000;++n)cycle();
    if(!BatteryRuntime::monitor().trusted(MonotonicClock::now()))return 4;
  }
  if(c==3)BatteryRuntime::monitor().cell(true); // Not calibrated: refusal, not shutdown.
  if(c==13){ // Button-style until-stop session: no time cap, finalises only on an explicit stop.
    mockImuReadCostUs=30;noiseEnabled=1;SPI.programDelayMs=10;waitIdle();
    Tcb3Session::handleCommand("TCB DURATION 4");
    if(!Tcb3Session::startFromButton() || Tcb3Session::startFromButton())return 40;
    for(unsigned n=0;n<200000 && pending && !owned && !locked;++n)cycle();
    if(!owned || locked)return 41;
    const uint64_t start=testStartedUs;unsigned rmcAt=0,ggaAt=0;
    while(owned && !finishing && MonotonicClock::now()-start<9000000){
      unsigned elapsed=unsigned(MonotonicClock::now()-start);
      if(elapsed>=rmcAt){rateFrame(false,rmcAt/1000,true);rmcAt+=100000;}
      if(elapsed>=ggaAt){rateFrame(true,ggaAt/1000,true);ggaAt+=1000000;}
      cycle();
    }
    if(!owned || finishing || !Tcb3Session::recording())return 42; // Past the 4 s timed cap, still recording.
    Tcb3Session::handleCommand("TCB STOP");
    for(unsigned n=0;n<400000 && (owned || finishing);++n)cycle();
    if(owned || locked || !store.stats.finished || reason!=Tcb3::Reason::Clean)return 43;
    cycle();if(Tcb3Session::freeSectors()==0)return 44;
    reusableInfo[0]=store.stats.next;
    return SPI.violations?45:0;
  }
  unsigned sessions=c==0?3:1;
  if(c==11){Serial.connected=true;SerialConsole::printMenu();if(!strstr(Serial.output,"BAT STATUS"))return 21;}
  mockImuReadCostUs=30;noiseEnabled=1;SPI.programDelayMs=10;
  if(c==8)advanceUs(0xffffffffU-uint32_t(MonotonicClock::now())-4000000U);
  for(unsigned run=0;run<sessions;++run){
    waitIdle();Tcb3Session::handleCommand((c==1 || c==2)?"TCB DURATION 30":c==8?"TCB DURATION 8":"TCB DURATION 4");
    if(sessionSeconds!=((c==1 || c==2)?30U:c==8?8U:4U))return 5;
    Tcb3Session::handleCommand("TCB START");
    for(unsigned n=0;n<200000 && pending && !owned && !locked;++n)cycle();
    if(c==3)return !owned && !pending && !SPI.programs && !BatteryRuntime::monitor().s.stop?0:6;
    if(c==4)return owned && !locked && SPI.erases==1?0:7;
    if(c==5)return !owned && !pending && !SPI.programs && !SPI.enables &&
      store.stats.next==Tcb3Test::WriteEnd && store.stats.full?0:8;
    if(!owned || locked || store.stats.session<58 || store.initialAddress()<0x39000)return 9;
    const uint64_t start=testStartedUs;
    Tcb3Session::handleCommand("TCB START");if(testStartedUs!=start || !owned)return 10;
    Tcb3Session::handleCommand("BAT MODE CELL");
    if(c==0 && BatteryRuntime::monitor().s.cell)return 11; // Config cannot change during capture.
    if(c==7){
      advanceUs(5000000);Tcb3Session::update(false);advanceUs(60001000);Tcb3Session::update(false);
      return locked && !CompactRecorder::capturing() && !SPI.programs?0:12;
    }
    unsigned rmcAt=0,ggaAt=0,batAt=0;
    while(owned && !locked && MonotonicClock::now()-start<40000000){
      unsigned elapsed=unsigned(MonotonicClock::now()-start);
      if(c==11 && elapsed>=batAt){SerialConsole::handleCommand("BAT STATUS");batAt+=1000000;}
      if(c==1 && elapsed>=5000000)BatteryRuntime::inject(3400,true);
      if(c==2 && elapsed>=5000000)BatteryRuntime::inject(3200,true);
      if(c==9)BatteryRuntime::inject(2500,true); // USB-only phantom low never stops.
      if(elapsed>=rmcAt){rateFrame(false,rmcAt/1000,true);rmcAt+=100000;}
      if(elapsed>=ggaAt){rateFrame(true,ggaAt/1000,true);ggaAt+=1000000;}
      cycle();
      if((c==6 || c==12) && pageOpen && pageSent>=64 && (c==6 || store.stats.blocks>=1)){
        abortPage(nullptr);reusableInfo[0]=store.stats.next;return 0;
      }
      if(c==10 && elapsed>=1000000 && !finishing)Tcb3Session::noteMissed(1);
    }
    if(!store.stats.finished || owned)return 13;
    if(c==10)return locked && storeMissed==1 && reason==Tcb3::Reason::Deadline?0:14;
    if(locked || CompactRecorder::stats().rejected || storeMissed)return 15;
    if((c==1 || c==2) && (stopUs-start>=30000000 || !store.stats.committed[3]))return 16;
    if(c==0 || c==8 || c==9){
      if(stopUs-start<captureLimit() || stopUs-start>captureLimit()+10000)return 17;
    }
    waitIdle();
  }
  if(c==1 || c==2){
    unsigned before=SPI.programs;
    Tcb3Session::handleCommand("TCB START");if(owned || pending || SPI.programs!=before)return 22;
    BatteryRuntime::inject(4000,true);
    for(unsigned n=0;n<30;++n){advanceUs(1000000);Tcb3Session::update(false);}
    if(!BatteryRuntime::monitor().mayStart(MonotonicClock::now()) || owned || pending || SPI.programs!=before)return 23;
  }
  if(memcmp(protectedPrefix,SPI.memory,sizeof(protectedPrefix)) ||
     (c==9?SPI.erases>1:SPI.erases!=0) || SPI.violations)return 18;
  for(unsigned a=0xfff000;a<0x1000000;++a)if(SPI.memory[a]!=0xa5)return 19;
  reusableInfo[0]=store.stats.next;reusableInfo[1]=SPI.programs;reusableInfo[2]=newWireSize;
  reusableInfo[3]=maxServiceUs;reusableInfo[4]=store.stats.maxBlockMs;reusableInfo[5]=store.stats.session;
  reusableInfo[7]=unsigned(stopUs-testStartedUs);reusableInfo[8]=CompactRecorder::stats().inputHigh;
  reusableInfo[9]=CompactRecorder::stats().outputHigh;
  Serial.connected=true;Serial.freeSpace=31;captureUsb=true;Tcb3Session::handleCommand("TCB READ");
  for(unsigned n=0;n<300000 && Tcb3Session::exporting();++n){
    if(c==11 && n%100==0)SerialConsole::handleCommand("BAT STATUS"); // Must inject no text into TPX3.
    cycle();
  }
  reusableInfo[6]=usbSize;
  return Tcb3Session::exporting() || !usbSize || Serial.overfilledWrites?20:0;
}

extern "C" unsigned reusableFull(){
  using namespace TcbDetail;
  fillCurrentEpochHeaders(0x3c000,0xff3000,61,true); // Leave twelve recording sectors for finalisation.
  Serial.connected=false;setup();startupPending=false;waitIdle();Serial.connected=true;
  BatteryRuntime::inject(4000,true);
  Tcb3Session::handleCommand("TCB DURATION UNLIMITED");
  Tcb3Session::handleCommand("TCB START");
  for(unsigned n=0;n<200000 && pending && !owned && !locked;++n)cycle();
  if(!owned || locked || store.initialAddress()!=0xff3000)return 1;
  unsigned random=1;bool sawQueues=false;
  for(unsigned block=0;block<5 && !finishing;++block){
    for(unsigned i=0;i<256 && !finishing;++i){
      uint8_t event[32]={4,1,32,0};
      Tcb3::put(event+4,MonotonicClock::now(),8);
      random=random*1664525U+1013904223U;Tcb3::put(event+12,1+(random&0x7fff),2);
      event[14]=(random>>16)&3;event[15]=(random>>18)%5;
      random=random*1664525U+1013904223U;Tcb3::put(event+16,random);
      random=random*1664525U+1013904223U;Tcb3::put(event+20,random);
      random=random*1664525U+1013904223U;Tcb3::put(event+24,(uint64_t(random)<<32)|~random,8);
      Tcb3Session::observation(4);
      if(finishing)break;
      CompactRecorder::observe(event,sizeof(event));
      if(CompactRecorder::stats().fault || newWireSize+sizeof(event)>sizeof(newWire))return 2;
      memcpy(newWire+newWireSize,event,sizeof(event));newWireSize+=sizeof(event);
      const auto q=CompactRecorder::stats();sawQueues|=q.inputUsed==2 && q.outputReady==2;
    }
    if(finishing)break;
    if(block<4){
      advanceUs(2000001);CompactRecorder::update();
      if(block<3){
        const unsigned expected=block?block:1;
        for(unsigned n=0;n<100000 && CompactRecorder::stats().outputReady<expected;++n)
          CompactRecorder::update();
        if(CompactRecorder::stats().outputReady<expected)return 3;
      }
      if(block==0){
        for(unsigned n=0;n<200000 && !store.stats.blocks && !locked;++n){
          advanceUs(1000);CompactRecorder::update();Tcb3Session::update();
        }
        if(store.stats.blocks!=1 || finishing || locked)return 4;
      }
    }
  }
  for(unsigned n=0;n<400000 && !finishing && !locked;++n){
    advanceUs(1000);CompactRecorder::update();Tcb3Session::update();
    const auto q=CompactRecorder::stats();sawQueues|=q.inputUsed==2 && q.outputReady==2;
  }
  if(!finishing || reason!=Tcb3::Reason::Full || !sawQueues)return 5;
  for(unsigned n=0;n<400000 && owned && !locked;++n){
    advanceUs(1000);CompactRecorder::update();Tcb3Session::update();
  }
  const auto q=CompactRecorder::stats();
  if(owned || locked || !store.stats.finished || q.capturing || q.inputUsed || q.outputReady ||
     q.rejected || storeMissed || !store.stats.full || store.stats.committed[3]!=newWireSize/32)return 6;
  const unsigned programs=SPI.programs;
  for(unsigned n=0;n<10000;++n)cycle();
  if(owned || pending || CompactRecorder::capturing() || SPI.programs!=programs)return 7;
  waitIdle();Serial.connected=true;Serial.freeSpace=31;captureUsb=true;
  if(!dump.beginSession(port,store.stats.session,store.initialAddress(),store.stats.next))return 8;
  exportSent=0;dumping=true;if(!lineAt)lineSize=0;
  for(unsigned n=0;n<300000 && Tcb3Session::exporting();++n)cycle();
  if(Tcb3Session::exporting() || !usbSize || SPI.erases || SPI.violations || Serial.overfilledWrites)return 8;
  for(unsigned a=0xfff000;a<0x1000000;++a)if(SPI.memory[a]!=0xa5)return 9;
  reusableInfo[0]=store.stats.next;reusableInfo[1]=SPI.programs;reusableInfo[2]=newWireSize;
  reusableInfo[3]=store.stats.session;reusableInfo[4]=store.stats.pages;reusableInfo[5]=store.stats.blocks;
  reusableInfo[6]=usbSize;reusableInfo[7]=store.freeDataPages();
  return 0;
}
