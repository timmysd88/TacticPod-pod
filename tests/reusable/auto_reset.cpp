// Automatic pre-recording storage reset through the real console, session, compressor and store code.
// Host simulation only (modelled NOR timing). The pod images are built by auto_reset_tests.py.
#include "reset_integration.cpp"
#include "../../src/status_led.h"

uint32_t autoInfo[48]{};
char statusText[1024]{};
uint32_t autoExport=1,autoFault=0,autoCycleCount=3,autoFill=0;
uint32_t policyArgs[8]{};

static void capture(){
  autoInfo[10]=SPI.erases;autoInfo[11]=SPI.programs;autoInfo[12]=SPI.violations;autoInfo[13]=locked;autoInfo[14]=resetFailed;
  autoInfo[15]=resetDiag.autoDone;autoInfo[16]=resetDiag.autoFailed;autoInfo[17]=resetDiag.prepFailures;
  autoInfo[18]=resetDiag.manualDone;autoInfo[19]=resetDiag.lastMs;
  autoInfo[20]=resetDiag.lastKind[0];autoInfo[21]=resetDiag.lastResult[0];autoInfo[22]=owned;autoInfo[23]=pending;
  autoInfo[24]=Tcb3Session::faulted();autoInfo[25]=store.stats.next;
}
// Clones live sector 1 (current-epoch sealed header) into sectors 2..last: a pod with `last` live sectors.
static void fillTo(unsigned last){for(unsigned s=2;s<=last;++s)memcpy(SPI.memory+s*4096,SPI.memory+4096,4096);}
// Press, then wait for the outcome while sampling the LED inputs. Returns true when recording started.
static bool pressAndWait(){
  const bool accepted=Tcb3Session::startFromButton();autoInfo[0]=accepted;
  unsigned passes=0;
  for(;passes<4000000 && (pending || Tcb3Session::storagePreparing()) && !owned && !locked;++passes){
    if(Tcb3Session::storagePreparing()){autoInfo[1]=1;if(Tcb3Session::faulted())autoInfo[2]=1;}
    else if(autoInfo[1])autoInfo[3]=1; // Preparing indication ended before recording began (or was refused).
    if(autoFault==5 && resetDiag.autoDone==1 && !autoInfo[4]){BatteryRuntime::inject(0,false);advanceUs(2000000);autoInfo[4]=1;}
    cycle();
  }
  autoInfo[5]=passes;
  return accepted && owned && !locked;
}
// Paced until-stop recording as the button produces it, then a stop and export.
static bool recordSeconds(unsigned seconds){
  const uint64_t start=testStartedUs;unsigned rmcAt=0,ggaAt=0;
  while(owned && !finishing && MonotonicClock::now()-start<uint64_t(seconds)*1000000){
    const unsigned elapsed=unsigned(MonotonicClock::now()-start);
    if(elapsed>=rmcAt){rateFrame(false,rmcAt/1000,true);rmcAt+=100000;}
    if(elapsed>=ggaAt){rateFrame(true,ggaAt/1000,true);ggaAt+=1000000;}
    cycle();
  }
  Tcb3Session::handleCommand("TCB STOP");
  for(unsigned n=0;n<2000000 && owned;++n)cycle();
  run(100);waitIdle();
  return !owned && store.stats.finished && !locked;
}
// mode 0: press and record 2 s then export. 1: battery untrusted. 2: serial TCB START. 3: repeated presses.
// 4: idle/USB/charging/boot soak. 5: press during recording. 6: failure injection (autoFault). 7: STORAGE STATUS.
extern "C" unsigned autoPress(unsigned mode){
  bootDevice();noiseEnabled=0;
  memset(autoInfo,0,sizeof(autoInfo));
  autoInfo[40]=memcmp(SPI.memory,"TPR3",4)==0;
  if(mode==1){BatteryRuntime::inject(0,false);const bool ok=Tcb3Session::startFromButton();run(20000);capture();autoInfo[6]=ok;return ok?1:0;}
  if(mode==2){
    clearOutput();SerialConsole::handleCommand("TCB START");
    for(unsigned n=0;n<4000000 && (pending || waitingGps) && !locked;++n)cycle();
    capture();return 0;
  }
  if(mode==3){
    unsigned accepted=0;
    for(unsigned i=0;i<12;++i){if(Tcb3Session::startFromButton())++accepted;run(i<6?1:300);}
    for(unsigned n=0;n<4000000 && (pending || Tcb3Session::storagePreparing()) && !owned && !locked;++n){
      if(Tcb3Session::startFromButton())++accepted; // Bounce while the reset runs.
      cycle();
    }
    autoInfo[7]=accepted;
    if(!owned)return 1;
    if(!recordSeconds(2))return 2;
    capture();
    if(!exportAll())return 3;
    resetInfo[22]=usbSize;return 0;
  }
  if(mode==4){
    BatteryRuntime::injectUsb(true);
    for(unsigned i=0;i<200;++i){advanceUs(1000000);run(500);autoInfo[1]|=Tcb3Session::storagePreparing();}
    BatteryRuntime::injectUsb(false);run(1000);
    capture();autoInfo[26]=pending|owned|resetting;return 0;
  }
  if(mode==5){
    if(!pressAndWait())return 1;
    const unsigned erases=SPI.erases;
    unsigned accepted=0;for(unsigned i=0;i<6;++i){accepted+=Tcb3Session::startFromButton();run(50);}
    autoInfo[7]=accepted;autoInfo[8]=SPI.erases-erases;
    if(!recordSeconds(2))return 2;
    capture();return 0;
  }
  if(mode==6){
    if(autoFault==1)SPI.rejectErase=true;
    if(autoFault==2)SPI.denyWel=true;
    if(autoFault==3)SPI.eraseDelayMs=70000;
    bool ok;
    if(autoFault==6){ // Battery becomes untrusted after the request was accepted but before any destructive step.
      ok=Tcb3Session::startFromButton();BatteryRuntime::inject(0,false);advanceUs(2000000);
      for(unsigned n=0;n<4000000 && (pending || resetting) && !owned && !locked;++n)cycle();
      ok=ok && owned;
    }else if(autoFault==4){ // The flash stalls after the reset began: the wall clock passes the reset time limit.
      ok=Tcb3Session::startFromButton();
      for(unsigned n=0;n<4000000 && !resetting && pending;++n)cycle();
      run(50);advanceUs(61000000);
      for(unsigned n=0;n<4000000 && (pending || resetting) && !owned && !locked;++n)cycle();
      ok=ok && owned;
    }else ok=pressAndWait();
    run(200);capture();autoInfo[6]=ok;
    // A new press after a failed reset stays refused (fail-closed latch) and never erases again.
    const unsigned erases=SPI.erases,programs=SPI.programs;
    if(Tcb3Session::startFromButton())autoInfo[27]=1;
    run(2000);autoInfo[28]=SPI.erases-erases;autoInfo[29]=SPI.programs-programs;
    return ok?1:0;
  }
  if(mode==7){
    clearOutput();
    if(autoFill==2){if(!pressAndWait() || !recordSeconds(2))return 2;}       // after one accepted button start
    if(autoFill==3){if(!pressAndWait())return 3;}                             // while recording
    if(autoFill==4){                                                          // after a manual Lab reset
      SerialConsole::handleCommand("RECORD RESET");SerialConsole::handleCommand("RECORD RESET CONFIRM");
      for(unsigned n=0;n<4000000 && resetting;++n)cycle();
      run(50);
    }
    clearOutput();
    SerialConsole::handleCommand("STORAGE STATUS");
    for(unsigned n=0;n<2000000;++n){const char* s=strstr(Serial.output,"STORAGE ");if(s && strchr(s,'\n'))break;cycle();}
    const char* at=strstr(Serial.output,"STORAGE ");
    if(!at)return 1;
    unsigned k=0;while(at[k] && at[k]!='\n' && k<sizeof(statusText)-1){statusText[k]=at[k];++k;}statusText[k]=0;
    if(autoFill==3){recordSeconds(1);}
    run(100);capture();autoInfo[26]=pending|owned|resetting;
    return 0;
  }
  // mode 0
  const bool ok=pressAndWait();capture();
  if(!ok)return 1;
  if(!recordSeconds(2))return 2;
  capture();autoInfo[30]=store.stats.next;
  if(autoExport && !exportAll())return 3;
  autoInfo[31]=usbSize;resetInfo[22]=usbSize;
  return SPI.violations?4:0;
}
// Power is cut `cut` passes after the button press; the whole press -> reset -> rescan -> record -> stop flow is one timeline.
extern "C" unsigned autoCut(unsigned cut){
  bootDevice();noiseEnabled=0;memset(autoInfo,0,sizeof(autoInfo));
  if(!Tcb3Session::startFromButton())return 1;
  unsigned n=0;bool everOwned=false,stopped=false;unsigned rmcAt=0;
  for(;n<cut;++n){
    if(owned){
      everOwned=true;
      const uint64_t el=MonotonicClock::now()-testStartedUs;
      if(el>=rmcAt*1000ULL){rateFrame(false,rmcAt,true);rmcAt+=100;}
      if(el>2000000 && !finishing && !stopped){Tcb3Session::handleCommand("TCB STOP");stopped=true;}
    }
    if(everOwned && !owned && !pending && !Recorder::exclusive()){autoInfo[9]=1;break;}
    cycle();
  }
  autoInfo[8]=n;autoInfo[7]=everOwned;capture();
  return 0;
}
// Several match cycles on a nearly full pod. Even cycles are topped up to leave too little room; odd ones keep their data.
extern "C" unsigned autoCycles(unsigned cycles){
  bootDevice();noiseEnabled=0;memset(autoInfo,0,sizeof(autoInfo));
  for(unsigned i=0;i<cycles;++i){
    if(i%2==0)fillTo(autoFill);
    if(!pressAndWait())return 10+i;
    if(!recordSeconds(2))return 20+i;
    autoInfo[32+i]=resetDiag.autoDone;
    clearOutput();
    run(200);
    if(!settle())return 30+i;
  }
  capture();
  if(!exportAll())return 3;
  resetInfo[22]=usbSize;return SPI.violations?4:0;
}
extern "C" unsigned policyCase(unsigned){
  const auto a=StoragePolicy::decide(policyArgs[0],policyArgs[1],policyArgs[2],policyArgs[3],policyArgs[4]!=0,policyArgs[5]?policyArgs[5]:StoragePolicy::TargetSessionSeconds);
  return a==StoragePolicy::Action::Reset;
}
extern "C" unsigned policyMath(unsigned seconds){return StoragePolicy::sectorsFor(seconds);}
// LED priorities. Result: 3-bit colour i sampled at t=i*25 ms from the first update with storage preparation active.
extern "C" unsigned ledCase(unsigned mode){
  StatusLed::Scheduler led;unsigned out=0;
  for(unsigned i=0;i<10;++i){
    StatusLed::Color c=StatusLed::Color::Off;const uint32_t t=1000+i*25;
    if(mode==0)c=led.update(t,false,false,true,true);          // storage preparation beats the 1 Hz preparation pattern
    if(mode==1)c=led.update(t,false,true,true,true);           // recording beats storage preparation
    if(mode==2)c=led.update(t,true,false,true,true);           // fault beats storage preparation
    if(mode==3){if(!i)led.notify(StatusLed::Event::StartFailed,t);c=led.update(t,false,false,true,true);}
    if(mode==4)c=led.update(t,false,false,true,false);         // unchanged 1 Hz preparation
    out|=unsigned(c)<<(i*3);
  }
  return out;
}
