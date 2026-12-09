#include <shared-core/drivers/board_unprivileged.h>
#include <shared-core/drivers/userland_header.h>

namespace Ion {
namespace Device {
namespace Board {

uint32_t userlandStart() {
  return reinterpret_cast<uint32_t>(userlandHeader()) + sizeof(UserlandHeader);
}

}
}
}
