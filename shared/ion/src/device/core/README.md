# Salty-OS kernel

This directory holds the Salty-OS kernel, ported from the `version-18` branch
(Epsilon 18.2.2 kernel) into the modern `shared/ion` tree of Epsilon 26.1.0.
The kernel implements the SVC ABI expected by the Epsilon 26 userland.

## Layout

- `device/kernel/`: kernel entry point, boot code, drivers and linker scripts.
  The STM32F730 platform files use the `_stm32f` suffix so that they can be
  shared by the n0110 and n0115.
- `device/kernel/include/`: platform configuration. The n0115 only overrides
  `n0115/config/revision.h`; every other header falls back to `n0110/config`.
  The configuration is flat: each platform header contains all its constants.
- `device/kernel/flash/`: kernel linker scripts for slots A and B.
- `device/shared-core/`: kernel drivers shared by the components (clocks,
  flash, display, USB, power, ...). The boot code (`rt0`, `ssp`) is the modern
  shared implementation from `shared/ion/src/device/shared/boot`.

The kernel uses the modern Ion public headers from `shared/ion/include` and the
common Ion implementation from `shared/ion/src/shared` (events, keyboard,
keyboard queue, layout events).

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
