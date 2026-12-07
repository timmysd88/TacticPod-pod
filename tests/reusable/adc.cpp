#define TACTICPOD_REUSABLE 1
#define TACTICPOD_TCB3_FLASH_ENABLED 1
#define TACTICPOD_TEST_GPIO_TRACE 1
#include "hw/Arduino.h"
uint8_t writes[33]{},modes[33]{};
unsigned gpioTrace[16]{},gpioTraceCount=0;
Adc adc;Power power;uint64_t clockUs=1000000;
namespace MonotonicClock {uint64_t now(){return clockUs;}}
#include "../../src/battery_runtime.cpp"
extern "C" unsigned chargingStartupCase(unsigned){
  writes[14]=writes[22]=HIGH;
  BatteryRuntime::begin();
  if(gpioTrace[0]!=(0x10000|(14<<8)|LOW) || gpioTrace[1]!=(0x20000|(14<<8)|OUTPUT))return 1;
#if defined(TACTICPOD_CHARGE_50MA) && TACTICPOD_CHARGE_50MA
  if(gpioTraceCount!=3 || gpioTrace[2]!=(0x20000|(22<<8)|INPUT) || modes[22]!=INPUT)return 2;
#else
  if(gpioTraceCount!=4 || gpioTrace[2]!=(0x10000|(22<<8)|LOW) ||
     gpioTrace[3]!=(0x20000|(22<<8)|OUTPUT) || writes[22]!=LOW || modes[22]!=OUTPUT)return 2;
#endif
  BatteryRuntime::begin();
#if defined(TACTICPOD_CHARGE_50MA) && TACTICPOD_CHARGE_50MA
  if(gpioTraceCount!=3)return 3;
#else
  if(gpioTraceCount!=4)return 3;
#endif
  return 0;
}
void complete(int raw){
  if(adc.TASKS_CALIBRATEOFFSET){
    adc.EVENTS_CALIBRATEDONE=1;BatteryRuntime::update(false);
    adc.EVENTS_STOPPED=1;BatteryRuntime::update(false);adc.TASKS_CALIBRATEOFFSET=0;
  }
  adc.EVENTS_STARTED=1;BatteryRuntime::update(false);
  BatteryDetail::sample=raw;adc.RESULT.AMOUNT=1;adc.EVENTS_END=1;BatteryRuntime::update(false);
  adc.EVENTS_STOPPED=1;BatteryRuntime::update(false);
}
// One policy measurement is a burst of conversions; each samples the next raw value in `raws`.
void measure(const int* raws,unsigned n){
  complete(raws[0]);
  for(unsigned i=1;i<n;++i){BatteryRuntime::update(true);complete(raws[i]);}
}
void measureSteady(int raw){int r[BatteryRuntime::kBurstSamples];for(auto& x:r)x=raw;measure(r,BatteryRuntime::kBurstSamples);}
bool has(const char* line,const char* text){return strstr(line,text)!=nullptr;}
extern "C" unsigned advisoryAdcCase(unsigned c){
    BatteryRuntime::begin();
    auto& m=BatteryRuntime::monitor();
    const Battery::State before=m.s;
    const Battery::Limits limits=m.limits;
    if(c==7){
      m.calibrate(1000000);m.cell(true);
      if(!BatteryRuntime::requestAdvisory())return 20;
      BatteryRuntime::updateAdvisory(true,true);measureSteady(1500);
      if(BatteryRuntime::advisorySample().state!=BatteryRuntime::AdvisoryState::Ready ||
         m.s.samples!=1 || !m.s.cell || !m.s.calibrated)return 21;
      for(unsigned i=0;i<2;++i){clockUs+=1000000;BatteryRuntime::update(true);measureSteady(1500);}
      return m.trusted(clockUs) && m.mayStart(clockUs)?0:22;
    }
    if(c==8){
      BatteryRuntime::update(true);
      if(!BatteryRuntime::requestAdvisory())return 23;
      measureSteady(1500);
      if(BatteryRuntime::advisorySample().state!=BatteryRuntime::AdvisoryState::Pending)return 24;
      clockUs+=1000000;BatteryRuntime::update(true);measureSteady(1500);
      return BatteryRuntime::advisorySample().state==BatteryRuntime::AdvisoryState::Ready?0:25;
    }
    if(c==10){
      BatteryRuntime::update(true);measureSteady(1500);
      if(!BatteryRuntime::requestAdvisory())return 26;
      BatteryRuntime::updateAdvisory(true,true);
      if(adc.ENABLE || BatteryRuntime::advisorySample().state!=BatteryRuntime::AdvisoryState::Pending)return 27;
      clockUs+=1000000;BatteryRuntime::update(true);measureSteady(1500);
      return BatteryRuntime::advisorySample().state==BatteryRuntime::AdvisoryState::Ready?0:28;
    }
    if(c==5){power.USBREGSTATUS=1;return BatteryRuntime::requestAdvisory()?1:0;}
    if(!BatteryRuntime::requestAdvisory() || BatteryRuntime::requestAdvisory())return 2;
    BatteryRuntime::updateAdvisory(false,true);
    if(!BatteryDetail::burstAdvisory || !BatteryDetail::phase)return 3;
    if(c==9){
      m.calibrate(1000000);m.cell(true);complete(1500);
      if(adc.ENABLE || BatteryRuntime::advisorySample().state!=BatteryRuntime::AdvisoryState::Failed ||
         m.s.samples)return 29;
      BatteryRuntime::update(true);
      return BatteryDetail::phase && !BatteryDetail::burstAdvisory?0:30;
    }
    if(c==1){clockUs+=20001;BatteryRuntime::updateAdvisory(false,true);}
    else if(c==2){complete(0);}
    else if(c==11){complete(700);}
    else if(c==3){
      const int raws[5]={1400,1500,1600,1700,1800};
      complete(raws[0]);
      for(unsigned i=1;i<5;++i){BatteryRuntime::updateAdvisory(false,true);complete(raws[i]);}
    }else if(c==4){
      power.USBREGSTATUS=1;complete(1500);
    }else if(c==6){
      BatteryRuntime::cancelAdvisory();complete(1500);
    }else{
      complete(1500);
      for(unsigned i=1;i<5;++i){BatteryRuntime::updateAdvisory(false,true);complete(1500);}
    }
    const auto sample=BatteryRuntime::advisorySample();
    if(c==0 && (sample.state!=BatteryRuntime::AdvisoryState::Ready || sample.nominalMv!=3904))return 4;
    if(c==0){
      BatteryRuntime::cancelAdvisory();clockUs+=2000000;
      BatteryRuntime::Report report;char line[160];BatteryRuntime::capture(report);
      BatteryRuntime::formatLine(report,9,line,sizeof(line));
      if(!has(line,"Advisory: 3.90 V") || !has(line,"untrusted") ||
         !has(line,"age 2 s") || !has(line,"not protection"))return 31;
    }
    if(((c>=1 && c<=4) || c==11) && sample.state!=BatteryRuntime::AdvisoryState::Failed)return 5;
    if(c==6 && sample.state!=BatteryRuntime::AdvisoryState::Idle)return 6;
    if(adc.ENABLE || BatteryDetail::phase || BatteryDetail::burstCount)return 7;
    if(m.s.samples!=before.samples || m.s.invalid!=before.invalid ||
       m.s.nominalMv!=before.nominalMv || m.s.mv!=before.mv ||
       m.s.filteredMv!=before.filteredMv || m.s.lastUs!=before.lastUs ||
       m.s.valid!=before.valid || m.s.calibrated!=before.calibrated ||
       m.s.cell!=before.cell || m.s.warning!=before.warning ||
       m.s.stop!=before.stop || m.s.hard!=before.hard ||
       m.limits.warn!=limits.warn || m.limits.stop!=limits.stop ||
       m.limits.hard!=limits.hard || m.limits.recover!=limits.recover ||
       BatteryRuntime::timeouts() || !m.mayStart(clockUs))return 8;
    return 0;
}
extern "C" unsigned adcCase(unsigned c){
  BatteryRuntime::begin();
  if(writes[14]!=LOW || modes[14]!=OUTPUT)return 1;
#if defined(TACTICPOD_CHARGE_50MA) && TACTICPOD_CHARGE_50MA
  if(modes[22]!=INPUT)return 1;
#else
  if(writes[22]!=LOW || modes[22]!=OUTPUT)return 1;
#endif
  BatteryRuntime::update(false);if(adc.ENABLE)return 2;
  if(c==2 || c==3){
    adc.ENABLE=c==2?1:0;adc.INTENSET=c==3?1:0;BatteryRuntime::update(true);
    return adc.TASKS_START || adc.TASKS_CALIBRATEOFFSET || (c==2 && !adc.ENABLE)?3:0;
  }
  if(c>=10){
    auto& m=BatteryRuntime::monitor();m.calibrate(1000000);m.cell(true);
    if(m.mayStart(clockUs))return 30;
    if(c==13){
      BatteryRuntime::update(true);m.cell(false);
      while(BatteryDetail::phase){clockUs+=1000;complete(1500);}
      for(unsigned i=0;i<20;++i){clockUs+=50000;BatteryRuntime::update(false);}
      return adc.ENABLE || BatteryRuntime::idleDelayMs(50)!=50 || BatteryRuntime::timeouts()?37:0;
    }
    if(c==12){
      BatteryRuntime::update(true);clockUs+=50000;BatteryRuntime::update(true);
      return !BatteryRuntime::timeouts() || adc.ENABLE || m.mayStart(clockUs)?31:0;
    }
    const uint64_t until=clockUs+4500000;
    while(clockUs<until){
      BatteryRuntime::update(true);
      unsigned pause=BatteryRuntime::idleDelayMs(50);
      if(BatteryDetail::phase && pause>1)return 32;
      clockUs+=pause*1000;
      // Hardware completes asynchronously, independently of the foreground.
      if(BatteryDetail::phase==1)adc.EVENTS_CALIBRATEDONE=1;
      if(BatteryDetail::phase==2)adc.EVENTS_STARTED=1;
      if(BatteryDetail::phase==3){BatteryDetail::sample=c==11?1250:1500;adc.RESULT.AMOUNT=1;adc.EVENTS_END=1;}
      if(BatteryDetail::phase==4 || BatteryDetail::phase==5)adc.EVENTS_STOPPED=1;
    }
    if(BatteryRuntime::timeouts() || !m.trusted(clockUs) || m.s.samples<3)return 33;
    if(c==11)return m.mayStart(clockUs)?34:0;
    if(!m.mayStart(clockUs))return 35;
    clockUs+=3000001;
    return m.mayStart(clockUs) || m.fresh(clockUs)?36:0;
  }
  BatteryRuntime::update(true);
  if(!adc.TASKS_CALIBRATEOFFSET || adc.CH[0].PSELP!=SAADC_CH_PSELP_PSELP_AnalogInput7 || adc.RESULT.PTR%4)return 4;
  if(c==1){clockUs+=20001;BatteryRuntime::update(false);return adc.ENABLE || BatteryRuntime::timeouts()!=1 || BatteryRuntime::monitor().s.valid?5:0;}
  if(c==4)complete(0);
  else if(c==7){
    // A single wild conversion in the burst is trimmed away; the result stays near 3.9 V.
    const int raws[5]={1500,1502,3000,1498,1500};measure(raws,5);
  }else if(c==8){
    // Disagreeing middle readings: the whole burst is discarded, never averaged into a guess.
    const int raws[5]={1400,1500,1600,1700,1800};measure(raws,5);
  }else measureSteady(1500);
  if(adc.ENABLE)return 6;
  auto& m=BatteryRuntime::monitor();
  if(c==4)return m.s.valid || m.s.stop || !m.s.invalid?7:0;
  if(c==8)return m.s.valid || m.s.samples || m.s.invalid || BatteryDetail::noisyCount!=1?15:0;
  if(c==7)return !m.s.valid || m.s.samples!=1 || m.s.nominalMv<3900 || m.s.nominalMv>3910?16:0;
  if(!m.s.valid || m.s.nominalMv!=3904 || m.s.calibrated || m.s.cell || m.s.stop)return 8;
  if(m.s.samples!=1)return 17; // Five conversions make exactly one policy sample.
  if(c==5){power.USBREGSTATUS=1;return !BatteryRuntime::usbPresent()?9:0;}
  if(c==6){
    if(BatteryRuntime::command("BAT CAL 0") || BatteryRuntime::command("BAT LIMITS 3500 3600 3300 3700"))return 10;
    if(!BatteryRuntime::command("BAT CAL 3904") || !BatteryRuntime::command("BAT MODE CELL"))return 11;
    if(m.trusted(clockUs))return 12;
    for(unsigned i=0;i<3;++i){clockUs+=1000000;BatteryRuntime::update(true);measureSteady(1500);}
    if(!m.trusted(clockUs) || m.s.stop)return 13;
    char output[256];unsigned n=BatteryRuntime::format(output,sizeof(output));
    BatteryRuntime::Report r;char l[160];
    BatteryRuntime::capture(r);
    if(!r.estimate || r.percent!=64 || r.category!=Battery::Category::Half || !r.trusted)return 18;
    const char* want[]={"Battery status","Voltage: 3.90 V","Filtered: 3.90 V","Estimated charge: 64% (voltage-based estimate)",
      "Category: HALF","ADC: CALIBRATED","Measurement: TRUSTED","Charging: UNKNOWN","Low-voltage protection: ARMED"};
    for(unsigned i=0;i<9;++i){unsigned n=BatteryRuntime::formatLine(r,i,l,sizeof(l));
      if(!n || n>200 || !has(l,want[i]) || l[n-1]!='\n')return 19;}
    if(!BatteryRuntime::formatLine(r,9,l,sizeof(l)) || !has(l,"Advisory: UNAVAILABLE") ||
       BatteryRuntime::formatLine(r,10,l,sizeof(l)))return 20;
    if(!strstr(output,"gain_ppm=1000000") || !strstr(output,"limits=3600/3500/3300/3700") || n>=255 || output[n-1]!='\n')return 14;
  }
  if(c==9){
    // Untrusted: never a category or percentage, only the plain measurements and honest flags.
    BatteryRuntime::Report r;char l[160];BatteryRuntime::capture(r);
    if(r.estimate || r.trusted || r.category!=Battery::Category::Unknown)return 21;
    const char* want[]={"Battery status","Voltage: 3.90 V","Filtered: 3.90 V","Estimated charge: UNKNOWN",
      "Category: UNKNOWN","ADC: UNCALIBRATED","Measurement: UNTRUSTED","Charging: UNKNOWN","Low-voltage protection: NOT ARMED"};
    for(unsigned i=0;i<9;++i){BatteryRuntime::formatLine(r,i,l,sizeof(l));if(!has(l,want[i]))return 22;}
    char output[300];BatteryRuntime::format(output,sizeof(output));
    if(!has(output,"source=ADC_UNVALIDATED") || !has(output,"trusted=0") || !has(output,"calibrated=0") || !has(output,"cell=0"))return 23;
    // Armed and calibrated, then a stale reading: category falls back to UNKNOWN.
    if(!BatteryRuntime::command("BAT CAL 3904") || !BatteryRuntime::command("BAT MODE CELL"))return 24;
    for(unsigned i=0;i<3;++i){clockUs+=1000000;BatteryRuntime::update(true);measureSteady(1500);}
    BatteryRuntime::capture(r);if(!r.estimate || r.category!=Battery::Category::Half)return 25;
    clockUs+=3500000;BatteryRuntime::update(false);BatteryRuntime::capture(r);
    if(r.trusted || r.estimate || r.category!=Battery::Category::Unknown)return 26;
  }
  return 0;
}
