#include <shared-core/drivers/battery.h>
#include <config/clocks.h>
#include <config/keyboard.h>
#include <shared-core/drivers/display.h>
#include <shared-core/drivers/usb_privileged.h>
#include <ion/keyboard.h>
#include <ion/src/shared/keyboard_queue.h>
#include <ion/src/shared/events.h>
#include <ion/src/shared/events_modifier.h>
#include <ion/usb.h>
#include <kernel/drivers/board.h>
#include <kernel/drivers/circuit_breaker.h>
#include <kernel/drivers/events.h>
#include <kernel/drivers/keyboard.h>
#include <kernel/drivers/power.h>
#include <kernel/drivers/timing.h>
#include <algorithm>
#include <assert.h>
#include <ion/keyboard/layout_events.h>
#include <limits.h>

namespace Ion {
namespace Events {

Keyboard::State sPreemptiveState(0);
/* Last non-empty keyboard state seen since the last call to handlePreemption.
 * Any key interrupts the AnyKey checkpoint, and not only the preemptive ones. */
Keyboard::State sAnyKeyState(0);

bool handlePreemption(bool stalling) {
  Ion::Keyboard::State currentPreemptiveState = sPreemptiveState;
  Ion::Keyboard::State currentAnyKeyState = sAnyKeyState;
  sPreemptiveState = Ion::Keyboard::State(0);
  sAnyKeyState = Ion::Keyboard::State(0);

  if (currentPreemptiveState.keyDown(Keyboard::Key::Home)) {
    if (Device::CircuitBreaker::hasCheckpoint(CircuitBreaker::CheckpointType::Home)) {
      Device::CircuitBreaker::loadCheckpoint(CircuitBreaker::CheckpointType::Home);
      return true;
    }
  } else if (currentPreemptiveState.keyDown(Keyboard::Key::OnOff)) {
    Device::Power::suspend(true);
    if (stalling && Device::CircuitBreaker::hasCheckpoint(CircuitBreaker::CheckpointType::Home)) {
      /* If we were stalling (in the middle of processing an event), we load
       * the Home checkpoint to avoid resuming the execution in the middle of
       * redrawing the display for instance. */
      Device::CircuitBreaker::loadCheckpoint(CircuitBreaker::CheckpointType::Home);
      return true;
    }
    // The OnOff key only suspends the device, it does not interrupt anything else
    return false;
  } else if (currentPreemptiveState.keyDown(Keyboard::Key::Back)) {
    if (stalling && Device::CircuitBreaker::hasCheckpoint(CircuitBreaker::CheckpointType::Back)) {
      Device::CircuitBreaker::loadCheckpoint(CircuitBreaker::CheckpointType::Back);
      return true;
    }
  } else {
    assert(currentPreemptiveState == Ion::Keyboard::State(0));
  }

  /* No checkpoint of higher priority was loaded: if the device is stalling,
   * any key interrupts the AnyKey checkpoint. */
  if (stalling && currentAnyKeyState != Ion::Keyboard::State(0) && Device::CircuitBreaker::hasCheckpoint(CircuitBreaker::CheckpointType::AnyKey)) {
    Device::CircuitBreaker::loadCheckpoint(CircuitBreaker::CheckpointType::AnyKey);
    return true;
  }
  return false;
}

bool sLastUSBPlugged = false;
bool sLastUSBEnumerated = false;
bool sLastBatteryCharging = false;

/* NB: Currently, platform events are polled. They could be instead linked
 * to EXTI interruptions and their event could be pushed on the
 * Keyboard::Queue. However, the pins associated with platform events are
 * the following:
 * +----------------------+------------+-------+-------+
 * |   PlatformEvent      |   Pin name | N0100 | N0110 |
 * +----------------------+------------+-------+-------+
 * | Battery::isCharging  | CharingPin |   A0  |   E3  |
 * |  USB::isPlugged      | VBus       |   A9  |   A9  |
 * +----------------------+------------+-------+-------+
 *
 * The EXTI lines 0 and 3 are already used by the keyboard interruptions.
 * We could linked an interruption to USB::isPlugged and to
 * USB::isEnumerated (through EXTI 18 - USB On-The-Go FS Wakeup) but we
 * could not get an interruption on the end of charge. For more consistency,
 * the three platform events are retrieved through polling.
 */
Ion::Events::Event getPlatformEvent() {
  // First, check if the USB device has been connected to an USB host
  bool usbEnumerated = Ion::USB::isEnumerated();
  if (usbEnumerated != sLastUSBEnumerated) {
    sLastUSBEnumerated = usbEnumerated;
    if (usbEnumerated) {
      sLastUSBPlugged = Ion::USB::isPlugged();
      sLastBatteryCharging = Device::Battery::isCharging();
      return Ion::Events::USBEnumeration;
    }
  }

  // Second, check if the USB plugged status has changed
  bool usbPlugged = Ion::USB::isPlugged();
  if (usbPlugged != sLastUSBPlugged) {
    sLastUSBPlugged = usbPlugged;
    sLastBatteryCharging = Device::Battery::isCharging();
    return Ion::Events::USBPlug;
  }

  // Third, check if the battery changed charging state
  bool batteryCharging = Device::Battery::isCharging();
  if (batteryCharging != sLastBatteryCharging) {
    sLastBatteryCharging = batteryCharging;
    return Ion::Events::BatteryCharging;
  }
  return Ion::Events::None;
}

void didPressNewKey() {}

bool waitForInterruptingEvent(int maximumDelay, int * timeout) {
  int startTime = Timing::millis();
  int elapsedTime = 0;
  bool eventOccurred = false;
  Device::Board::setClockLowFrequency();
  while (elapsedTime < maximumDelay) {
    // Stop until either systick or a keyboard/platform interruption happens
    /* TODO: - optimization - we could maybe shutdown systick interrution and
     * set a longer interrupt timer which would udpate systick millis and
     * optimize the interval of time the execution is stopped. */
    asm("wfi");
    elapsedTime = static_cast<int>(Ion::Timing::millis() - startTime);
    if (!Ion::Keyboard::Queue::sharedQueue()->isEmpty()) {
      eventOccurred = true;
      break;
    }
  }
  Device::Board::setClockStandardFrequency();
  *timeout = std::max(0, *timeout - elapsedTime);
  return eventOccurred;
}

void resetPreemptiveKeyboardState() {
  sPreemptiveState = Ion::Keyboard::State(0);
  sAnyKeyState = Ion::Keyboard::State(0);
}

void setPreemptiveKeyboardState(Keyboard::State state) {
  if (state.keyDown(Ion::Keyboard::Key::Home) || state.keyDown(Ion::Keyboard::Key::Back) || state.keyDown(Ion::Keyboard::Key::OnOff)) {
    sPreemptiveState = state;
  }
  if (state != Ion::Keyboard::State(0)) {
    sAnyKeyState = state;
  }
}

void openURL(const char* url) {}

const char* Event::text() const { return defaultText(); }

}
}

namespace Ion {
namespace Device {
namespace Events {

using namespace Regs;

size_t copyTextSecure(uint8_t eventId, char * buffer, size_t bufferSize) {
  return Ion::Events::sharedCopyText(eventId, buffer, bufferSize);
}

bool isDefinedSecure(uint8_t eventId) {
  return Ion::Events::sharedIsDefined(eventId);
}

/* We want to prescale the timer to be able to set the auto-reload in
 * milliseconds. However, since the prescaler range is 2^16-1, we use a factor
 * not to overflow PSC. */
static constexpr int k_prescalerFactor = 4;
static constexpr int k_stallingDelay = 500*k_prescalerFactor; // TODO: calibrate
static constexpr int k_spinningDelay = 100*k_prescalerFactor; // TODO: calibrate

static constexpr int tim2interruptionISRIndex = 28;

void initInterruptions() {
  // Flush pending interruptions
  while (NVIC.NVIC_ICPR()->getBit(tim2interruptionISRIndex)) { // Read to force writing
    NVIC.NVIC_ICPR()->setBit(tim2interruptionISRIndex, true);
  }

  /* Configure the priority: the event stalling interruption should not
   * interrupt SVCalls (send data to display...) */
  NVIC.NVIC_IPR()->setPriority(tim2interruptionISRIndex, NVIC::NVIC_IPR::InterruptionPriority::MediumLow);
  // Enable interruptions
  NVIC.NVIC_ISER()->setBit(tim2interruptionISRIndex, true);

  // Init timer
  TIM2.init(Clocks::Config::APB1TimerFrequency*1000/k_prescalerFactor-1, k_stallingDelay);
}

void shutdownInterruptions() {
  // Shutdown timer
  TIM2.shutdown();

  // Disable interruptions
  NVIC.NVIC_ICER()->setBit(tim2interruptionISRIndex, true);
}

void init() {
  static bool sSharedStateIsInitialized = false;
  if (!sSharedStateIsInitialized) {
    Ion::Events::SharedModifierState.init();
    Ion::Events::SharedState.init();
    sSharedStateIsInitialized = true;
  } else {
    Ion::Events::resetKeyboardState();
  }
  initInterruptions();
}

void shutdown() {
  shutdownInterruptions();
}

Ion::Events::Event getEvent(int * timeout) {
  Ion::Events::Event e = Ion::Events::sharedGetEvent(timeout);
  resetStallingTimer();
  return e;
}

/* The spinner sprites are stored as 8-bit coverage masks (0 = background,
 * 255 = foreground) instead of final colors, so that the spinner can follow the
 * theme of the userland. They were derived once from the original sprites
 * (white strokes antialiased on 0xFFB734): alpha is how far a pixel sits between
 * that yellow and white, estimated on the G and B channels (R is 0xFF at both
 * ends). */
static const uint8_t s_spinnerFullAlpha[k_spinnerHalfHeight][k_spinnerHalfWidth] = {
  {  32,  58, 105, 190, 184,  77,   5,   0 },
  {  37, 167, 217, 206, 205, 205, 126,   0 },
  { 134, 226, 189,  96, 114, 216, 227, 100 },
  { 239, 171,  36,   0,   7, 106, 219, 248 },
};

static const uint8_t s_spinnerFirstStepAlpha[k_spinnerHalfHeight][k_spinnerHalfWidth] = {
  {   0,   0, 122, 170, 121,  32,   1,   2 },
  {   0,   4, 249, 254, 253, 239,  51,   0 },
  {   1,   0, 121,  49,  88, 235, 236,  85 },
  {   0,   4,   0,   1,   1,  49, 254, 253 },
};

static const uint8_t s_spinnerSecondStepAlpha[k_spinnerHalfHeight][k_spinnerHalfWidth] = {
  {   0,  19,   0,   1, 121,  32,   0,   0 },
  {  16, 235,   1,   0, 255, 239,  52,   1 },
  { 151, 252,   0,   1,  86, 239, 237,  89 },
  { 218, 153,   0,   3,   0,  47, 254, 250 },
};

static const uint8_t s_spinnerThirdStepAlpha[k_spinnerHalfHeight][k_spinnerHalfWidth] = {
  {   1,  17, 121, 169,   0,   2,   2,   0 },
  {  18, 237, 253, 253,   0,   0,  57,   0 },
  { 155, 255, 122,  52,   0,   3, 236,  85 },
  { 221, 154,   0,   0,   1,   0, 254, 253 },
};

static const uint8_t s_spinnerFourthStepAlpha[k_spinnerHalfHeight][k_spinnerHalfWidth] = {
  {   0,  17, 121, 168, 120,  35,   2,   1 },
  {  19, 237, 254, 254, 255, 236,   1,   3 },
  { 153, 253, 116,  50,  85, 238,   1,   0 },
  { 223, 154,   3,   1,   0,  46,   3,   1 },
};

enum class SpinnerStatus : uint8_t {
  Spinning,
  Hidden,
  Disabled
};

static SpinnerStatus s_spinnerStatus = SpinnerStatus::Disabled;
static constexpr int k_numberOfSpinnerPositions = 16;
static int s_spinnerPosition = 0;
static KDColor s_hiddenBuffer[2*k_spinnerHalfHeight][2*k_spinnerHalfWidth];
/* Default colors are the ones the spinner always had (light theme): a userland
 * that never calls setSpinnerColors gets the exact same spinner as before. */
static KDColor s_spinnerBackground = KDColor::RGB24(0xFFB734);
static KDColor s_spinnerForeground = KDWhite;

void setSpinner(bool activate) {
  s_spinnerStatus = activate ? SpinnerStatus::Hidden : SpinnerStatus::Disabled;
}

void setSpinnerColors(uint32_t packedColors) {
  /* packedColors = background << 16 | foreground, both RGB565. Packed in one
   * register so that the SVC keeps the void(uint32_t) signature. TIM2 cannot
   * preempt an SVCall (see initInterruptions), so spin() never sees a torn
   * update. */
  s_spinnerBackground = KDColor::RGB16(packedColors >> 16);
  s_spinnerForeground = KDColor::RGB16(packedColors & 0xFFFF);
}

void spin() {
  // Update spinner state
  if (s_spinnerStatus != SpinnerStatus::Spinning) {
    TIM2.ARR()->set(k_spinningDelay);
    s_spinnerStatus = SpinnerStatus::Spinning;
    Ion::Device::Display::pullRect(KDRect(k_spinnerX, k_spinnerY, 2 * k_spinnerHalfWidth, 2 * k_spinnerHalfHeight), reinterpret_cast<KDColor *>(s_hiddenBuffer));
  }
  s_spinnerPosition = (s_spinnerPosition + 1) % k_numberOfSpinnerPositions;

  static constexpr int k_numberOfQuadrants = 4;
  /* Each quadrant displays the four steps alternatively. Quadrant are indexed Left to right top to bottom*/
  KDColor buffer[k_spinnerHalfHeight][k_spinnerHalfWidth];
  const uint8_t * steps[k_numberOfQuadrants] = {&s_spinnerFirstStepAlpha[0][0], &s_spinnerSecondStepAlpha[0][0], &s_spinnerThirdStepAlpha[0][0], &s_spinnerFourthStepAlpha[0][0]};
  int movingQuandrantIndex = s_spinnerPosition/4;
  for (int q = 0; q < k_numberOfQuadrants; q++) {
    KDRect rect(k_spinnerX + (q == 1 || q == 2)*k_spinnerHalfWidth,
                k_spinnerY + (q == 1 || q == 3)*k_spinnerHalfHeight,
                k_spinnerHalfWidth,
                k_spinnerHalfHeight);
    const uint8_t * alphas;
    if (q == movingQuandrantIndex) {
      // Select the right step to display (the order is reversed for odd quadrant)
      int stepIndex = s_spinnerPosition % 4;
      alphas = steps[q % 2 ? 3 - stepIndex : stepIndex];
    } else {
      alphas = &s_spinnerFullAlpha[0][0];
    }
    // Flip the image (axial or central symmetry depending on quadrant)
    for (int i = 0; i < k_spinnerHalfHeight; i++) {
      for (int j = 0; j < k_spinnerHalfWidth; j++) {
        int newJ = q == 0 || q == 3 ? j : k_spinnerHalfWidth - 1 - j;
        int newI = q == 0 || q == 2 ? i : k_spinnerHalfHeight - 1 - i;
        buffer[i][j] = KDColor::Blend(s_spinnerForeground, s_spinnerBackground, alphas[newI * k_spinnerHalfWidth + newJ]);
      }
    }
    Ion::Device::Display::pushRect(rect, reinterpret_cast<KDColor *>(buffer));
  }
}

void hideSpinner() {
  TIM2.ARR()->set(k_stallingDelay);
  Ion::Device::Display::pushRect(KDRect(k_spinnerX, k_spinnerY, 2 * k_spinnerHalfWidth, 2 * k_spinnerHalfHeight), reinterpret_cast<KDColor *>(s_hiddenBuffer));
  s_spinnerStatus = SpinnerStatus::Hidden;
}

void pauseStallingTimer() {
  TIM2.stop();
}

void resetStallingTimer() {
  TIM2.launch();
  if (s_spinnerStatus == SpinnerStatus::Spinning) {
    /* Hide the spinner and reset the delay if the spinner was previously
     * displayed. */
    hideSpinner();
  }
}

void stall() {
  // Clear update interrupt flag
  TIM2.SR()->setUIF(false);

  /* Flush keyboard state to push preemptive state only, to avoid delayed
   * reaction. HandlePreemption will flush it again if necessary. */
  Ion::Keyboard::Queue::sharedQueue()->flush();
  /* The state of the key that will interrupt the AnyKey checkpoint is kept in
   * the queue: the key will be handled once the execution has jumped back. */
  Ion::Keyboard::State pendingState = Ion::Events::sPreemptiveState;
  if (pendingState == Ion::Keyboard::State(0) && Device::CircuitBreaker::hasCheckpoint(Ion::CircuitBreaker::CheckpointType::AnyKey)) {
    pendingState = Ion::Events::sAnyKeyState;
  }
  Ion::Keyboard::Queue::sharedQueue()->push(pendingState);

  if (Ion::Events::handlePreemption(true)) {
    return;
  }

  if (s_spinnerStatus != SpinnerStatus::Disabled) {
    spin();
    // TODO: stalling when no User/System checkpoint is set could lead to checkout the home
    // TODO: should we shutdown any interruption here to be sure to complete our drawing
    // TODO: draw a hourglass or spinning circle?
  }
}

}
}
}
