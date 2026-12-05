#include "field_integration.cpp"
void powerReady(){const uint32_t at=millis();do{cycle();}while((!GpsProfile::currentVerified() || GpsReceiver::busy()) && uint32_t(millis()-at)<45000);}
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
  downloadInfo[0]=usbSize;downloadInfo[1]=usbChecksum();return 0;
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
      if(direct || entry || suspended || SPI.sleeps || reusableReceiver.sleeps)return 3;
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
  if(c==10){Profile::supportedVersion=false;return enterStandby() || suspended || SPI.deepPower?7:0;}
  reusableReceiver.factoryWake=c==1 || c==3;
  Serial.connected=false;runMs(3500);reusableReceiver.service();
  if(!standbyPolicy.inStandby() || !suspended || !SPI.deepPower || !reusableReceiver.sleeping || reusableReceiver.sleeps!=1)return 8;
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
    runMs(2000);waitIdle();
    USB_CHECK(suspended && !Serial1.beginCalls && !Serial1.endCalls && !Serial1.writeCalls);
    USB_CHECK(!GpsReceiver::busy() && !GpsReceiver::recordingReady());
    USB_CHECK(GpsPower::controller().state==GpsPower::State::Deferred);
    USB_CHECK(reusableReceiver.sleeping==(c!=3));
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
