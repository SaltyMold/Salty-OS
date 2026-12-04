MODEL ?= n0110
ifeq ($(filter n0110 n0115,$(MODEL)),)
$(error Unsupported calculator "$(MODEL)": use PLATFORM=n0110 or PLATFORM=n0115)
endif

# The n0115 shares its sources, linker scripts and build rules with the n0110.
# Only the few files that differ live in ion/src/device/n0115, they take
# precedence over the n0110 ones (see ion/src/device/Makefile).
# MODEL_FAMILY is used wherever a source directory is designated, MODEL is used
# to name the output directory and the build flags.
MODEL_FAMILY = n0110
USE_LIBA = 1
EXE = elf

EPSILON_TELEMETRY ?= 0

# We want to do the following transformations:
# bootloader[./_][dfu/elf/bin/run] --> bootloader
# kernel.[A/B][./_][dfu/elf/bin/run] --> kernel
# userland.[A/B][./_][dfu/elf/bin/run]  --> userland
FIRMWARE_COMPONENT ?= $(firstword $(subst ., ,$(subst _, ,$(MAKECMDGOALS))))

BUILD_DIR := $(BUILD_DIR)/$(MODEL)/$(FIRMWARE_COMPONENT)

SFLAGS += -DMODEL_$(shell echo $(MODEL) | tr a-z A-Z)

$(BUILD_DIR)/python/port/port.o: CXXFLAGS += -DMP_PORT_USE_STACK_SYMBOLS=1

include build/platform.device.$(MODEL).mak
