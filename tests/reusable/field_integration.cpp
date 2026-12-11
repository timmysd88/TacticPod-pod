// Production setup/loop, physical-button path, asynchronous recorder and UBX
// transaction model. Never notify the LED directly in these integration cases.
void preparationWakeLed();
#define TCB_SIM_IMU_BEGIN preparationWakeLed
#include "integration.cpp"
uint32_t fieldStep=0;

unsigned eventCount(FieldTrace::Kind kind) {
  const auto& b=FieldTrace::buffer();unsigned n=0;
  for(unsigned i=0;i<b.count;++i)if(b.events[(b.head+i)%64].kind==kind)++n;
  return n;
}
void runMs(unsigned ms) {const uint32_t at=millis();while(uint32_t(millis()-at)<ms)cycle();}
bool green(){return mockPinLevels[LED_GREEN]==LOW && mockPinLevels[LED_RED]!=LOW;}
bool yellow(){return mockPinLevels[LED_GREEN]==LOW && mockPinLevels[LED_RED]==LOW && mockPinLevels[LED_BLUE]==HIGH;}
bool watchPreparationWake=false,preparationWakeGreen=false;
void preparationWakeLed(){
  if(watchPreparationWake)preparationWakeGreen=green();
}
extern "C" unsigned batteryFieldCase(unsigned c) {
  Serial.connected=true;setup();startupPending=false;waitIdle();
  BatteryRuntime::inject(4000,c!=2);
  Serial.connected=false;runMs(3500);
  if(!standbyPolicy.inStandby())return 1;
  const unsigned wakes=reusableReceiver.wakes, programs=SPI.programs,
    releases=SPI.releases, imuBegins=mockImuBegins;
  advanceUs(30000000);cycle();
  const auto before=BatteryRuntime::monitor().s;
  mockButtonLow=true;runMs(150);mockButtonLow=false;
  if(c==3){runMs(100);BatteryRuntime::injectUsb(true);}
  runMs(800);
  if(c==0 || c==1){
    if(!yellow() || !standbyPolicy.inStandby())return 2;
    if(reusableReceiver.wakes!=wakes || SPI.programs!=programs ||
       SPI.releases!=releases || mockImuBegins!=imuBegins)return 3;
    if(BatteryRuntime::monitor().s.samples!=before.samples || BatteryRuntime::monitor().s.cell ||
       BatteryRuntime::monitor().s.calibrated)return 4;
    if(c==1){BatteryRuntime::injectUsb(true);runMs(100);if(yellow())return 5;}
    else {runMs(3000);if(yellow() || !standbyPolicy.inStandby())return 6;}
  }else if(yellow() || mockPinLevels[LED_RED]==LOW || mockPinLevels[LED_GREEN]==LOW)return 7;
  return 0;
}
extern "C" unsigned fieldCase(unsigned c) {
  using namespace TcbDetail;
  if(c==6)mockButtonLow=true;
  if(c==9)mockImuBeginStatus=1;
  Serial.connected=true;setup();startupPending=false;
  if(c<8)waitIdle(); // Startup LED cases observe the boot window itself.
  if(c==8 || c==9) {
    // Startup indication: exactly three 150 ms blue flashes, only after a successful startup; never green/red.
    unsigned flashes=0;bool was=false,bad=false;uint32_t edgeAt=millis();const uint32_t t0=millis();
    while(uint32_t(millis()-t0)<2500) {
      cycle();
      const bool blue=mockPinLevels[LED_BLUE]==LOW;
      if(mockPinLevels[LED_GREEN]==LOW || mockPinLevels[LED_RED]==LOW)bad=true;
      if(blue!=was) {
        const uint32_t now=millis(),held=now-edgeAt;
        if(blue){++flashes;if(flashes>1 && (held<148 || held>152))bad=true;}
        else if(held<148 || held>152)bad=true;
        edgeAt=now;was=blue;
      }
    }
    if(bad || was)return c==8?90:92;
    return flashes==(c==8?3u:0u)?0:(c==8?91:93);
  }
  fieldStep=1;
  // Fixtures preserve the same old physical session prefix used by recorder tests.
  BatteryRuntime::inject(4000,true);mockImuReadCostUs=30;SPI.programDelayMs=10;
  runMs(600);
  if(c==7) {
    while(GpsReceiver::busy())cycle();
    auto& b=FieldTrace::buffer();b=FieldTrace::Buffer{};
    for(unsigned i=0;i<80;++i)FieldTrace::note(FieldTrace::Kind::Press,millis(),0,i);
    if(b.count!=64 || b.overwritten!=16)return 70;
    Serial.freeSpace=0;SerialConsole::handleCommand("FIELD EVENTS");runMs(100);
    if(b.count!=64 || Serial.overfilledWrites)return 71;
    Serial.freeSpace=256;runMs(100);
    return b.count || b.remaining || !strstr(Serial.output,"overwritten=16") ? 72:0;
  }
  if(c==6){runMs(6000);return owned || pending || eventCount(FieldTrace::Kind::StartAccepted)?60:0;}
  if(c==4 || c==5) {
    if(c==4)reusableReceiver.scenario=107; // Commit NAK, rollback verified: target NOT ready.
    else {reusableGpsEnabled=false;receivedValid=false;}
    mockButtonLow=false;runMs(50);mockButtonLow=true;runMs(3100);
    for(unsigned n=0;n<1000000 && pending;++n)cycle();
    if(owned || pending || SPI.programs || eventCount(FieldTrace::Kind::SessionCreated))return 41;
    if(!GpsReceiver::preparationFailed() || GpsProfile::currentVerified())return 42;
    return 0;
  }
  if(c==2 || c==3){
    GpsReceiver::prepareRecording();
    const uint32_t at=millis();
    while(GpsReceiver::busy() && uint32_t(millis()-at)<45000)cycle();
    if(!GpsReceiver::recordingReady())return 99;
  }
  if(c==2) { // A receiver reset during standby is discovered/recovered on wake.
    memcpy(reusableReceiver.db,ProfileModel::desired,sizeof(reusableReceiver.db));
    if(!GpsProfile::startCheck(false))return 20;
    while(GpsProfile::active()){cycle();}
    if(!GpsProfile::currentVerified())return 21;
    Serial.connected=false;runMs(3500);
    if(!standbyPolicy.inStandby() || mockPinLevels[LED_BLUE]!=HIGH)return 22;
    memcpy(reusableReceiver.db,ProfileModel::initial,sizeof(reusableReceiver.db));
    if(GpsProfile::currentVerified())return 23;
  }
  if(c==3) { // Audit detects profile loss while awake, ACK alone never suffices.
    memcpy(reusableReceiver.db,ProfileModel::desired,sizeof(reusableReceiver.db));
    if(!GpsProfile::startCheck(false))return 30;
    while(GpsProfile::active())cycle();
    if(!GpsProfile::currentVerified())return 31;
    memcpy(reusableReceiver.db,ProfileModel::initial,sizeof(reusableReceiver.db));
    if(!GpsProfile::startCheck(true))return 32;
    unsigned unverified=0;
    while(GpsProfile::active()){if(!GpsProfile::currentVerified())++unverified;cycle();}
    if(!unverified || !GpsProfile::currentVerified() || !reusableReceiver.testConfigured())return 33;
    if(!eventCount(FieldTrace::Kind::GpsInvalidated))return 34;
    return reusableReceiver.safe()?0:35;
  }
  // Idle USB must never emit periodic recording colours.
  if(c!=2){runMs(3000);if(mockPinLevels[LED_BLUE]!=HIGH || green())return 1;}
  // Bounce shorter than debounce cannot create a start.
  mockButtonLow=true;runMs(10);mockButtonLow=false;runMs(50);
  if(owned || pending || SPI.programs)return 2;
  mockButtonLow=true;runMs(3100);
  if(!pending && !owned)return 3;
  if(pending && SPI.programs)return 4; // No flash allocation before fresh GPS audit.
  for(unsigned n=0;n<600000 && !owned && !locked;++n)cycle();
  fieldStep=2;
  if(!owned)return 50;
  if(locked)return 51;
  if(!reusableReceiver.testConfigured())return 52;
  if(!GpsProfile::currentVerified())return 53;
  // Holding the same press past startup never creates a second session.
  runMs(3500);
  if(!green() || mockPinLevels[LED_BLUE]!=HIGH || mockPinLevels[LED_RED]!=HIGH)return 80; // Solid green while recording.
  fieldStep=3;
  if(eventCount(FieldTrace::Kind::StartAccepted)!=1 || eventCount(FieldTrace::Kind::SessionCreated)!=1)return 6;
  mockButtonLow=false;runMs(80);
  // A standalone long hold while recording must not stop or start another session.
  mockButtonLow=true;runMs(3200);mockButtonLow=false;runMs(80);
  if(!Tcb3Session::recording() || eventCount(FieldTrace::Kind::SessionCreated)!=1)return 7;
  fieldStep=4;
  mockButtonLow=true;runMs(200);mockButtonLow=false;runMs(100);
  if(eventCount(FieldTrace::Kind::StopArmed)!=1)return 8;
  fieldStep=5;
  mockButtonLow=true;
  for(unsigned n=0;n<60000 && !eventCount(FieldTrace::Kind::StopAccepted);++n)cycle();
  if(!eventCount(FieldTrace::Kind::StopAccepted) || Tcb3Session::recording() || !finishing)return 9;
  if(green())return 10; // Solid green ends the instant recording stops, before the footer commits.
  fieldStep=6;
  if(c==1)SPI.denyWel=true;
  mockButtonLow=false;
  for(unsigned n=0;n<500000 && owned && !locked;++n) {
    if(!store.stats.finished && green())return 11;
    cycle();
  }
  if(c==1) {
    bool redSeen=false;const uint32_t faultAt=millis();
    while(uint32_t(millis()-faultAt)<2100) {
      cycle();if(mockPinLevels[LED_RED]==LOW && mockPinLevels[LED_GREEN]==HIGH)redSeen=true;
    }
    if(!Tcb3Session::faulted() || eventCount(FieldTrace::Kind::Complete) || green())return 12;
    return redSeen?0:43;
  }
  fieldStep=7;
  if(owned || locked || !store.stats.finished || reason!=Tcb3::Reason::Clean)return 13;
  cycle();
  if(green() || eventCount(FieldTrace::Kind::Complete)!=1)return 14; // Clean finish adds no stop animation.
  runMs(700);if(green() || mockPinLevels[LED_BLUE]!=HIGH || mockPinLevels[LED_RED]!=HIGH)return 17;
  if(eventCount(FieldTrace::Kind::Complete)!=1 || eventCount(FieldTrace::Kind::SessionCreated)!=1)return 18;
  // Return to standby with USB removed, then wake on USB without any new start.
  Serial.connected=false;runMs(3500);
  if(!standbyPolicy.inStandby())return 19;
  Serial.connected=true;runMs(100);
  return owned || pending || eventCount(FieldTrace::Kind::SessionCreated)!=1 ? 40 : 0;
}

extern "C" unsigned preparationLedCase(unsigned c) {
  using namespace TcbDetail;
  const bool delayedWake=c==0 || c==9;
  if(c==4)SPI.memory[0xffd000]=0;
  if(c==5)SPI.memory[0x39040]=0;
  Serial.connected=true;setup();waitIdle();
  BatteryRuntime::inject(4000,true);
  const uint32_t bootAt=millis();
  // This fixture intentionally needs an awake, verified pre-recording profile.
  GpsReceiver::prepareRecording();
  while((!GpsProfile::currentVerified() || GpsReceiver::busy()) &&
        uint32_t(millis()-bootAt)<45000)cycle();
  if(!GpsProfile::currentVerified() || GpsReceiver::busy())return 101;
  if(c<2 || delayedWake){
    reusableReceiver.factoryWake=true;
    Serial.connected=false;runMs(4500);reusableReceiver.service();
    if(!standbyPolicy.inStandby() || !reusableReceiver.sleeping ||
       mockPinLevels[LED_GREEN]!=HIGH)return 102;
  }

  mockButtonLow=false;runMs(50);
  mockButtonLow=true;updateFieldControls();
  advanceUs(25000);updateFieldControls();
  advanceUs(2999000);updateFieldControls();
  if(startAttempt || pending || owned || green() || SPI.programs)return 103;
  if(delayedWake){reusableGpsEnabled=false;watchPreparationWake=true;}
  if(c==1)reusableReceiver.missing=true;
  if(c==2){
    memcpy(reusableReceiver.db,ProfileModel::initial,sizeof(reusableReceiver.db));
    reusableReceiver.scenario=107;
  }
  if(c==3)BatteryRuntime::monitor().cell(true);
  advanceUs(1000);const uint32_t acceptedAt=millis();updateFieldControls();
  if(c==3){
    if(startAttempt || pending || owned || green() || mockPinLevels[LED_RED]!=LOW)return 104;
  }else if(!startAttempt || !pending || owned || !green())return 105;

  if(delayedWake){
    if(standbyPolicy.inStandby() || !GpsPower::controller().active() ||
       !preparationWakeGreen)return 106;
    if(c==9){mockButtonLow=false;updateFieldControls();}
    while(uint32_t(millis()-acceptedAt)<2100){
      cycle();updateFieldControls();
      const bool expected=uint32_t(millis()-acceptedAt)%1000<500;
      if(green()!=expected || owned || !pending || SPI.programs ||
         mockPinLevels[LED_RED]==LOW || mockPinLevels[LED_BLUE]==LOW)return 107;
      if(c==9 && (!startAttempt || !waitingGps || GpsReceiver::recordingReady() ||
         standbyPolicy.inStandby()))return 118;
    }
    if(c==9 && (physicalButton.pressed() ||
       eventCount(FieldTrace::Kind::Release)!=1))return 119;
    reusableGpsEnabled=true;
  }
  if(c==6)Tcb3Session::handleCommand("TCB STOP");
  if(c==7){
    gpsWaitAt=millis()-90000;
    Tcb3Session::update(false);
    if(pending)return 108;
  }
  if(c==8){
    for(unsigned n=0;n<1000000 && waitingGps && pending;++n)cycle();
    if(waitingGps || !pending || owned)return 109;
    BatteryRuntime::monitor().cell(true);
  }
  for(unsigned n=0;n<1000000 && pending;++n){
    cycle();updateFieldControls();
    if(pending && !Tcb3Session::faulted() && !Tcb3Session::storagePreparing() &&
       green()!=(uint32_t(millis()-acceptedAt)%1000<500))return 117;
  }
  updateFieldControls();
  // A deliberate start on a pod without room now resets once and records (automatic pre-recording reset).
  if(c==4)return owned && Tcb3Session::recording() && !pending && !startAttempt && SPI.erases && green() ? 0 : 130;
  if(delayedWake){
    if(!owned || startAttempt || !Tcb3Session::recording() ||
       !GpsProfile::currentVerified() || Serial1.baud!=38400 ||
       !reusableReceiver.baudChanges)return 110;
    const uint32_t activeAt=millis();
    while(uint32_t(millis()-activeAt)<1200){
      cycle();updateFieldControls();
      if(!green() || mockPinLevels[LED_RED]==LOW || mockPinLevels[LED_BLUE]==LOW)return 111;
    }
    if(c==9){
      if(physicalButton.pressed() || !Tcb3Session::recording() || standbyPolicy.inStandby() ||
         eventCount(FieldTrace::Kind::StartAccepted)!=1 ||
         eventCount(FieldTrace::Kind::SessionCreated)!=1 ||
         eventCount(FieldTrace::Kind::StopArmed) ||
         eventCount(FieldTrace::Kind::StopAccepted))return 120;
#if TACTICPOD_BLE
      if(BleRuntime::active())return 121;
#endif
    }
    return 0;
  }
  if(owned || pending || startAttempt || SPI.programs || eventCount(FieldTrace::Kind::SessionCreated))return 112;
  if(c==5 && !Tcb3Session::faulted())return 113;
  bool redSeen=mockPinLevels[LED_RED]==LOW;
  for(unsigned age=0;age<2200;age+=100){
    advanceUs(100000);updateFieldControls();
    if(green())return 114;
    if(mockPinLevels[LED_RED]==LOW)redSeen=true;
    if(c!=5 && age>=500 && mockPinLevels[LED_RED]==LOW)return 115;
  }
  return !redSeen || SPI.programs || SPI.erases ? 116:0;
}
