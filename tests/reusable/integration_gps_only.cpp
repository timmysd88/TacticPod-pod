// GPS-only compile-time profile: reruns the reusable lifecycle cases (power loss, append recovery, battery, capacity,
// button until-stop, USB export) through the production loop without IMU sampling.
#define TACTICPOD_PROFILE_GPS_ONLY 1
#include "integration.cpp"

uint32_t gpsOnlySustainedInfo[16]{};
// 90 minutes of emulated 10 Hz RMC / 1 Hz GGA with an unlimited button-style session, 1 ms pass step
// (still far below the 10 ms service tick and 20 ms deadline). Flash timing uses the harness SPI/compressor models.
extern "C" unsigned gpsOnlySustainedCase(){
  using namespace TcbDetail;
  Serial.connected=false;setup();startupPending=false;waitIdle();Serial.connected=true;
  BatteryRuntime::inject(4000,true);
  Tcb3Session::handleCommand("TCB DURATION UNLIMITED");
  Tcb3Session::handleCommand("TCB START");
  for(unsigned n=0;n<200000 && pending && !owned && !locked;++n)cycle();
  if(!owned || locked)return 1;
  const uint32_t start=mockTime;uint32_t nextRmc=0,nextGga=0;
  const uint32_t duration=90u*60u*1000u;
  while(uint32_t(mockTime-start)<duration && owned && !finishing && !locked){
    const uint32_t elapsed=uint32_t(mockTime-start);
    if(elapsed>=nextRmc){rateFrame(false,nextRmc,true);nextRmc+=100;}
    if(elapsed>=nextGga){rateFrame(true,nextGga,true);nextGga+=1000;}
    cycle();advanceUs(900);
  }
  if(!owned || finishing || locked)return 2;
  Tcb3Session::handleCommand("TCB STOP");
  for(unsigned n=0;n<2000000 && owned && !locked;++n){cycle();advanceUs(900);}
  gpsOnlySustainedInfo[0]=store.stats.next;gpsOnlySustainedInfo[1]=store.stats.blocks;gpsOnlySustainedInfo[2]=store.stats.pages;
  gpsOnlySustainedInfo[3]=store.stats.maxBlockMs;gpsOnlySustainedInfo[4]=storeMissed;gpsOnlySustainedInfo[5]=maxServiceUs;
  gpsOnlySustainedInfo[6]=CompactRecorder::stats().rejected;gpsOnlySustainedInfo[7]=mockImuAxisReads;
  gpsOnlySustainedInfo[8]=mockImuOffReads;gpsOnlySustainedInfo[9]=mockImuBegins;gpsOnlySustainedInfo[10]=mockImuOn?1:0;
  gpsOnlySustainedInfo[11]=SPI.violations;gpsOnlySustainedInfo[12]=store.stats.finished;
  gpsOnlySustainedInfo[13]=uint32_t(store.stats.committed[1]);gpsOnlySustainedInfo[14]=uint32_t(store.stats.committed[2]);
  if(locked || owned || !store.stats.finished || SPI.violations || storeMissed)return 3;
  return 0;
}
