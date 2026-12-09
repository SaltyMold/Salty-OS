# Salty-OS kernel

This directory holds the Salty-OS kernel, ported from the `version-18` branch
(Epsilon 18.2.2 kernel) into the modern `shared/ion` tree of Epsilon 26.1.0.
The kernel implements the SVC ABI expected by the Epsilon 26 userland.

## Layout

The kernel is based on Epsilon 18 and therefore keeps its own internal layout.
It is intentionally isolated from the modern userland sources:

- `include/`: public Ion headers used by the kernel (Epsilon 18 API, extended
  with the Salty events such as `Idle` and the spinner colors).
- `kernel_shared/`: common Ion implementation compiled into the kernel
  (events, keyboard, keyboard queue, CRC32).
- `device/kernel/`: kernel entry point, drivers and linker scripts.
- `device/shared/`: drivers shared by the kernel and the other Epsilon 18
  firmware components (clocks, flash, display, USB, ...).
- `device/n0110/`: n0110 platform code. The n0115 reuses it and only overrides
  `device/n0115/shared/drivers/config/revision.h`.
- `device/include/`: header search paths expected by the modern build system
  (config files live under `device/n0110/shared/drivers/config`).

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
