#pragma once
#include "tcb3_test_limits.h"
#if TACTICPOD_REUSABLE
#include "battery_monitor.h"
#include "battery_gauge.h"
namespace BatteryRuntime {
constexpr unsigned kBurstSamples=5; // Conversions per measurement (real ADC backend).
void begin();
void update(bool allowStart=true);
unsigned idleDelayMs(unsigned requested); // Active ADC/burst needs prompt foreground service.
Battery::Monitor& monitor();
bool command(const char* line); // RAM-only configuration; caller requires idle.
unsigned format(char*,unsigned); // Legacy single machine-readable "BAT source=..." line.
void noteLoad(bool active); // Recording/flash activity: voltage sags, so estimates may not rise.
enum class AdvisoryState : uint8_t { Idle, Pending, Ready, Failed };
struct AdvisorySample {
  AdvisoryState state = AdvisoryState::Idle;
  uint32_t nominalMv = 0;
  uint64_t sampledUs = 0;
};
bool requestAdvisory();
void cancelAdvisory();
AdvisorySample advisorySample();
void updateAdvisory(bool allowProtection, bool allowAdvisory);
// Snapshot, then one human-readable line per formatLine() call (0 when finished).
struct Report {
  bool fresh=false,trusted=false,calibrated=false,cell=false,usb=false,estimate=false,chargeInfluenced=false;
  uint32_t mv=0,filteredMv=0;unsigned percent=0;Battery::Category category=Battery::Category::Unknown;
  AdvisorySample advisory{};uint64_t advisoryAgeUs=0;
};
void capture(Report&);
unsigned formatLine(const Report&,unsigned index,char*,unsigned capacity);
uint32_t timeouts();
bool usbPresent();
#ifdef TACTICPOD_BATTERY_SIM
void inject(uint32_t millivolts,bool valid=true); // Host harness only, no USB command.
void injectUsb(bool present); // Host harness only: simulated VBUS.
#endif
}
#else
namespace BatteryRuntime {inline void begin(){} }
#endif
