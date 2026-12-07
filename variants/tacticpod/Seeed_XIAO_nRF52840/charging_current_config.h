#pragma once

#if defined(TACTICPOD_CHARGE_50MA) && TACTICPOD_CHARGE_50MA
#define TACTICPOD_CHARGE_CURRENT_NOMINAL_MA 50
#else
#define TACTICPOD_CHARGE_CURRENT_NOMINAL_MA 100
#endif

namespace TacticPodCharging {
constexpr unsigned nominalCurrentMa = TACTICPOD_CHARGE_CURRENT_NOMINAL_MA;
}
