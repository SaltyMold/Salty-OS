# Kernel sources, ported from the Epsilon 18 kernel (Salty-OS version-18
# branch) into the modern shared/ion tree.
#
# The source layout follows the modern device/core/device/{kernel,shared-core,
# include} organisation. The kernel still carries its own Epsilon 18 public
# headers and shared Ion sources for now (see the include directories below);
# they are removed in a later step of the refactor.

_kernel_core := $(PATH_ion)/src/device/core

ifeq ($(PLATFORM),n0120)
# Fail early rather than producing a kernel for the wrong MCU.
$(call all_targets_named,kernel/kernel%$(EXECUTABLE_EXTENSION)):
	@echo "Error: the Salty kernel (Epsilon 18) only supports n0110 and n0115." >&2
	@echo "n0120 uses an STM32H7 and still requires an official Epsilon 26 kernel." >&2
	@exit 1
endif

_sources_ion_kernel := \
$(addprefix device/core/device/kernel/, \
  boot/isr.c \
  boot/rt0.cpp \
  boot/rt0_stm32f.cpp \
  drivers/assert.cpp \
  drivers/authentication.cpp \
  drivers/battery.cpp \
  drivers/board.cpp \
  drivers/board_stm32f.cpp \
  drivers/circuit_breaker.cpp \
  drivers/compilation_flags.cpp \
  drivers/cortex_control.S \
  drivers/display.cpp \
  drivers/events.cpp \
  drivers/exam_mode.cpp \
  drivers/exam_mode_stm32f.cpp \
  drivers/external_flash.cpp \
  drivers/fcc_id.cpp \
  drivers/flash_privileged.cpp \
  drivers/kernel_header.cpp \
  drivers/keyboard.cpp \
  drivers/led.cpp \
  drivers/led_stm32f.cpp \
  drivers/power.cpp \
  drivers/power_stm32f.cpp \
  drivers/salty_kernel_header.cpp \
  drivers/svcall_handler.cpp \
  drivers/svcall_handler_as.S \
  drivers/swd.cpp \
  drivers/timing.cpp \
  drivers/usb.cpp \
  drivers/wakeup.cpp \
  main.cpp \
) \
$(addprefix device/core/device/shared-core/boot/, \
  rt0.cpp \
  ssp.c \
) \
$(addprefix device/core/device/shared-core/drivers/, \
  backlight.cpp \
  backlight_advanced.cpp \
  base64.cpp \
  battery.cpp \
  battery_charge.cpp \
  board_frequency.cpp \
  board_privileged.cpp \
  board_privileged_stm32f.cpp \
  board_unprivileged.cpp \
  board_unprivileged_stm32f.cpp \
  cache.cpp \
  crc32.cpp \
  display.cpp \
  flash_privileged.cpp \
  flash_unprivileged.cpp \
  internal_flash.cpp \
  internal_flash_otp.cpp \
  keyboard.cpp \
  led.cpp \
  power.cpp \
  power_configuration.cpp \
  random.cpp \
  reset.cpp \
  serial_number.cpp \
  timing.cpp \
  trampoline.cpp \
  usb.cpp \
  usb_gpio_stm32f.cpp \
  usb_privileged.cpp \
  usb_unprivileged.cpp \
  wakeup.cpp \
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
  $(_kernel_core)/device/kernel/include/$(PLATFORM) \
  $(_kernel_core)/device/kernel/include/n0110 \
  $(_kernel_core)/device/kernel \
  $(_kernel_core)/device/shared-core \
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

$(call all_objects_for,$(_kernel_core)/device/kernel/drivers/kernel_header.cpp): SFLAGS += -DPATCH_LEVEL="$(call initializer_list,$(COMMIT_HASH))" -DEPSILON_VERSION="$(call initializer_list,$(KERNEL_SOFTWARE_VERSION))"

_ldflags_ion_kernel := \
  -Wl,-T,$(_kernel_core)/device/kernel/flash/kernel_A.ld:+A \
  -Wl,-T,$(_kernel_core)/device/kernel/flash/kernel_B.ld:+B \
  -L$(_kernel_core)/device/shared-core/flash \
  -L$(_kernel_core)/device/kernel/flash

_lddeps_ion_kernel := \
  $(_kernel_core)/device/kernel/flash/kernel_A.ld:+A \
  $(_kernel_core)/device/kernel/flash/kernel_B.ld:+B \
  $(_kernel_core)/device/kernel/flash/shared_kernel_flash.ld \
  $(_kernel_core)/device/kernel/flash/prologue.ld \
  $(_kernel_core)/device/kernel/flash/canary.ld \
  $(_kernel_core)/device/shared-core/flash/config_flash.ld \
  $(_kernel_core)/device/shared-core/flash/config_slot_a.ld \
  $(_kernel_core)/device/shared-core/flash/config_slot_b.ld \
  $(_kernel_core)/device/shared-core/flash/shared_config_flash.ld
