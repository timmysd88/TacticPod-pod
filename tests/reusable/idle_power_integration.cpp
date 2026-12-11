#include "field_integration.cpp"
void powerReady(){
  const uint32_t at=millis();
  while(boot.active() && uint32_t(millis()-at)<8500)cycle();
  if(!GpsProfile::currentVerified())GpsReceiver::prepareRecording();
  do{cycle();}while((!GpsProfile::currentVerified() || GpsReceiver::busy()) && uint32_t(millis()-at)<45000);
}
// [0] export bytes [1] export checksum [2] periodic audits on VBUS [3] repeated exports [4] interrupted bytes
// [5] ms from USB connect to TCB READ admission (case 14) [6] mock ms at the last admission
uint32_t downloadInfo[8]{};
uint32_t usbChecksum(){uint32_t h=2166136261u;for(unsigned i=0;i<usbSize;++i)h=(h^usbBytes[i])*16777619u;return h;}
// Complete USB TCB READ through the production console path; flash must stay read-only.
unsigned exportOnce(){
  const unsigned programs=SPI.programs,erases=SPI.erases;
  usbSize=0;captureUsb=true;SerialConsole::handleCommand("TCB READ");
  if(!Tcb3Session::exporting()){captureUsb=false;return 1;}
  downloadInfo[6]=millis();
  for(unsigned i=0;i<5000000 && Tcb3Session::exclusive();++i)cycle();
  captureUsb=false;
  if(Tcb3Session::exclusive())return 2;
  if(SPI.programs!=programs || SPI.erases!=erases)return 3;
  if(usbSize<48 || memcmp(usbBytes,"TPX3",4))return 4;
  downloadInfo[0]=usbSize;downloadInfo[1]=usbChecksum();
  downloadInfo[7]=millis()-downloadInfo[6];return 0;
}
bool refusedFor(const char* flag){
  using namespace TcbDetail;
  lineSize=lineAt=0;Tcb3Session::handleCommand("TCB READ");
  if(dumping)return false;
  char text[sizeof(line)+1];memcpy(text,line,lineSize);text[lineSize]=0;
  return strstr(text,"TCB REFUSED: busy/fault") && strstr(text,flag) && strstr(text,"gps_export_conflict=1");
}
unsigned untilStandby(){
  // An overdue off-USB periodic audit may run first; standby must still follow within the bound.
  BatteryRuntime::injectUsb(false);Serial.connected=false;
  for(unsigned k=0;k<60 && !standbyPolicy.inStandby();++k)runMs(500);
  runMs(500);reusableReceiver.service();
  return standbyPolicy.inStandby() && suspended && SPI.deepPower && reusableReceiver.sleeping?0:1;
}
unsigned downloadCase(unsigned c){
  using namespace TcbDetail;
  if(c==14){
    // Battery standby, then the USB cable and web app arrive together.
    Serial.connected=false;runMs(3500);reusableReceiver.service();
    if(!standbyPolicy.inStandby() || !suspended || !SPI.deepPower)return 30;
    BatteryRuntime::injectUsb(true);Serial.connected=true;const uint32_t plugged=millis();cycle();
    if(standbyPolicy.inStandby() || !suspended || SPI.deepPower)return 31;
    if(GpsPower::controller().active() || GpsProfile::currentVerified())return 32;
    const unsigned wakes=reusableReceiver.wakes,writes=Serial1.writeCalls;
    if(const unsigned r=exportOnce())return 32+r;
    downloadInfo[5]=downloadInfo[6]-plugged;
    if(!suspended || reusableReceiver.wakes!=wakes || Serial1.writeCalls!=writes)return 37;
    // Recording immediately after the download still demands a fresh verified profile.
    const unsigned audits=reusableReceiver.handled;
    if(!Tcb3Session::startFromButton())return 38;
    for(unsigned i=0;i<1000000 && pending;++i){if(owned && reusableReceiver.handled==audits)return 39;cycle();}
    if(!owned || !GpsReceiver::recordingReady())return 40;
    runMs(2000);Tcb3Session::handleCommand("TCB STOP");
    for(unsigned i=0;i<500000 && owned;++i)cycle();
    if(owned || locked || SPI.erases)return 41;
    return untilStandby()?42:0;
  }
  if(c==15){
    // Charging with the CDC port closed: awake, but no periodic UART audits.
    BatteryRuntime::injectUsb(true);Serial.connected=false;
    runMs(50);reusableReceiver.service();
    if(!suspended || !reusableReceiver.sleeping)return 57;
    const unsigned writes=Serial1.writeCalls;bool was=false;
    for(const uint32_t at=millis();uint32_t(millis()-at)<120000;){
      cycle();const bool active=GpsProfile::active();
      if(active && !was)++downloadInfo[2];
      was=active;if(standbyPolicy.inStandby() || !suspended)return 50;
    }
    if(downloadInfo[2] || Serial1.writeCalls!=writes)return 51;
    Serial.connected=true;cycle();
    if(const unsigned r=exportOnce())return 51+r;
    return untilStandby()?56:0;
  }
  if(c==16){
    // Operator-started UART diagnostics remain genuine export conflicts.
    BatteryRuntime::injectUsb(true);
    // Startup retains a rollback snapshot, so RESTORE precedes a fresh TEST.
    const char* command[]={"GPS RESTORE","GPS 10HZ TEST","GPS CONFIG","GPS SCAN"};
    const char* flag[]={"gps_profile_audit_active=1","gps_profile_audit_active=1",
                        "gps_configuration_active=1","gps_uart_scan_active=1"};
    for(unsigned i=0;i<4;++i){
      GpsReceiver::handleCommand(command[i]);
      if(pendingDiagnostic){
        if(!GpsReceiver::exportConflict() || GpsReceiver::prepareRecording())return 77;
        for(const uint32_t at=millis();pendingDiagnostic && uint32_t(millis()-at)<10000;)cycle();
      }
      if(GpsReceiver::wakeActive()){
        if(!refusedFor("gps_wake_active=1") || GpsReceiver::prepareRecording())return 77;
        for(const uint32_t at=millis();pendingDiagnostic && uint32_t(millis()-at)<10000;)cycle();
      }
      if(!GpsReceiver::exportConflict())return 60+i;
      if(!refusedFor(flag[i]))return 64+i;
      if(GpsReceiver::prepareRecording())return 77;
      for(const uint32_t at=millis();GpsReceiver::exportConflict() && uint32_t(millis()-at)<70000;)cycle();
      if(GpsReceiver::exportConflict() || owned || pending || dumping)return 68+i;
      runMs(1000);
    }
    if(const unsigned r=exportOnce())return 71+r;
    return SPI.programs?76:0;
  }
  if(c==17){
    // An automatic off-VBUS audit may overlap CDC arrival. Preserve PR #27's
    // stream/admission guards independently of the new VBUS sleep policy.
    BatteryRuntime::injectUsb(false);
    SerialConsole::handleCommand("IMU ON");GpsReceiver::handleCommand("GPS ON");runMs(1500);
    if(!strstr(Serial.output,"t_ms=") || !strstr(Serial.output,"GPS printing ON"))return 80;
    profileRequested=true;profileRequestedAt=millis();
    for(unsigned i=0;i<100000 && !GpsProfile::active();++i)cycle();
    if(!GpsProfile::active() || !GpsProfile::automaticStartup())return 81;
    if(const unsigned r=exportOnce())return 81+r;
    const uint32_t first=downloadInfo[1],size=downloadInfo[0];
    // Delayed audit report and periodic diagnostics resume after export.
    Serial.used=0;Serial.output[0]=0;runMs(8000);
    if(!strstr(Serial.output,"t_ms=") || !strstr(Serial.output,"GPS PROFILE") || !GpsProfile::currentVerified())return 86;
    for(unsigned pass=0;pass<2;++pass){
      // The first repeat runs while a GPS RATE measurement is writing its report.
      if(!pass){GpsReceiver::handleCommand("GPS RATE");if(!GpsRate::active())return 78;}
      if(const unsigned r=exportOnce())return 86+r;
      if(downloadInfo[1]!=first || downloadInfo[0]!=size)return 91;
      ++downloadInfo[3];
    }
    bool rateReport=false;Serial.used=0;Serial.output[0]=0;
    for(const uint32_t at=millis();GpsRate::active() && uint32_t(millis()-at)<70000;){
      cycle();
      if(Serial.used>200000){
        Serial.output[Serial.used]=0;rateReport|=strstr(Serial.output,"GPS RATE END")!=nullptr;
        memmove(Serial.output,Serial.output+Serial.used-256,256);Serial.used=256;
      }
    }
    runMs(500);Serial.output[Serial.used]=0;rateReport|=strstr(Serial.output,"GPS RATE END")!=nullptr;
    if(GpsRate::active() || !rateReport)return 79;
    // Interrupted download: the port closes mid-stream; nothing is written.
    const unsigned programs=SPI.programs,erases=SPI.erases;
    usbSize=0;captureUsb=true;SerialConsole::handleCommand("TCB READ");
    for(unsigned i=0;i<1000000 && usbSize<size/3;++i)cycle();
    Serial.connected=false;runMs(200);captureUsb=false;downloadInfo[4]=usbSize;
    if(Tcb3Session::exclusive() || usbSize>=size || SPI.programs!=programs || SPI.erases!=erases)return 92;
    // Cable unplug/replug, then a complete, identical download.
    BatteryRuntime::injectUsb(false);runMs(500);
    BatteryRuntime::injectUsb(true);Serial.connected=true;runMs(500);
    if(const unsigned r=exportOnce())return 92+r;
    if(downloadInfo[1]!=first || downloadInfo[0]!=size)return 97;
    Serial.used=0;Serial.output[0]=0;runMs(1500);
    return strstr(Serial.output,"t_ms=")?0:98;
  }
  return 99;
}
extern "C" unsigned idlePowerCase(unsigned c){
  using namespace TcbDetail;
  // Bit 6 selects the qualified Winbond part; otherwise the XTX part is fitted.
  const bool winbond=c&64;c&=63;
  if(winbond)SPI.useQualifiedWinbond();
  Serial.connected=true;setup();
  if(c==8){reusableReceiver.sleeping=true;reusableReceiver.factoryWake=true;}
  powerReady();
  if(!GpsProfile::currentVerified() || !GpsProfile::standbySupported() || owned || pending || SPI.programs)return 1;
  const unsigned initialSleeps=reusableReceiver.sleeps;
  if(c==8)return reusableReceiver.wakes && reusableReceiver.baudChanges && !owned && !pending?0:2;
  if(c>=14){
    const unsigned r=downloadCase(c);
    // The export path qualified the fitted part, not a stale or default identity.
    const auto want=winbond?FlashSupport::Manufacturer::Winbond:FlashSupport::Manufacturer::Xtx;
    return r?r:FlashSupport::active()==want?0:100;
  }
  if(c==13){
    startupPending=true;receivedValid=false;startedAt=millis();reusableGpsEnabled=false;
    mockUarte.stuckStop=true;
    if(!GpsUartScan::start())return 22;
    const unsigned before=Serial1.writeCalls;runMs(5000);
    return !GpsUartScan::faulted() || GpsPower::controller().active() ||
      GpsPower::controller().failed() || Serial1.writeCalls!=before || owned || pending?23:0;
  }
  if(c==4){
    // Admission, recording, USB export and reset all own flash/GPS resources.
    bool* owners[]={&pending,&owned,&dumping,&resetting};
    for(auto owner:owners){
      *owner=true;
      const bool direct=GpsReceiver::suspend(),entry=enterStandby();
      *owner=false;
      if(direct || entry || suspended || SPI.sleeps || reusableReceiver.sleeps!=initialSleeps)return 3;
    }
    identityRunning=true;const bool entry=enterStandby();identityRunning=false;
    return entry || SPI.sleeps || suspended?3:0;
  }
  if(c==5){GpsReceiver::handleCommand("GPS RAW");return GpsReceiver::suspend() || suspended?4:0;}
  if(c==6 || c==7){
    if(c==6)Serial1.stuckTx=true;else Serial1.shortTx=true;
    const uint32_t at=millis();
    const bool result=enterStandby();
    if(result || suspended || SPI.deepPower || uint32_t(millis()-at)>25 || !GpsPower::controller().active())return 5;
    return owned || pending || SPI.programs || SPI.erases?6:0;
  }
  if(c==10){
    Profile::supportedVersion=false;GpsPower::controller().uartDiagnostic();
    return enterStandby() || suspended || SPI.deepPower?7:0;
  }
  reusableReceiver.factoryWake=c==1 || c==3;
  Serial.connected=false;runMs(3500);reusableReceiver.service();
  if(!standbyPolicy.inStandby() || !suspended || !SPI.deepPower || !reusableReceiver.sleeping || reusableReceiver.sleeps!=initialSleeps+1)return 8;
  if(GpsReceiver::recordingReady() || GpsProfile::currentVerified())return 9;
  if(c==2)reusableReceiver.missing=true;
  if(c==3)reusableReceiver.rejectBaud=true;
  if(c==12){mockUarte.TXD.AMOUNT=1;Serial1.stuckTx=true;}
  Serial.connected=true;runMs(100);
  if(!suspended || standbyPolicy.inStandby() || SPI.deepPower || GpsReceiver::recordingReady())return 10;
  // These cases exercise deliberate receiver recovery, not automatic USB wake.
  GpsReceiver::resume();runMs(100);
  if(c==12){
    // A previous one-byte DMA completion must not satisfy a new stuck wake TX.
    const unsigned before=Serial1.writeCalls;
    runMs(11000);
    return !GpsPower::controller().failed() || Serial1.writeCalls!=before ||
      !before || Serial1.writeSizes[before-1]!=2 || owned || pending || SPI.programs?21:0;
  }
  if(c==11){
    const unsigned writes=Serial1.writeCalls;
    GpsReceiver::handleCommand("GPS CONFIG");GpsReceiver::handleCommand("GPS SCAN");
    return GpsConfig::active() || GpsUartScan::active() || Serial1.writeCalls!=writes?11:0;
  }
  // An explicit request is pending; capture/flash writes cannot precede recovery.
  if(!Tcb3Session::startFromButton() || owned || SPI.programs)return 12;
  for(unsigned i=0;i<1000000 && pending;++i){
    if(!GpsProfile::currentVerified() && SPI.programs)return 13;
    cycle();
  }
  if(c==2 || c==3){
    if(owned || pending || SPI.programs || !GpsReceiver::preparationFailed())return 14;
    // A fresh deliberate request retries a transient failure; it never auto-starts.
    reusableReceiver.missing=reusableReceiver.rejectBaud=false;
    runMs(500);if(owned || pending || SPI.programs)return 15;
    if(!Tcb3Session::startFromButton())return 16;
    for(unsigned i=0;i<1000000 && pending;++i)cycle();
  }
  if(!owned || !GpsProfile::currentVerified() || !reusableReceiver.testConfigured() || Serial1.baud!=38400 || reusableReceiver.invalid)return 17;
  Tcb3Session::handleCommand("TCB STOP");
  for(unsigned i=0;i<500000 && owned;++i)cycle();
  if(owned || locked || SPI.erases)return 18;
  if(c==9){
    for(unsigned pass=0;pass<3;++pass){
      // Reuse the bounded mock TX trace once all prior traffic has been consumed.
      runMs(1000);reusableReceiver.handled=Serial1.writeCalls=0;
      Serial.connected=false;runMs(3500);reusableReceiver.service();
      if(!suspended || !SPI.deepPower)return 19;
      Serial.connected=true;cycle();GpsReceiver::resume();powerReady();
      if(suspended || owned || pending || !GpsProfile::currentVerified())return 20;
    }
  }
  return 0;
}

#define USB_CHECK(condition) do { if(!(condition))return __LINE__; } while(0)
extern "C" unsigned usbIdleCase(unsigned c){
  using namespace TcbDetail;
  const bool winbond=c&64;c&=63;
  if(winbond)SPI.useQualifiedWinbond();
  const bool cold=c==2 || c==3 || c==7 || c>=16;
  if(cold){
    BatteryRuntime::injectUsb(true);
    reusableReceiver.sleeping=c!=3;
  }
  Serial.connected=true;setup();
  USB_CHECK(!mockGpsLowParks);
  if(cold){
    runMs(8000);waitIdle();
    for(const uint32_t at=millis();chargingObserver.active() && uint32_t(millis()-at)<7000;)cycle();
    USB_CHECK(suspended && !Serial1.beginCalls && !Serial1.endCalls && !Serial1.writeCalls);
    USB_CHECK(!GpsReceiver::busy() && !GpsReceiver::recordingReady());
    USB_CHECK(GpsPower::controller().state==GpsPower::State::Unknown ||
              (c==3 && GpsPower::controller().state==GpsPower::State::NoOutput));
    USB_CHECK(reusableReceiver.sleeping);
  }else{
    powerReady();waitIdle();
    USB_CHECK(GpsProfile::currentVerified() && !GpsReceiver::busy());
  }
  if(c==23){
    reusableReceiver.missing=true;
    GpsReceiver::handleCommand("GPS CONFIG");runMs(11000);
    USB_CHECK(!pendingDiagnostic && GpsPower::controller().failed());
    USB_CHECK(strstr(Serial.output,"GPS diagnostic refused: wake/profile preparation failed"));
    USB_CHECK(!owned && !pending && !SPI.programs && !SPI.erases);
    return 0;
  }
  if(c>=16){
    const char* commands[]={"GPS RAW","GPS RATE","GPS SCAN","GPS CONFIG","GPS 10HZ TEST","GPS RESTORE","UART LOOPBACK TEST"};
    const unsigned diagnostic=c-16;
    USB_CHECK(diagnostic<7);
    if(diagnostic==6){Serial1.loopEcho=true;reusableGpsEnabled=false;}
    GpsReceiver::handleCommand(commands[diagnostic]);
    USB_CHECK(!suspended && GpsReceiver::busy());
    if(diagnostic==6){
      runMs(1500);
      USB_CHECK(!reusableReceiver.wakes && !GpsPower::controller().active());
      USB_CHECK(strstr(Serial.output,"UART LOOPBACK TEST PASS"));
      USB_CHECK(Serial1.writeCalls==1 && Serial1.writeSizes[0]==sizeof(kLoopPattern));
    }else{
      USB_CHECK(GpsReceiver::exportConflict() && !GpsReceiver::prepareRecording());
      for(const uint32_t at=millis();GpsReceiver::busy() && uint32_t(millis()-at)<70000;)cycle();
      runMs(500);
      USB_CHECK(!GpsReceiver::busy() && !GpsReceiver::wakeActive() && reusableReceiver.wakes);
      const char* reports[]={"GPS RAW END","GPS RATE END","GPS SCAN END","GPS CONFIG END","GPS PROFILE END","snapshot unavailable"};
      USB_CHECK(strstr(Serial.output,reports[diagnostic]));
      USB_CHECK(suspended && reusableReceiver.sleeping && !owned && !pending && !SPI.programs && !SPI.erases);
    }
    return 0;
  }
  if(c==1 || c==5 || c==6){
    USB_CHECK(!untilStandby());
  }
  if(c==4 || c==6){
    if(c==6){
      mockButtonLow=false;runMs(50);mockButtonLow=true;runMs(3100);mockButtonLow=false;
      USB_CHECK(pending && !owned && !SPI.programs && GpsReceiver::wakeActive());
      const unsigned sleeps=reusableReceiver.sleeps;
      BatteryRuntime::injectUsb(true);Serial.connected=true;cycle();
      USB_CHECK(pending && !owned && !suspended && reusableReceiver.sleeps==sleeps && !SPI.programs);
    }else USB_CHECK(Tcb3Session::startFromButton());
    for(unsigned n=0;n<1000000 && pending;++n)cycle();
    USB_CHECK(owned && GpsReceiver::recordingReady());
    const unsigned sleeps=reusableReceiver.sleeps,wakes=reusableReceiver.wakes;
    for(unsigned n=0;n<3;++n){
      BatteryRuntime::injectUsb(true);runMs(500);
      USB_CHECK(owned && !suspended && reusableReceiver.sleeps==sleeps && reusableReceiver.wakes==wakes);
      BatteryRuntime::injectUsb(false);runMs(500);
      USB_CHECK(owned && !suspended && reusableReceiver.sleeps==sleeps);
    }
    BatteryRuntime::injectUsb(true);Tcb3Session::handleCommand("TCB STOP");
    for(unsigned n=0;n<500000 && owned;++n)cycle();
    waitIdle();runMs(500);reusableReceiver.service();
    USB_CHECK(!owned && !locked && store.stats.finished && suspended && reusableReceiver.sleeping);
    USB_CHECK(!storeMissed && !CompactRecorder::stats().rejected && !exportOnce());
  }else{
    const unsigned wakes=reusableReceiver.wakes;
    BatteryRuntime::injectUsb(true);Serial.connected=true;cycle();runMs(50);reusableReceiver.service();
    USB_CHECK(!standbyPolicy.inStandby() && suspended && !SPI.deepPower);
    USB_CHECK(reusableReceiver.wakes==wakes && !GpsReceiver::wakeActive());
    const unsigned writes=Serial1.writeCalls,begins=Serial1.beginCalls,ends=Serial1.endCalls;
    const char* commands[]={"DEVICE INFO","BAT STATUS","TCB STATUS","RECORD STATUS",
                           "GPS STATUS","GPS ON","GPS OFF","DIAG","DIAG ID","FACTORY DIAG"};
    Serial.used=0;Serial.output[0]=0;
    for(const char* command:commands){
      SerialConsole::handleCommand(command);SerialConsole::serviceDeviceInfo();runMs(100);
    }
    USB_CHECK(strstr(Serial.output,"\"type\":\"device_info\""));
    USB_CHECK(strstr(Serial.output,"GPS UART suspended"));
    USB_CHECK(!strstr(Serial.output,"position=CURRENT") && !GpsReceiver::diagnosticStatus().fresh &&
              !GpsReceiver::hasFreshFix());
    USB_CHECK(strstr(Serial.output,"END_FACTORY_DIAG"));
    USB_CHECK(!exportOnce());
    USB_CHECK(Serial1.writeCalls==writes && Serial1.beginCalls==begins && Serial1.endCalls==ends &&
              reusableReceiver.wakes==wakes && suspended && !owned && !pending);
    if(c==1){
      const uint32_t checksum=downloadInfo[1];
      for(unsigned n=0;n<3;++n){
        BatteryRuntime::injectUsb(false);Serial.connected=false;runMs(3000);
        USB_CHECK(standbyPolicy.inStandby() && suspended && SPI.deepPower);
        BatteryRuntime::injectUsb(true);Serial.connected=true;cycle();
        USB_CHECK(!standbyPolicy.inStandby() && suspended && !SPI.deepPower);
        USB_CHECK(!exportOnce() && downloadInfo[1]==checksum);
        USB_CHECK(Serial1.writeCalls==writes && Serial1.beginCalls==begins &&
                  reusableReceiver.wakes==wakes && !owned && !pending);
      }
    }
    if(c==5){
      USB_CHECK(!untilStandby());
      USB_CHECK(Serial1.writeCalls==writes && !owned && !pending);
      // Console and button starts share prepareRecording; exercise the actual
      // button hold after unplug, not a direct receiver resume.
      mockButtonLow=false;runMs(50);mockButtonLow=true;runMs(3100);
      USB_CHECK(startAttempt && pending && !owned && !SPI.programs);
      for(unsigned n=0;n<1000000 && pending;++n)cycle();
      USB_CHECK(owned && GpsReceiver::recordingReady() && Serial1.baud==38400 &&
                reusableReceiver.testConfigured() && reusableReceiver.wakes>wakes);
      runMs(1500);Tcb3Session::handleCommand("TCB STOP");
      for(unsigned n=0;n<500000 && owned;++n)cycle();
      USB_CHECK(!owned && !locked && store.stats.finished && !SPI.erases);
    }
    if(c==7){
      SerialConsole::handleCommand("TCB START");
      USB_CHECK(pending && !owned && !SPI.programs && GpsReceiver::wakeActive());
      for(unsigned n=0;n<1000000 && pending;++n)cycle();
      USB_CHECK(owned && GpsReceiver::recordingReady() && Serial1.baud==38400 &&
                reusableReceiver.testConfigured() && reusableReceiver.wakes>wakes);
      runMs(1500);Tcb3Session::handleCommand("TCB STOP");
      for(unsigned n=0;n<500000 && owned;++n)cycle();
      waitIdle();runMs(500);
      USB_CHECK(!owned && !locked && suspended && !exportOnce());
    }
  }
  USB_CHECK(!SPI.violations && !reusableReceiver.invalid && !mockGpsLowParks);
  USB_CHECK(FlashSupport::active()==(winbond?FlashSupport::Manufacturer::Winbond:FlashSupport::Manufacturer::Xtx));
  return 0;
}
#undef USB_CHECK

#define BOOT_CHECK(condition) do { if(!(condition))return __LINE__; } while(0)
uint32_t bootInfo[4]{};
extern "C" unsigned bootSleepCase(unsigned c){
  using namespace TcbDetail;
  const bool winbond=c&64;c&=63;
  if(winbond)SPI.useQualifiedWinbond();
  BatteryRuntime::injectUsb(c!=0);Serial.connected=c!=0;
  if(c==2 || c==12)reusableReceiver.sleeping=true;
  if(c==3){reusableReceiver.db[22]=9600;reusableReceiver.autonomousAt=1800;}
  if(c==4)reusableReceiver.missing=true;
  if(c==5 || c==20 || c==22)reusableReceiver.bootOutput=false;
  if(c==6)reusableReceiver.scenario=104;
  if(c==7)reusableReceiver.bootBadProtocol=true;
  if(c==8)reusableReceiver.bootBadChecksum=true;
  if(c==16)mockUarte.stuckStart=true;
  if(c==17)mockUarte.stuckStop=true;
  if(c==18)mockUarte.stuckFlush=true;
  if(c==19){mockUarte.stuckRawTx=true;mockUarte.TXD.AMOUNT=8;mockUarte.EVENTS_ENDTX=1;}
  if(c==20)mockUarte.stuckTxStop=true;
  if(c==21)reusableReceiver.bootSilentVersion=true;
  if(c==25)reusableReceiver.autonomousAt=3200;
  if(c==26)reusableReceiver.db[22]=115200;
  if(c==27)reusableReceiver.bootOtherSentence=true;
  if(c==28){reusableReceiver.db[22]=9600;reusableReceiver.autonomousAt=4300;}
  if(c==29)reusableReceiver.autonomousAt=7000;
  if(c==30 || c==31)reusableReceiver.ignorePmreq=true;
  if(c==31)reusableReceiver.badAfterPmreq=true;
  if(c==9 || c==14 || c==23 || c==24)reusableReceiver.autonomousAt=1800;
  if(c==10)reusableReceiver.db[22]=9600;
  if(c==15)reusableReceiver.sleeping=true;
  setup();const uint32_t began=millis();waitIdle();
  BOOT_CHECK(!Serial1.beginCalls && !Serial1.writeCalls);
  if(boot.active() || boot.faulted())BOOT_CHECK(!GpsReceiver::suspend());
  if(c==9){
    BOOT_CHECK(boot.active() && Tcb3Session::startFromButton() && pending && resumeAfterBoot);
  }else if(c==14 || c==15){
    if(c==15){Serial1.loopEcho=true;reusableReceiver.bootOutput=false;}
    GpsReceiver::handleCommand(c==14?"GPS CONFIG":"UART LOOPBACK TEST");
    BOOT_CHECK(pendingDiagnostic && boot.active());
    if(c==15)reusableGpsEnabled=false;
  }else if(c==10){
    BOOT_CHECK(!GpsReceiver::exportConflict() && !exportOnce());
    BOOT_CHECK(downloadInfo[0]==255424 && downloadInfo[1]==0xd1c8a45d &&
               downloadInfo[7]==(winbond?3232u:3230u));
    BOOT_CHECK(!Serial1.beginCalls && !Serial1.writeCalls && !reusableReceiver.wakes);
  }else if(c==11){
    BatteryRuntime::injectUsb(false);Serial.connected=false;
  }else if(c==23){
    const char* commands[]={"DEVICE INFO","BAT STATUS","TCB STATUS","RECORD STATUS","GPS STATUS","GPS ON","GPS OFF","DIAG"};
    for(const char* command:commands){
      SerialConsole::handleCommand(command);SerialConsole::serviceDeviceInfo();cycle();
    }
    BOOT_CHECK(!mockUarte.rawWriteCalls && !Serial1.beginCalls && !reusableReceiver.wakes);
  }else if(c==24){
    for(unsigned n=0;n<4;++n){
      BatteryRuntime::injectUsb(n&1);Serial.connected=n&1;runMs(100);
      BOOT_CHECK(!owned && !pending && !Serial1.beginCalls);
    }
    BatteryRuntime::injectUsb(true);Serial.connected=true;
  }
  while(boot.active() && uint32_t(millis()-began)<8500)cycle();
  reusableReceiver.service();
  bootInfo[0]=boot.completedAt-began;bootInfo[1]=boot.rxBytes;
  bootInfo[2]=boot.polls;bootInfo[3]=boot.sleeps;
  BOOT_CHECK(!boot.active() && uint32_t(boot.completedAt-began)<=8400);
  BOOT_CHECK(!mockGpsLowParks && !reusableReceiver.invalid && !SPI.programs && !SPI.erases);
  if(c==17 || c==18 || c==20){
    BOOT_CHECK(boot.faulted() && GpsReceiver::preparationFailed());
    BOOT_CHECK(!GpsReceiver::prepareRecording() && !GpsReceiver::exportConflict());
    const unsigned writes=mockUarte.rawWriteCalls;
    GpsReceiver::handleCommand("GPS CONFIG");runMs(1000);
    BOOT_CHECK(strstr(Serial.output,"reset required") && mockUarte.rawWriteCalls==writes);
    BOOT_CHECK(!exportOnce());return 0;
  }
  BOOT_CHECK(!boot.faulted() && ((c==9 || c==14 || c==15) || !mockUarte.ENABLE));
  if(c==9 || c==14 || c==15){
    // Intentional preemption has already handed UART ownership to Serial1.
    BOOT_CHECK(!boot.sleeps && !boot.polls);
    for(const uint32_t at=millis();GpsReceiver::busy() && uint32_t(millis()-at)<30000;)cycle();
    if(c==9){
      while(pending)cycle();
      BOOT_CHECK(owned && GpsReceiver::recordingReady() && reusableReceiver.testConfigured());
      Tcb3Session::handleCommand("TCB STOP");
      for(unsigned n=0;n<500000 && owned;++n)cycle();
      waitIdle();runMs(500);reusableReceiver.service();
      BOOT_CHECK(!owned && !locked && suspended && reusableReceiver.sleeping);
      BOOT_CHECK(!exportOnce());
    }else{
      BOOT_CHECK(!pendingDiagnostic && !GpsReceiver::busy());
      BOOT_CHECK(strstr(Serial.output,c==14?"GPS CONFIG END":"UART LOOPBACK TEST PASS"));
      BOOT_CHECK(c==14?reusableReceiver.wakes>0:reusableReceiver.wakes==0);
    }
    return 0;
  }
  const bool unknown=c==2 || c==4 || c==5 || c==6 || c==7 || c==8 ||
                     c==12 || c==16 || c==19 || c==21 || c==22 || c==26 || c==27 || c==29;
  BOOT_CHECK(suspended && !GpsReceiver::recordingReady() && !GpsProfile::currentVerified());
  BOOT_CHECK(!Serial1.beginCalls && !Serial1.endCalls && !Serial1.writeCalls && !reusableReceiver.wakes);
  BOOT_CHECK(boot.sleeps==(unknown?0u:1u));
  BOOT_CHECK(GpsPower::controller().state==(c==16?GpsPower::State::UartFault:
             c==30?GpsPower::State::ContinuedOutput:c==31?GpsPower::State::Unknown:
             unknown?GpsPower::State::Unknown:GpsPower::State::NoOutput));
  if(c==16)BOOT_CHECK(strstr(boot.status(),"RX start timeout") && !exportOnce());
  if(c==12){
    const unsigned writes=mockUarte.rawWriteCalls;
    for(unsigned n=0;n<3;++n){
      if(n==2)mockTime=0xfffffc00UL;
      GpsReceiver::begin();const uint32_t at=millis();
      while(boot.active() && uint32_t(millis()-at)<8500)cycle();
      BOOT_CHECK(!boot.faulted() && !boot.active() && uint32_t(boot.completedAt-at)<=8400);
      BOOT_CHECK(mockUarte.rawWriteCalls==writes && reusableReceiver.sleeping && !reusableReceiver.wakes);
    }
  }
  if(c==13){
    BatteryRuntime::injectUsb(false);Serial.connected=false;runMs(3000);
    mockButtonLow=true;runMs(3100);mockButtonLow=false;
    BOOT_CHECK(pending || owned);
    for(unsigned n=0;n<1000000 && pending;++n)cycle();
    BOOT_CHECK(owned && GpsReceiver::recordingReady() && reusableReceiver.testConfigured() && reusableReceiver.wakes);
    Tcb3Session::handleCommand("TCB STOP");
    for(unsigned n=0;n<500000 && owned;++n)cycle();
    BOOT_CHECK(!untilStandby() && !locked);
  }
  BOOT_CHECK(!mockGpsLowParks && !reusableReceiver.invalid);
  return 0;
}
#undef BOOT_CHECK

extern "C" unsigned passiveVerifyCase(unsigned c) {
  using namespace TcbDetail;
  BatteryRuntime::injectUsb(false);Serial.connected=true;
  setup();powerReady();waitIdle();
  if(GpsReceiver::busy() || suspended)return __LINE__;
  BatteryRuntime::injectUsb(true);
  reusableReceiver.ignorePmreq=c==1 || c==2 || c==4;
  reusableReceiver.badAfterPmreq=c==2;
  const unsigned writes=Serial1.writeCalls,rawWrites=mockUarte.rawWriteCalls;
  const unsigned wakes=reusableReceiver.wakes;
  if(!GpsReceiver::suspend() || !standbyObserver.active())return __LINE__;
  if(GpsPower::controller().state!=GpsPower::State::Requested)return __LINE__;
  if(c==5)mockUarte.stuckStop=true;
  if(c==3){
    if(!Tcb3Session::startFromButton() || !resumeAfterBoot)return __LINE__;
    for(unsigned n=0;n<1000000 && pending;++n)cycle();
    if(!owned || !GpsReceiver::recordingReady() || reusableReceiver.wakes<=wakes)return __LINE__;
    Tcb3Session::handleCommand("TCB STOP");
    for(unsigned n=0;n<500000 && owned;++n)cycle();
    return owned || locked || SPI.violations?__LINE__:0;
  }
  if(c==4){
    for(unsigned n=0;n<4;++n){
      BatteryRuntime::injectUsb(n%2==0);
      SerialConsole::handleCommand("GPS STATUS");
      SerialConsole::handleCommand("BAT STATUS");
      SerialConsole::handleCommand("TCB STATUS");
      runMs(200);
    }
    BatteryRuntime::injectUsb(true);
  }
  for(const uint32_t at=millis();standbyObserver.active() && uint32_t(millis()-at)<3000;)cycle();
  if(standbyObserver.active() || mockGpsLowParks || Serial1.writeCalls!=writes+1 ||
     mockUarte.rawWriteCalls!=rawWrites || reusableReceiver.wakes!=wakes)return __LINE__;
  if(c==5){
    if(!standbyObserver.faulted() || GpsPower::controller().state!=GpsPower::State::UartFault ||
       GpsReceiver::prepareRecording() || GpsReceiver::exportConflict())return __LINE__;
    return exportOnce()?__LINE__:0;
  }
  if(standbyObserver.faulted() || mockUarte.ENABLE || !suspended)return __LINE__;
  const auto expected=c==1 || c==4?GpsPower::State::ContinuedOutput:
                      c==2?GpsPower::State::Unknown:GpsPower::State::NoOutput;
  if(GpsPower::controller().state!=expected)return __LINE__;
  return SPI.programs || SPI.erases || SPI.violations?__LINE__:0;
}

extern "C" unsigned chargingWatchCase(unsigned c) {
  using namespace TcbDetail;
  BatteryRuntime::injectUsb(false);Serial.connected=true;reusableReceiver.sleeping=true;
  setup();
  for(const uint32_t at=millis();boot.active() && uint32_t(millis()-at)<8000;)cycle();
  if(boot.active() || boot.faulted() || !suspended || Serial1.beginCalls)return __LINE__;
  const unsigned begins=Serial1.beginCalls,ends=Serial1.endCalls;
  const unsigned writes=Serial1.writeCalls,raw=mockUarte.rawWriteCalls;
  if(c==10){
    runMs(65000);
    return chargingObserver.active() || mockUarte.rawWriteCalls!=raw ||
      Serial1.beginCalls!=begins || Serial1.endCalls!=ends?__LINE__:0;
  }
  if(c==1 || c==11)reusableReceiver.sleeping=false;
  BatteryRuntime::injectUsb(true);
  if(c==2){runMs(12000);reusableReceiver.sleeping=false;}
  if(c==3){
    for(unsigned i=0;i<3;++i){
      runMs(200);BatteryRuntime::injectUsb(false);runMs(200);
      if(chargingObserver.active())return __LINE__;
      BatteryRuntime::injectUsb(true);
    }
    reusableReceiver.sleeping=false;
  }
  if(c==4 || c==5 || c==6 || c==8 || c==11 || c==12){
    for(const uint32_t at=millis();!chargingObserver.active() && uint32_t(millis()-at)<3000;)cycle();
    if(!chargingObserver.active())return __LINE__;
    if(c==12){
      if(exportOnce() || chargingObserver.active() || mockUarte.rawWriteCalls!=raw ||
         Serial1.beginCalls!=begins || Serial1.endCalls!=ends)return __LINE__;
      return 0;
    }
    if(c==4 || c==8){
      if(c==4)mockUarte.stuckStop=true;else mockUarte.stuckTxStop=true;
      for(const uint32_t at=millis();!chargingFault && uint32_t(millis()-at)<3000;)cycle();
      if(!chargingFault || !chargingObserver.faulted() || GpsReceiver::prepareRecording())return __LINE__;
      const unsigned observed=mockUarte.rawWriteCalls;
      Serial.used=0;Serial.output[0]=0;
      SerialConsole::handleCommand("GPS STATUS");runMs(200);
      if(!strstr(Serial.output,"GPS charging observer: UART FAULT; reset required"))return __LINE__;
      runMs(15000);
      if(mockUarte.rawWriteCalls!=observed || chargingObserver.active() || exportOnce())return __LINE__;
      return 0;
    }
    if(c==5 || c==11){
      if(c==11){
        for(const uint32_t at=millis();chargingObserver.active() &&
            chargingObserver.phase!=GpsBoot::Controller::Phase::VersionWait &&
            uint32_t(millis()-at)<3000;)cycle();
        if(chargingObserver.phase!=GpsBoot::Controller::Phase::VersionWait)return __LINE__;
      }
      const unsigned observed=mockUarte.rawWriteCalls;
      if(!Tcb3Session::startFromButton() || !resumeAfterBoot)return __LINE__;
      for(unsigned i=0;i<1000000 && pending;++i)cycle();
      if(!owned || !GpsReceiver::recordingReady() || mockUarte.rawWriteCalls!=observed)return __LINE__;
      Tcb3Session::handleCommand("TCB STOP");
      for(unsigned i=0;i<500000 && owned;++i)cycle();
      for(const uint32_t at=millis();(!suspended || standbyObserver.active()) &&
          uint32_t(millis()-at)<6000;)cycle();
      return owned || locked || !suspended || !reusableReceiver.sleeping || SPI.violations?__LINE__:0;
    }
    BatteryRuntime::injectUsb(false);
    for(const uint32_t at=millis();chargingObserver.active() && uint32_t(millis()-at)<1000;)cycle();
    runMs(12000);
    if(chargingObserver.active() || mockUarte.rawWriteCalls!=raw ||
       Serial1.beginCalls!=begins || Serial1.endCalls!=ends)return __LINE__;
    return 0;
  }
  if(c==7){reusableReceiver.sleeping=false;reusableReceiver.ignorePmreq=true;}
  if(c==9){reusableReceiver.sleeping=false;reusableReceiver.bootBadChecksum=true;}
  const uint32_t limit=c==7?45000:25000;
  for(const uint32_t at=millis();uint32_t(millis()-at)<limit;){
    cycle();
    if(c!=0 && c!=7 && reusableReceiver.sleeping && chargingAttempts && !chargingObserver.active())break;
  }
  if(Serial1.beginCalls!=begins || Serial1.endCalls!=ends || Serial1.writeCalls!=writes ||
     mockGpsLowParks || SPI.programs || SPI.erases || SPI.violations)return __LINE__;
  if(c==0 || c==9){
    Serial.used=0;Serial.output[0]=0;
    SerialConsole::handleCommand("GPS STATUS");runMs(200);
    if(!strstr(Serial.output,"MON-VER_polls_completed=0"))return __LINE__;
    return mockUarte.rawWriteCalls!=raw || chargingAttempts?__LINE__:0;
  }
  if(c==7){
    if(chargingAttempts!=kChargingMaxAttempts || chargingObserver.active())return __LINE__;
    const unsigned observed=mockUarte.rawWriteCalls;
    runMs(15000);
    return mockUarte.rawWriteCalls!=observed?__LINE__:0;
  }
  return !reusableReceiver.sleeping || chargingAttempts!=1 || mockUarte.rawWriteCalls!=raw+2?__LINE__:0;
}

extern "C" unsigned chargingFrameClockCase() {
  BatteryRuntime::injectUsb(false);Serial.connected=true;reusableReceiver.sleeping=true;
  setup();
  for(const uint32_t at=millis();boot.active() && uint32_t(millis()-at)<8000;)cycle();
  if(boot.active() || boot.faulted())return __LINE__;
  reusableReceiver.sleeping=false;
  BatteryRuntime::injectUsb(true);
  for(const uint32_t at=millis();chargingObserver.phase!=GpsBoot::Controller::Phase::VersionWait &&
      uint32_t(millis()-at)<5000;)cycle();
  if(chargingObserver.phase!=GpsBoot::Controller::Phase::VersionWait)return __LINE__;
  mockUarte.deferredTxSize=24;
  for(unsigned i=0;i<500 && chargingObserver.phase==GpsBoot::Controller::Phase::VersionWait;++i){
    reusableReceiver.service();
    const uint32_t now=mockTime;
    mockMillisAdvance=1;
    chargingObserver.update(now);
    mockMillisAdvance=0;
    ++mockTime;
  }
  if(chargingObserver.phase!=GpsBoot::Controller::Phase::SleepTx)
    return chargingObserver.phase==GpsBoot::Controller::Phase::Finish &&
      strstr(chargingObserver.status(),"boot TX incomplete")?9001:__LINE__;
  mockUarte.TXD.AMOUNT=24;mockUarte.EVENTS_ENDTX=1;
  mockUarte.deferredTxSize=0;
  for(const uint32_t at=millis();chargingObserver.active() && uint32_t(millis()-at)<5000;)cycle();
  return chargingObserver.active() || chargingObserver.faulted() || !reusableReceiver.sleeping?__LINE__:0;
}

extern "C" unsigned chargingTxFailureCase(unsigned c) {
  using Controller=GpsBoot::Controller;
  BatteryRuntime::injectUsb(false);Serial.connected=true;reusableReceiver.sleeping=true;
  setup();
  for(const uint32_t at=millis();boot.active() && uint32_t(millis()-at)<8000;)cycle();
  if(boot.active() || boot.faulted() || !suspended)return __LINE__;
  reusableReceiver.sleeping=false;BatteryRuntime::injectUsb(true);
  const bool pmreq=c==1 || c==3;
  const unsigned size=pmreq?24:8;
  mockUarte.deferredTxSize=size;
  mockUarte.TXD.AMOUNT=size;mockUarte.EVENTS_ENDTX=1;
  const auto target=pmreq?Controller::Phase::SleepTx:Controller::Phase::VersionTx;
  for(const uint32_t at=millis();chargingObserver.phase!=target && uint32_t(millis()-at)<6000;)cycle();
  if(chargingObserver.phase!=target || mockUarte.EVENTS_ENDTX)return __LINE__;
  if(c==2 || c==3){mockUarte.TXD.AMOUNT=size-1;mockUarte.EVENTS_ENDTX=1;}
  if(c==4 || c==9)mockUarte.stuckTxStop=true;
  if(c==5)mockUarte.suppressStopEndTx=true;
  if(c==7){
    if(!Tcb3Session::startFromButton() || !resumeAfterBoot)return __LINE__;
    mockUarte.deferredTxSize=0;
    for(unsigned i=0;i<1000000 && TcbDetail::pending;++i)cycle();
    if(!TcbDetail::owned || !GpsReceiver::recordingReady() || chargingObserver.faulted())return __LINE__;
    Tcb3Session::handleCommand("TCB STOP");
    for(unsigned i=0;i<500000 && TcbDetail::owned;++i)cycle();
    return TcbDetail::owned || TcbDetail::locked || SPI.violations?__LINE__:0;
  }
  if(c==9){
    for(const uint32_t at=millis();chargingObserver.phase!=Controller::Phase::Finish &&
        uint32_t(millis()-at)<2000;)cycle();
    if(chargingObserver.phase!=Controller::Phase::Finish)return __LINE__;
    runMs(40);
    mockUarte.TXD.AMOUNT=size;mockUarte.EVENTS_ENDTX=1;
    mockUarte.stuckTxStop=false;mockBootStopTx();
    advanceUs(200000);cycle();
  }
  for(const uint32_t at=millis();chargingObserver.active() && uint32_t(millis()-at)<2000;)cycle();
  const auto& f=chargingObserver.failure;
  if(f.operation!=(pmreq?Controller::Operation::PmreqTx:Controller::Operation::MonVerTx) ||
     f.phase!=target || f.requested!=size ||
     !(f.events & Controller::TxStarted) || (f.events & Controller::TxStopped) ||
     bool(f.events & Controller::EndTx)!=(c==2 || c==3))return __LINE__;
  if(c==4 || c==5){
    if(!chargingFault || !chargingObserver.faulted() || f.released ||
       chargingObserver.shutdownFailure.operation!=Controller::Operation::Shutdown ||
       GpsReceiver::prepareRecording())return __LINE__;
    const unsigned raw=mockUarte.rawWriteCalls;
    Serial.used=0;Serial.output[0]=0;
    SerialConsole::handleCommand("GPS UART STATUS");runMs(200);
    if(!strstr(Serial.output,"op=MON-VER-TX phase=version-tx") ||
       !strstr(Serial.output,"op=SHUTDOWN phase=finish") ||
       !strstr(Serial.output,"released=0"))return __LINE__;
    runMs(15000);
    if(mockUarte.rawWriteCalls!=raw || exportOnce())return __LINE__;
    return 0;
  }
  if(chargingFault || chargingObserver.faulted() || !chargingObserver.transmitFailed() ||
     !f.released || !(f.stopEvents & Controller::EndTx) || mockUarte.ENABLE ||
     chargingAttempts!=1)return __LINE__;
  if((c==0 || c==1) && (f.elapsed<50 || f.amount!=8 || f.stopAmount!=0))return __LINE__;
  if((c==2 || c==3) && f.amount!=size-1)return __LINE__;
  if(c==9 && (!(f.stopEvents & Controller::EndTx) || f.stopAmount!=size))return __LINE__;
  const unsigned raw=mockUarte.rawWriteCalls;
  Serial.used=0;Serial.output[0]=0;
  SerialConsole::handleCommand("GPS UART STATUS");runMs(200);
  if(!strstr(Serial.output,pmreq?"op=PMREQ-TX phase=sleep-tx":"op=MON-VER-TX phase=version-tx") ||
     !strstr(Serial.output,"released=1") || mockUarte.rawWriteCalls!=raw || Serial1.beginCalls)return __LINE__;
  if(c==8){
    usbSize=0;captureUsb=true;SerialConsole::handleCommand("TCB READ");
    if(!Tcb3Session::exporting())return __LINE__;
    for(unsigned i=0;i<100000 && usbSize<100;++i)cycle();
    SerialConsole::handleCommand("GPS UART STATUS");
    GpsReceiver::handleCommand("GPS UART STATUS");
    for(unsigned i=0;i<5000000 && Tcb3Session::exclusive();++i)cycle();
    captureUsb=false;
    if(Tcb3Session::exclusive() || usbSize<100)return __LINE__;
  }
  if(c!=6)mockUarte.deferredTxSize=0;
  while(uint32_t(millis()-chargingAt)<9990)cycle();
  if(chargingObserver.active() || mockUarte.rawWriteCalls!=raw)return __LINE__;
  if(c==6){
    for(const uint32_t at=millis();chargingAttempts<kChargingMaxAttempts && uint32_t(millis()-at)<35000;)cycle();
    if(chargingAttempts!=kChargingMaxAttempts || chargingFault || chargingObserver.active())return __LINE__;
    const unsigned capped=mockUarte.rawWriteCalls;runMs(15000);
    if(chargingObserver.active() || mockUarte.rawWriteCalls!=capped)return __LINE__;
    BatteryRuntime::injectUsb(false);runMs(20);BatteryRuntime::injectUsb(true);
    mockUarte.deferredTxSize=0;
    for(const uint32_t at=millis();(!reusableReceiver.sleeping || chargingObserver.active()) &&
        uint32_t(millis()-at)<20000;)cycle();
    return !reusableReceiver.sleeping || chargingObserver.active() || chargingFault ||
      chargingAttempts!=1?__LINE__:0;
  }
  for(const uint32_t at=millis();(!reusableReceiver.sleeping || chargingObserver.active()) &&
      uint32_t(millis()-at)<12000;)cycle();
  if(!reusableReceiver.sleeping || chargingObserver.active() || chargingFault ||
     chargingAttempts!=2 || f.operation!=(pmreq?Controller::Operation::PmreqTx:Controller::Operation::MonVerTx) ||
     !f.released)return __LINE__;
  return SPI.violations?__LINE__:0;
}

extern "C" unsigned chargingReconnectCyclesCase() {
  using Controller=GpsBoot::Controller;
  const auto step=[](){cycle();advanceUs(4900);};
  const auto wait=[&](uint32_t ms){const uint32_t at=millis();while(uint32_t(millis()-at)<ms)step();};
  BatteryRuntime::injectUsb(false);Serial.connected=true;reusableReceiver.sleeping=true;
  setup();
  for(const uint32_t at=millis();boot.active() && uint32_t(millis()-at)<8000;)step();
  if(boot.active() || boot.faulted())return __LINE__;
  mockTime=0xfffff000UL;
  for(unsigned i=0;i<20;++i){
    reusableReceiver.sleeping=false;
    const unsigned sleeps=reusableReceiver.sleeps;
    const bool priorCooldown=chargingCooldown;
    const uint32_t previous=chargingCooldownAt;
    const unsigned raw=mockUarte.rawWriteCalls;
    BatteryRuntime::injectUsb(true);
    for(const uint32_t at=millis();mockUarte.rawWriteCalls==raw && uint32_t(millis()-at)<18000;)step();
    if(mockUarte.rawWriteCalls!=raw+1 ||
       (priorCooldown && uint32_t(millis()-previous)<kChargingIntervalMs))return __LINE__;
    for(const uint32_t at=millis();(!reusableReceiver.sleeping || chargingObserver.active()) &&
        uint32_t(millis()-at)<10000;)step();
    if(!reusableReceiver.sleeping || chargingObserver.active() || chargingFault ||
       reusableReceiver.sleeps!=sleeps+1 || chargingAttempts!=1 || mockUarte.ENABLE)return __LINE__;
    wait((i%4)*120);
    BatteryRuntime::injectUsb(false);wait(30+(i%5)*110);
    if(chargingObserver.active() || chargingFault)return __LINE__;
  }
  const Controller::Phase phases[]={Controller::Phase::Listen,Controller::Phase::VersionTx,
    Controller::Phase::VersionWait,Controller::Phase::SleepTx,Controller::Phase::Observe};
  for(unsigned i=0;i<5;++i){
    reusableReceiver.sleeping=false;mockUarte.deferredTxSize=i==1?8:i==3?24:0;
    BatteryRuntime::injectUsb(true);
    for(const uint32_t at=millis();chargingObserver.phase!=phases[i] &&
        uint32_t(millis()-at)<20000;)step();
    if(chargingObserver.phase!=phases[i])return __LINE__;
    if(i==3)mockUarte.stuckTxStop=true;
    BatteryRuntime::injectUsb(false);step();
    if(i==3){
      if(chargingObserver.phase!=Controller::Phase::Finish)return __LINE__;
      BatteryRuntime::injectUsb(true);step();
      if(chargingObserver.phase!=Controller::Phase::Finish || chargingAttempts)return __LINE__;
      mockUarte.stuckTxStop=false;mockBootStopTx();
    }
    for(const uint32_t at=millis();chargingObserver.active() && uint32_t(millis()-at)<1000;)step();
    if(chargingObserver.active() || chargingFault || mockUarte.ENABLE)return __LINE__;
    if(i!=3){
      const unsigned raw=mockUarte.rawWriteCalls;wait(200);
      if(mockUarte.rawWriteCalls!=raw)return __LINE__;
      BatteryRuntime::injectUsb(true);
    }else if(chargingAttempts)return __LINE__;
    mockUarte.deferredTxSize=0;reusableReceiver.sleeping=false;
    for(const uint32_t at=millis();(!reusableReceiver.sleeping || chargingObserver.active()) &&
        uint32_t(millis()-at)<20000;)step();
    if(!reusableReceiver.sleeping || chargingObserver.active() || chargingFault || mockUarte.ENABLE ||
       chargingAttempts!=1)return __LINE__;
    BatteryRuntime::injectUsb(false);wait(200);
  }
  return Serial1.beginCalls || Serial1.endCalls || Serial1.writeCalls || mockGpsLowParks ||
    SPI.programs || SPI.erases || SPI.violations?__LINE__:0;
}

extern "C" unsigned postRecordUsbIdleCase(unsigned externalWake) {
  using namespace TcbDetail;
  BatteryRuntime::injectUsb(true);BatteryRuntime::inject(4000,true);Serial.connected=true;
  setup();powerReady();waitIdle();
  if(!Tcb3Session::startFromButton())return __LINE__;
  for(unsigned n=0;n<1000000 && pending;++n)cycle();
  if(!owned || !GpsReceiver::recordingReady())return __LINE__;
  runMs(1000);Tcb3Session::handleCommand("TCB STOP");
  for(unsigned n=0;n<500000 && owned;++n)cycle();
  for(const uint32_t at=millis();(!suspended || standbyObserver.active()) && uint32_t(millis()-at)<6000;)cycle();
  if(owned || locked || !suspended || standbyObserver.active() || chargingFault ||
     !reusableReceiver.sleeping)return __LINE__;
  const unsigned writes=Serial1.writeCalls,begins=Serial1.beginCalls,ends=Serial1.endCalls;
  const unsigned rawWrites=mockUarte.rawWriteCalls,wakes=reusableReceiver.wakes;
  const unsigned sleeps=reusableReceiver.sleeps,lowWrites=mockGpsLowWrites;
  const unsigned programs=SPI.programs,erases=SPI.erases,samples=BatteryRuntime::monitor().s.samples;
  for(unsigned i=0;i<36;++i){
    if(externalWake && i==12)reusableReceiver.sleeping=false;
    Serial.used=0;Serial.output[0]=0;
    SerialConsole::handleCommand("TCB STATUS");
    SerialConsole::handleCommand("GPS STATUS");
    SerialConsole::handleCommand("BAT STATUS");
    advanceUs(5000000);runMs(30);
    if(!suspended || GpsReceiver::wakeActive() ||
       Serial1.writeCalls!=writes || Serial1.beginCalls!=begins || Serial1.endCalls!=ends ||
       reusableReceiver.wakes!=wakes || mockGpsLowWrites!=lowWrites || mockGpsLowParks ||
       SPI.programs!=programs || SPI.erases!=erases)return __LINE__;
  }
  runMs(8000);
  if(BatteryRuntime::monitor().s.samples<=samples || !reusableReceiver.sleeping ||
     reusableReceiver.sleeps!=sleeps+externalWake ||
     mockUarte.rawWriteCalls!=rawWrites+2*externalWake)return __LINE__;
  return SPI.violations?__LINE__:0;
}
