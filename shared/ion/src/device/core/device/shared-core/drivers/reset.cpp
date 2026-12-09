#include "reset.h"
#include <shared-core/drivers/cache.h>
#include <shared-core/regs/regs.h>

namespace Ion {
namespace Device {
namespace Reset {

using namespace Regs;

/* RCC_CSR (STM32F7): bit 28 = SFTRSTF (software reset), bit 24 = RMVF. */
static ResetType sLastResetType = ResetType::Hardware;

void captureLastResetType() {
  volatile uint32_t * rccCSR = reinterpret_cast<volatile uint32_t *>(0x40023874);
  uint32_t csr = *rccCSR;
  sLastResetType = (csr & (1 << 28)) ? ResetType::Software : ResetType::Hardware;
  *rccCSR = csr | (1 << 24);  // clear the reset flags
}

ResetType lastResetType() {
  return sLastResetType;
}

void core() {
  // Perform a full core reset
  Ion::Device::Cache::dsb(); // Complete all memory accesses
  CORTEX.AIRCR()->requestReset();
  Ion::Device::Cache::dsb();
  // Wait until reset
  while (true) {
    asm("nop");
  }
}

/* jump is executed from the internal flash only as it might shutdown the
 * external flash. */

void jump(uint32_t jumpIsrVectorAddress, bool useMainStack) {
  /* Jump to the reset service routine after having reset the stack pointer.
   * Both addresses are fetched from the base of the Flash memory, just like a
   * real reset would. These operations should be made at once, otherwise the C
   * compiler might emit some instructions that modify the stack inbetween. */

  uint32_t * stackPointerAddress = reinterpret_cast<uint32_t *>(jumpIsrVectorAddress);
  uint32_t * resetHandlerAddress = stackPointerAddress + 1;

  if (useMainStack) {
    asm volatile (
        "msr MSP, %[stackPointer] ; bx %[resetHandler]"
        : :
        [stackPointer] "r" (*stackPointerAddress),
        [resetHandler] "r" (*resetHandlerAddress)
        );
  } else {
    asm volatile (
        "msr PSP, %[stackPointer] ; bx %[resetHandler]"
        : :
        [stackPointer] "r" (*stackPointerAddress),
        [resetHandler] "r" (*resetHandlerAddress)
        );
  }
}

}
}
}

