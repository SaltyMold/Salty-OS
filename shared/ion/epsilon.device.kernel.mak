# Kernel sources, ported from the Epsilon 18 kernel (Salty-OS version-18
# branch) into the modern shared/ion tree.
#
# The legacy kernel keeps its own internal source layout under
# src/device/core/{device,include,kernel_shared}. It is compiled against its
# own copies of the Epsilon 18 public headers and shared Ion implementation,
# which is why the include directories below are added for the kernel objects
# only.
#
# Only n0110 and n0115 are supported by this kernel: n0120 has a different MCU
# (STM32H7) and still needs an official Epsilon 26 kernel.

_kernel_core := $(PATH_ion)/src/device/core

_sources_ion_kernel := \
$(addprefix device/core/device/kernel/, \
  boot/isr.c \
  boot/rt0.cpp \
  drivers/assert.cpp \
  drivers/authentication.cpp \
  drivers/battery.cpp \
  drivers/board.cpp \
  drivers/circuit_breaker.cpp \
  drivers/compilation_flags.cpp \
  drivers/display.cpp \
  drivers/events.cpp \
  drivers/exam_mode.cpp \
  drivers/kernel_header.cpp \
  drivers/keyboard.cpp \
  drivers/led.cpp \
  drivers/power.cpp \
  drivers/salty_kernel_header.cpp \
  drivers/svcall_handler.cpp \
  drivers/svcall_handler_as.S \
  drivers/swd.cpp \
  drivers/timing.cpp \
  drivers/usb.cpp \
  drivers/wakeup.cpp \
  main.cpp \
) \
$(addprefix device/core/device/n0110/kernel/, \
  boot/rt0.cpp \
  drivers/board.cpp \
  drivers/cortex_control.S \
  drivers/exam_mode_device.cpp \
  drivers/external_flash.cpp \
  drivers/fcc_id.cpp \
  drivers/flash_privileged.cpp \
  drivers/led.cpp \
  drivers/power.cpp \
) \
$(addprefix device/core/device/shared/, \
  boot/rt0.cpp \
  boot/ssp.c \
  drivers/backlight.cpp \
  drivers/backlight_advanced.cpp \
  drivers/base64.cpp \
  drivers/battery.cpp \
  drivers/battery_charge.cpp \
  drivers/board_frequency.cpp \
  drivers/board_privileged.cpp \
  drivers/board_unprivileged.cpp \
  drivers/crc32.cpp \
  drivers/display.cpp \
  drivers/internal_flash.cpp \
  drivers/internal_flash_otp.cpp \
  drivers/keyboard.cpp \
  drivers/led.cpp \
  drivers/power.cpp \
  drivers/random.cpp \
  drivers/reset.cpp \
  drivers/serial_number.cpp \
  drivers/timing.cpp \
  drivers/usb.cpp \
  drivers/usb_privileged.cpp \
  drivers/usb_unprivileged.cpp \
  drivers/wakeup.cpp \
) \
$(addprefix device/core/device/n0110/shared/drivers/, \
  board_privileged.cpp \
  board_unprivileged.cpp \
  cache.cpp \
  flash_privileged.cpp \
  flash_unprivileged.cpp \
  power_configuration.cpp \
  trampoline.cpp \
  usb.cpp \
) \
$(addprefix device/core/kernel_shared/, \
  crc32_eat_byte.cpp \
  events.cpp \
  events_modifier.cpp \
  keyboard.cpp \
  keyboard_queue.cpp \
  keyboard/layout_B3/layout_events.cpp \
)

_kernel_include_dirs := \
  $(_kernel_core)/include \
  $(_kernel_core) \
  $(_kernel_core)/device/kernel \
  $(_kernel_core)/device/$(PLATFORM)/kernel \
  $(_kernel_core)/device/n0110/kernel \
  $(_kernel_core)/device/$(PLATFORM)/shared \
  $(_kernel_core)/device/$(PLATFORM) \
  $(_kernel_core)/device/n0110/shared \
  $(_kernel_core)/device/n0110 \
  $(_kernel_core)/device/shared \
  $(_kernel_core)/device \
  $(_kernel_core)/include/ion/keyboard \
  $(_kernel_core)/include/ion/keyboard/layout_B3

# The headers of the legacy kernel must take precedence over the modern Ion
# headers for the kernel objects only. This rule is parsed while importing the
# ion module, i.e. before the goal adds the public -I flags, so these paths are
# searched first.
$(call all_targets_named,kernel/kernel%$(EXECUTABLE_EXTENSION)): SFLAGS += $(addprefix -I,$(_kernel_include_dirs))

# Version information embedded in the kernel header. Keep the ABI version of
# the kernel (Epsilon 26.x) independent from the userland APP_VERSION.
KERNEL_SOFTWARE_VERSION ?= 26.1.0
initializer_list = $(shell echo $(1) | sed "s/\(.\)/'\1',/g")0

$(call all_objects_for,$(PATH_ion)/src/device/core/device/kernel/drivers/kernel_header.cpp): SFLAGS += -DPATCH_LEVEL="$(call initializer_list,$(COMMIT_HASH))" -DEPSILON_VERSION="$(call initializer_list,$(KERNEL_SOFTWARE_VERSION))"

_ldflags_ion_kernel := \
  -Wl,-T,$(PATH_ion)/src/device/core/device/n0110/kernel/kernel_A_flash.ld:+A \
  -Wl,-T,$(PATH_ion)/src/device/core/device/n0110/kernel/kernel_B_flash.ld:+B \
  -L$(PATH_ion)/src/device/core/device/n0110/shared \
  -L$(PATH_ion)/src/device/core/device/shared \
  -L$(PATH_ion)/src/device/core/device/n0110/kernel \
  -L$(PATH_ion)/src/device/core/device/kernel \
  -L$(PATH_ion)/src/device/core/device/kernel/flash

_lddeps_ion_kernel := \
  $(PATH_ion)/src/device/core/device/n0110/kernel/kernel_A_flash.ld:+A \
  $(PATH_ion)/src/device/core/device/n0110/kernel/kernel_B_flash.ld:+B \
  $(PATH_ion)/src/device/core/device/n0110/shared/config_flash.ld \
  $(PATH_ion)/src/device/core/device/n0110/shared/config_slot_a.ld \
  $(PATH_ion)/src/device/core/device/n0110/shared/config_slot_b.ld \
  $(PATH_ion)/src/device/core/device/kernel/shared_kernel_flash.ld \
  $(PATH_ion)/src/device/core/device/n0110/kernel/flash/prologue.ld \
  $(PATH_ion)/src/device/core/device/n0110/kernel/flash/canary.ld
