# You can override those settings on the command line

# PLATFORM selects the calculator model: n0110 (default) or n0115.
#   make PLATFORM=n0110 kernel.A.bin
#   make PLATFORM=n0115 kernel.A.bin
# Internally both are "device" platforms, the calculator is stored in MODEL.
# "PLATFORM=device MODEL=n0110" (the former way of choosing) still works.
PLATFORM ?= n0110
ifneq ($(filter n0110 n0115,$(PLATFORM)),)
override MODEL := $(PLATFORM)
override PLATFORM := device
endif
ifneq ($(PLATFORM),device)
$(error Unsupported PLATFORM "$(PLATFORM)": use PLATFORM=n0110 or PLATFORM=n0115)
endif
DEBUG ?= 0
DEVELOPMENT ?= 0

# Custom kernel: the version is the ABI level implemented (SVC table of Epsilon 26.x)
EPSILON_VERSION ?= 26.1.0
EXTERNAL_APPS_API_LEVEL ?= 0
EPSILON_APPS ?= calculation graph code statistics probability solver sequence regression settings
ifeq ($(MODEL),n0100)
EPSILON_I18N ?= en fr
else
EPSILON_I18N ?= en fr nl pt it de es
endif
EPSILON_COUNTRIES ?= WW CA DE ES FR GB IT NL PT US
EPSILON_GETOPT ?= 0
ESCHER_LOG_EVENTS_BINARY ?= 0
ESCHER_LOG_EVENTS_NAME ?= $(DEBUG)
I18N_COMPRESS ?= 0
