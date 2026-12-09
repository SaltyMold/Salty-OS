#ifndef ION_DEVICE_N0110_SHARED_DRIVERS_CONFIG_REVISION_H
#define ION_DEVICE_N0110_SHARED_DRIVERS_CONFIG_REVISION_H

/* Hardware differences between the calculator models sharing the n0110
 * sources. The n0115 provides its own version of this file in
 * shared/ion/src/device/core/device/kernel/include/n0115/config/revision.h, which takes
 * precedence over this one. */

namespace Ion {
namespace Device {
namespace Revision {
namespace Config {

// FCC identifier reported to the userland
constexpr static const char * FCCId = "2ALWP-N0110";

// Supply voltage of the MCU. It is also the ADC reference voltage.
constexpr static float SupplyVoltage = 2.8f;

// Device release number reported in the USB device descriptor (bcdDevice)
constexpr static int BCDDevice = 0x0110;

/* On the oldest PCBs (version 0), the USB Vbus pin is wired to the alternate
 * function of the OTG peripheral. On the following PCBs it is read as a
 * floating input. */
constexpr static bool VbusDependsOnPCBVersion = true;

}
}
}
}

#endif
