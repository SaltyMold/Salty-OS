#ifndef ION_DEVICE_N0110_SHARED_DRIVERS_CONFIG_BOARD_H
#define ION_DEVICE_N0110_SHARED_DRIVERS_CONFIG_BOARD_H

#include <config/internal_flash.h>
#include <config/external_flash.h>
#include <stdint.h>
#include <stddef.h>

namespace Ion {
namespace Device {
namespace Board {
namespace Config {

/* The bootloader, kernel and userland starts should be aligned to the begining of a sector (to flash them easily).
 * The memory layouts are the following:
 * - N0100: 4*16k + 64k + 7*128k
 * - N0110: 4*16k (internal) | 8*4k + 32k + 127 * 64k (external)
 *
 * NB: Total size includes size header and signature footer (unlike length)
 */

constexpr static size_t SignedPayloadSize = 8;
constexpr static size_t SignatureSize = 64;

// RAM
constexpr static uint32_t SRAMAddress = 0x20000000;
constexpr static uint32_t SRAMLength = 0x40000; // 256kB

// Kernal RAM
constexpr static uint32_t KernelSRAMDataBSSLength = 0xC00; // 3k
constexpr static uint32_t KernelStackLength = 0x400; // 1K
constexpr static uint32_t KernelRAMAddress = SRAMAddress + SRAMLength - KernelSRAMDataBSSLength - KernelStackLength;

// Userland RAm
constexpr static uint32_t UserlandSRAMAddress = SRAMAddress;
constexpr static uint32_t UserlandSRAMLength = SRAMLength - KernelSRAMDataBSSLength - KernelStackLength;
constexpr static uint32_t UserlandStackLength = 0x8000; // 32K


/* The bootloader, kernel and userland starts should be aligned to the begining of a sector (to flash them easily).
 * The bootloader should occupty the whole internal flash
 * The memory layouts are the following:
 * - internal flash: 4*16k
 * - external flash: 8*4k + 32K + 127 * 64K
 */

// Bootloader
constexpr static uint32_t BootloaderSize = InternalFlash::Config::TotalSize; // 64kB
constexpr static uint32_t STBootloaderAddress = 0x00100000;
constexpr static uint32_t ITCMInterface = 0x00200000;
constexpr static uint32_t AXIMInterface = 0x08000000;
constexpr static uint32_t BootloaderStartAddress = ITCMInterface;
constexpr static uint32_t BootloaderSectionSize = InternalFlash::Config::TotalSize / InternalFlash::Config::NumberOfSectors;
constexpr static uint32_t BootloaderTrampolineSize = 0x2000; // 8k
constexpr static uint32_t BootloaderTrampolineAddress = BootloaderStartAddress + InternalFlash::Config::NumberOfSectors * BootloaderSectionSize - BootloaderTrampolineSize;

// Slots
constexpr static uint32_t SlotAStartAddress = ExternalFlash::Config::StartAddress;
constexpr static uint32_t SlotBStartAddress = ExternalFlash::Config::StartAddress + ExternalFlash::Config::TotalSize/2;

// Kernel
constexpr static uint32_t KernelSize = 0x20000; // 128kB: userland header at slot + 0x20000

// Userland
constexpr static uint32_t UserlandOffset = KernelSize;

// External apps
constexpr static uint32_t ExternalAppsSectorUnit = 0x10000;

/* The kernel region (KernelSize = 128kB) is: | kernel image (64kB) | persisting bytes (64kB) |
 * Persisting bytes sector layout: | DeviceName (1kB) | ExamBytes (63kB) | */
constexpr static uint32_t KernelImageSize = 0x10000;
constexpr static uint32_t PersistingBytesSectorSize = 0x10000;
constexpr static uint32_t PersistingBytesAStartAddress = ExternalFlash::Config::StartAddress + KernelImageSize;
constexpr static uint32_t PersistingBytesBStartAddress = ExternalFlash::Config::StartAddress + ExternalFlash::Config::TotalSize / 2 + KernelImageSize;
constexpr static uint32_t DeviceNameSectorSize = 0x400;
static_assert(KernelImageSize + PersistingBytesSectorSize == KernelSize, "The persisting bytes must fill the end of the kernel region");
static_assert(PersistingBytesAStartAddress % PersistingBytesSectorSize == 0, "PB A must be aligned on a 64kB sector");
static_assert(PersistingBytesBStartAddress % PersistingBytesSectorSize == 0, "PB B must be aligned on a 64kB sector");

}
}
}
}

#endif

