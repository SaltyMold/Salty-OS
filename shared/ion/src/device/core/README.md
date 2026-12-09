# Salty-OS kernel

This directory holds the Salty-OS kernel, ported from the `version-18` branch
(Epsilon 18.2.2 kernel) into the modern `shared/ion` tree of Epsilon 26.1.0.
The kernel implements the SVC ABI expected by the Epsilon 26 userland.

## Layout

- `device/kernel/`: kernel entry point, boot code, drivers and linker scripts.
  The platform-specific files use the `_stm32f` suffix for the STM32F730 based
  n0110 and n0115.
- `device/kernel/include/`: platform configuration. The n0115 only overrides
  `n0115/config/revision.h`; every other header falls back to `n0110/config`.
- `device/kernel/flash/`: kernel linker scripts for slots A and B.
- `device/shared-core/`: drivers and boot code shared by the kernel
  components (clocks, flash, display, USB, power, ...).
- `include/`: legacy Epsilon 18 public Ion headers used by the kernel. They are
  kept temporarily and will be replaced by the modern `shared/ion/include`
  headers in a later step.
- `kernel_shared/`: legacy Epsilon 18 common Ion implementation (events,
  keyboard, keyboard queue, CRC32). It will also be removed in a later step.

The list of files compiled into the kernel and the linker flags live in
`shared/ion/epsilon.device.kernel.mak`.

## Building

```sh
make -C epsilon PLATFORM=n0110 kernel.A.elf kernel.B.elf
make -C epsilon PLATFORM=n0115 kernel.A.elf kernel.B.elf
make -C epsilon PLATFORM=n0110 kernel.A.bin kernel.B.bin
```

`PLATFORM=n0120` is not supported: the n0120 uses an STM32H7 and still requires
an official Epsilon 26 kernel.

The kernel embeds software version `26.1.0` (the SVC ABI level) and the Git
commit hash. These values are independent from the userland `APP_VERSION`.

## Flash layout

This kernel uses the Salty custom layout: the kernel image occupies the first
64 KiB of each slot and the persisting bytes occupy the next 64 KiB. The
matching userland must therefore be built with `CUSTOM_KERNEL=1` and
`EMBED_EXTRA_DATA=1` so that it links its storage at the same address.
