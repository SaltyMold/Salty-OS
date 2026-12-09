#ifndef ION_DEVICE_SHARED_SERIAL_NUMBER_H
#define ION_DEVICE_SHARED_SERIAL_NUMBER_H

namespace Ion {
namespace Device {
namespace SerialNumber {

constexpr static int k_serialNumberLength = 16;

void copy(char * buffer);

}
}
}

#endif
