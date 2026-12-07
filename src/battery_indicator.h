#pragma once
#include <stdint.h>
#include "battery_runtime.h"

namespace BatteryIndicator {
constexpr uint32_t kGreenMv = 4020, kYellowMv = 3840;
constexpr uint32_t kSettleMs = 30000, kDisplayMs = 3000, kMeasureTimeoutMs = 1500;
constexpr uint64_t kMaxSampleAgeUs = 3000000;

enum class Band : uint8_t { Unknown, Red, Yellow, Green };
enum class State : uint8_t { Idle, Measuring, Showing };
enum class Reason : uint8_t { None, Usb, Settling, Busy, Cancelled, Conversion, Stale, Timeout };
enum class Action : uint8_t { None, Request, Cancel };

inline Band classify(uint32_t mv) {
  if(mv<2000 || mv>4400)return Band::Unknown;
  return mv>=kGreenMv?Band::Green:mv>=kYellowMv?Band::Yellow:Band::Red;
}

class Controller {
 public:
  Action update(uint32_t now,uint64_t nowUs,bool usb,bool eligible,bool pressed,bool single,
                const BatteryRuntime::AdvisorySample& sample) {
    if(!initialized){initialized=true;offSince=now;wasUsb=usb;}
    if(usb || wasUsb){offSince=now;settled=false;}
    wasUsb=usb;
    if(!usb && uint32_t(now-offSince)>=kSettleMs)settled=true;
    if(usb || !eligible || pressed){
      if(state!=State::Idle){
        state=State::Idle;band=Band::Unknown;
        reason=usb?Reason::Usb:!eligible?Reason::Busy:Reason::Cancelled;
        return Action::Cancel;
      }
      if(single)reason=usb?Reason::Usb:Reason::Busy;
      return Action::None;
    }
    if(state==State::Measuring){
      if(uint32_t(now-requestAt)>=kMeasureTimeoutMs){
        state=State::Idle;reason=Reason::Timeout;return Action::Cancel;
      }
      if(sample.state==BatteryRuntime::AdvisoryState::Failed){
        state=State::Idle;reason=Reason::Conversion;return Action::Cancel;
      }
      if(sample.state==BatteryRuntime::AdvisoryState::Ready){
        if(sample.sampledUs<requestUs || nowUs<sample.sampledUs || nowUs-sample.sampledUs>kMaxSampleAgeUs){
          state=State::Idle;reason=Reason::Stale;return Action::Cancel;
        }
        band=classify(sample.nominalMv);
        if(band==Band::Unknown){state=State::Idle;reason=Reason::Conversion;return Action::Cancel;}
        state=State::Showing;displayAt=now;reason=Reason::None;
      }
    }else if(state==State::Showing && uint32_t(now-displayAt)>=kDisplayMs){
      state=State::Idle;band=Band::Unknown;return Action::Cancel;
    }
    if(single && state==State::Idle){
      if(remaining(now)){reason=Reason::Settling;return Action::None;}
      state=State::Measuring;requestAt=now;requestUs=nowUs;reason=Reason::None;return Action::Request;
    }
    return Action::None;
  }
  void refused(){state=State::Idle;band=Band::Unknown;reason=Reason::Conversion;}
  uint32_t remaining(uint32_t now) const {
    if(!initialized || wasUsb)return kSettleMs;
    if(settled)return 0;
    const uint32_t elapsed=uint32_t(now-offSince);
    return elapsed>=kSettleMs?0:kSettleMs-elapsed;
  }
  State current() const{return state;}
  Band color() const{return state==State::Showing?band:Band::Unknown;}
  Reason rejected() const{return reason;}
 private:
  bool initialized=false,wasUsb=false,settled=false;
  uint32_t offSince=0,requestAt=0,displayAt=0;
  uint64_t requestUs=0;
  State state=State::Idle;
  Band band=Band::Unknown;
  Reason reason=Reason::None;
};
}
