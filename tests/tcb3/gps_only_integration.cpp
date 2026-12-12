// GPS-only compile-time profile through the production main loop, TCB3 session, compressor and store.
// The 100 Hz profile keeps its assertions in integration.cpp; nothing here weakens them.
#define TACTICPOD_PROFILE_GPS_ONLY 1
#include "integration.cpp"

uint32_t gpsOnlyInfo[24]{};

static void clearSerial(){Serial.used=0;Serial.output[0]=0;}
static void runMs(uint32_t ms){for(const uint32_t at=mockTime;uint32_t(mockTime-at)<ms;)cycle();}

static void collect(){
  using namespace TcbDetail;
  gpsOnlyInfo[0]=observedImu;gpsOnlyInfo[1]=observedRmc;gpsOnlyInfo[2]=observedGga;
  gpsOnlyInfo[3]=store.stats.committed[0];gpsOnlyInfo[4]=store.stats.committed[1];gpsOnlyInfo[5]=store.stats.committed[2];
  gpsOnlyInfo[6]=mockImuAxisReads;gpsOnlyInfo[7]=mockImuOffReads;gpsOnlyInfo[8]=mockImuBegins;
  gpsOnlyInfo[9]=mockImuPowerDowns;gpsOnlyInfo[10]=mockImuOn?1:0;gpsOnlyInfo[11]=mockImuCtrl1Xl;
  gpsOnlyInfo[12]=mockImuCtrl2G;gpsOnlyInfo[13]=storeMissed;gpsOnlyInfo[14]=CompactRecorder::stats().rejected;
  gpsOnlyInfo[15]=store.stats.blocks;gpsOnlyInfo[16]=store.stats.pages;gpsOnlyInfo[17]=maxServiceUs;
  gpsOnlyInfo[18]=store.stats.maxBlockMs;gpsOnlyInfo[19]=RamObservations::stats(1).dropped;
}

static bool imuQuiet(){return !mockImuOn && !mockImuCtrl1Xl && !mockImuCtrl2G && !mockImuAxisReads && !mockImuOffReads;}

static void bootGpsOnly(){
  memset(SPI.memory,255,sizeof(SPI.memory));memset(SPI.finalSector,255,sizeof(SPI.finalSector));
  Serial.connected=false;setup();startupPending=false;waitIdle();
}

static unsigned startTcb(){
  using namespace TcbDetail;
  Tcb3Session::handleCommand("TCB START");
  for(unsigned n=0;n<200000 && !owned && !locked;++n)cycle();
  return owned && !locked ? 0 : 1;
}

static void feedGps(uint32_t ms,uint32_t& nextRmc,uint32_t& nextGga,uint32_t start){
  const uint32_t elapsed=uint32_t(mockTime-start);
  (void)ms;
  if(elapsed>=nextRmc){rateFrame(false,nextRmc,true);nextRmc+=100;}
  if(elapsed>=nextGga){rateFrame(true,nextGga,true);nextGga+=1000;}
}

// 0 15 s record  1 power-down in idle/BLE/USB-style states  2 deadline watchdog  3 IMU failure does not block
// 4 factory diagnostic wake then re-power-down  5 legacy RECORD START refused, IMU commands refused
// (power loss, multi-session append, capacity and exports run under the GPS-only profile in
// tests/reusable/integration_gps_only.cpp) and a second session  7 short recording
extern "C" unsigned gpsOnlyCase(unsigned scenario){
  using namespace TcbDetail;
  if(scenario==3)mockImuBeginStatus=1;
  bootGpsOnly();
  if(scenario!=3 && !imuQuiet())return 100;
  if(scenario==3 && (mockImuOn || mockImuCtrl1Xl || mockImuCtrl2G || mockImuAxisReads))return 101;
  RamObservations::handleCommand("OBS START");
  if(scenario==5){
    clearSerial();
    SerialConsole::handleCommand("RECORD START");
    if(Recorder::recording() || !strstr(Serial.output,"GPS-only firmware has no IMU recording"))return 50;
    clearSerial();
    SerialConsole::handleCommand("IMU ON");
    if(!strstr(Serial.output,"IMU unavailable") || mockImuOn || mockImuBegins>1)return 51;
    clearSerial();
    SerialConsole::handleCommand("IMU OFF");
    if(!strstr(Serial.output,"IMU unavailable"))return 52;
    for(unsigned n=0;n<2000;++n)cycle();
    collect();return imuQuiet()?0:53;
  }
  if(scenario==4){
    const unsigned begins=mockImuBegins,downs=mockImuPowerDowns;
    Serial.connected=true;Serial.freeSpace=100000;clearSerial();
    SerialConsole::handleCommand("FACTORY DIAG");
    for(unsigned n=0;n<400000 && factoryOutputActive;++n)cycle();
    if(factoryOutputActive)return 40;
    collect();gpsOnlyInfo[20]=begins;gpsOnlyInfo[21]=downs;gpsOnlyInfo[22]=Serial.used;gpsOnlyInfo[23]=factoryOutputActive;
    if(mockImuBegins!=begins+1 || mockImuPowerDowns!=downs+2)return 41; // CTRL1_XL and CTRL2_G;
    if(mockImuOn || mockImuCtrl1Xl || mockImuCtrl2G)return 42;
    if(!strstr(Serial.output,"FACTORY IMU PASS"))return 43;
    // A failing IMU must be reported accurately and still leave the sensor powered down.
    mockImuBeginStatus=1;clearSerial();
    SerialConsole::handleCommand("FACTORY DIAG");
    for(unsigned n=0;n<400000 && factoryOutputActive;++n)cycle();
    if(!strstr(Serial.output,"FACTORY IMU FAIL") || mockImuOn || mockImuCtrl1Xl || mockImuCtrl2G)return 44;
    mockImuBeginStatus=0;
    if(startTcb())return 45; // diagnostics do not wedge recording
    runMs(500);Tcb3Session::handleCommand("TCB STOP");
    for(unsigned n=0;n<400000 && owned;++n)cycle();
    collect();return mockImuAxisReads?46:0;
  }
  if(startTcb())return 1;
  recordingExpected=true;expectedSize=observedImu=observedRmc=observedGga=0;
  uint32_t start=mockTime,nextRmc=0,nextGga=0;
  unsigned duration=scenario==7?2000:15000;
  if(scenario==2)duration=3000;
  if(scenario==1)SPI.programDelayMs=10;
  if(scenario==1)duration=60000;
  bool stalled=false;
  while(uint32_t(mockTime-start)<duration && owned && !finishing && !locked){
    feedGps(0,nextRmc,nextGga,start);
    cycle();
    if(scenario==2 && !stalled && uint32_t(mockTime-start)>=1500){
      stalled=true;advanceUs(30000); // a >20 ms main-loop stall while recording, as an IMU deadline miss would
    }
  }
  if(scenario!=2)Tcb3Session::handleCommand("TCB STOP");
  recordingExpected=false;
  for(unsigned n=0;n<1000000 && owned && !locked;++n)cycle();
  RamObservations::handleCommand("OBS STOP");
  collect();
  if(scenario==2){return stalled && storeMissed>=1 && !owned ? 0 : 20;}
  if(SPI.erases || SPI.violations || locked || owned || !store.stats.finished)return 2;
  if(!imuQuiet())return 3;
  if(observedImu || store.stats.committed[0])return 4;
  if(scenario==0 && (observedRmc!=150 || observedGga!=15 || CompactRecorder::stats().rejected || storeMissed))return 5;
  if(scenario==1 && (observedRmc!=600 || observedGga!=60 || CompactRecorder::stats().rejected || storeMissed))return 6;
  if(scenario==7 && (observedRmc!=20 || observedGga!=2 || storeMissed))return 7;
  return 0;
}
