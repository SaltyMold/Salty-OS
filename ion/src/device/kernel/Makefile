ion_device_kernel_src = $(addprefix ion/src/device/kernel/, \
  boot/isr.c \
  boot/rt0.cpp \
  drivers/authentication.cpp \
  drivers/battery.cpp \
  drivers/board.cpp \
  drivers/circuit_breaker.cpp \
  drivers/compilation_flags.cpp \
  drivers/salty_kernel_header.cpp \
  drivers/display.cpp \
  drivers/events.cpp \
  drivers/exam_mode.cpp \
  drivers/kernel_header.cpp \
  drivers/keyboard.cpp \
  drivers/led.cpp \
  drivers/wakeup.cpp \
  drivers/power.cpp \
  drivers/svcall_handler.cpp \
  drivers/svcall_handler_as.s \
  drivers/swd.cpp \
  drivers/timing.cpp \
  drivers/usb.cpp \
  drivers/wakeup.cpp \
  main.cpp \
)

ifneq ($(MODEL),$(MODEL_FAMILY))
ION_DEVICE_SFLAGS = -Iion/src/device/$(MODEL)/kernel
endif
ION_DEVICE_SFLAGS += -Iion/src/device/$(MODEL_FAMILY)/kernel -Iion/src/device/kernel
