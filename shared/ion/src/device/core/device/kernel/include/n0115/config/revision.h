#ifndef ION_DEVICE_N0115_SHARED_DRIVERS_CONFIG_REVISION_H
#define ION_DEVICE_N0115_SHARED_DRIVERS_CONFIG_REVISION_H

/* Hardware differences of the n0115 compared to the n0110. See
 * shared/ion/src/device/core/device/kernel/include/n0110/config/revision.h. */

namespace Ion {
namespace Device {
namespace Revision {
namespace Config {

// The n0115 has no FCC identifier
constexpr static const char * FCCId = "NA";

// The n0115 is powered at 3.3V (2.8V on the n0110)
constexpr static float SupplyVoltage = 3.3f;

constexpr static int BCDDevice = 0x0115;

/* There is no n0115 with an old PCB: the Vbus pin is always a floating
 * input. */
constexpr static bool VbusDependsOnPCBVersion = false;

}
}
}
}

#endif
