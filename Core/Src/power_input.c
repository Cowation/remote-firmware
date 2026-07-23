#include "power_input.h"

#include <stddef.h>
#include <string.h>

#include "platform_integration.h"

#define POWER_BUTTON_DEBOUNCE_MS 25u
#define POWER_BUTTON_HOLD_MS 600u
#define POWER_BUTTON_REPEAT_MS 150u
#define POWER_BUTTON_EVENT_CAPACITY 24u
#define POWER_BATTERY_MIN_VALID_MV 2500u
#define POWER_BATTERY_MAX_VALID_MV 5000u
#define POWER_BATTERY_LOW_PERCENT 15u

typedef struct {
  bool raw_pressed;
  bool stable_pressed;
  bool held_reported;
  uint32_t raw_changed_ms;
  uint32_t pressed_ms;
  uint32_t next_repeat_ms;
} Power_ButtonState;

static Power_ButtonState button_states[POWER_BUTTON_COUNT];
static Power_ButtonEvent event_queue[POWER_BUTTON_EVENT_CAPACITY];
static uint8_t event_head;
static uint8_t event_tail;
static uint32_t injected_pressed_mask;
static volatile uint32_t wake_button_mask;
static volatile Power_WakeReason wake_reason;
static volatile bool sleep_armed;

static uint16_t PowerInput_ReadBigEndianU16(const uint8_t* data) {
  return ((uint16_t)data[0] << 8) | data[1];
}

static bool PowerInput_GetButtonPin(Power_Button button,
                                    Platform_PinId* pin_id) {
  if (pin_id == NULL) {
    return false;
  }

  switch (button) {
    case POWER_BUTTON_UP:
      *pin_id = PLATFORM_PIN_BUTTON_UP;
      return true;
    case POWER_BUTTON_DOWN:
      *pin_id = PLATFORM_PIN_BUTTON_DOWN;
      return true;
    case POWER_BUTTON_LEFT:
      *pin_id = PLATFORM_PIN_BUTTON_LEFT;
      return true;
    case POWER_BUTTON_RIGHT:
      *pin_id = PLATFORM_PIN_BUTTON_RIGHT;
      return true;
    case POWER_BUTTON_SELECT:
      *pin_id = PLATFORM_PIN_BUTTON_SELECT;
      return true;
    case POWER_BUTTON_BACK:
      *pin_id = PLATFORM_PIN_BUTTON_BACK;
      return true;
    case POWER_BUTTON_POWER:
    case POWER_BUTTON_COUNT:
    default:
      return false;
  }
}

static bool PowerInput_QueueEvent(Power_Button button,
                                  Power_ButtonEventType type,
                                  uint32_t time_ms) {
  uint8_t next = (uint8_t)(event_head + 1u);

  if (next >= POWER_BUTTON_EVENT_CAPACITY) {
    next = 0u;
  }
  if (next == event_tail) {
    return false;
  }

  event_queue[event_head] =
      (Power_ButtonEvent){.button = button, .type = type, .time_ms = time_ms};
  event_head = next;
  return true;
}

HAL_StatusTypeDef PowerInput_Init(void) {
  uint32_t now_ms = Platform_Millis();
  Power_Button button;

  memset(button_states, 0, sizeof(button_states));
  event_head = 0u;
  event_tail = 0u;
  injected_pressed_mask = 0u;
  wake_button_mask = 0u;
  wake_reason = POWER_WAKE_RESET;
  sleep_armed = false;

  for (button = POWER_BUTTON_UP; button < POWER_BUTTON_COUNT; ++button) {
    Platform_PinId pin_id;
    bool pressed = PowerInput_GetButtonPin(button, &pin_id) &&
                   Platform_GpioRead(pin_id) == GPIO_PIN_SET;

    button_states[button].raw_pressed = pressed;
    button_states[button].stable_pressed = pressed;
    button_states[button].raw_changed_ms = now_ms;
    button_states[button].pressed_ms = now_ms;
    button_states[button].next_repeat_ms =
        now_ms + POWER_BUTTON_HOLD_MS + POWER_BUTTON_REPEAT_MS;
  }

  return HAL_OK;
}

Power_Status PowerInput_ReadBattery(Power_Battery* battery) {
  uint8_t vcell_register[2];
  uint8_t soc_register[2];
  uint16_t raw_vcell;
  uint16_t raw_soc;
  uint32_t voltage_mv;
  uint32_t percent;

  if (battery == NULL) {
    return POWER_BAD_ARGUMENT;
  }
  if (Platform_I2cRead(POWER_MAX17048_ADDR, POWER_MAX17048_REG_VCELL,
                       vcell_register, sizeof(vcell_register)) != HAL_OK ||
      Platform_I2cRead(POWER_MAX17048_ADDR, POWER_MAX17048_REG_SOC,
                       soc_register, sizeof(soc_register)) != HAL_OK) {
    return POWER_I2C_ERROR;
  }

  raw_vcell = PowerInput_ReadBigEndianU16(vcell_register);
  raw_soc = PowerInput_ReadBigEndianU16(soc_register);
  voltage_mv = ((uint32_t)raw_vcell * 5u + 32u) / 64u;
  percent = ((uint32_t)raw_soc + 128u) / 256u;

  if (voltage_mv < POWER_BATTERY_MIN_VALID_MV ||
      voltage_mv > POWER_BATTERY_MAX_VALID_MV || percent > 100u) {
    return POWER_BAD_READING;
  }

  battery->voltage_mv = (uint16_t)voltage_mv;
  battery->percent = (uint8_t)percent;
  battery->alert = false;
  return POWER_OK;
}

Power_Status PowerInput_ReadState(Power_State* state) {
  Power_Status status;

  if (state == NULL) {
    return POWER_BAD_ARGUMENT;
  }

  memset(state, 0, sizeof(*state));
  state->charger = POWER_CHARGER_UNKNOWN;
  state->regulator_mode = POWER_REGULATOR_POWER_SAVE;
  status = PowerInput_ReadBattery(&state->battery);
  if (status == POWER_OK) {
    state->low_battery = state->battery.percent <= POWER_BATTERY_LOW_PERCENT;
  }
  return status;
}

Power_Status PowerInput_BatteryQuickStart(void) {
  static const uint8_t quick_start[2] = {0x40u, 0x00u};

  return Platform_I2cWrite(POWER_MAX17048_ADDR, POWER_MAX17048_REG_MODE,
                           quick_start, sizeof(quick_start)) == HAL_OK
             ? POWER_OK
             : POWER_I2C_ERROR;
}

Power_Status PowerInput_SetBatteryHibernate(bool enabled) {
  uint8_t hibernate[2];
  uint16_t value = enabled ? 0x8030u : 0x0000u;

  hibernate[0] = (uint8_t)(value >> 8);
  hibernate[1] = (uint8_t)value;
  return Platform_I2cWrite(POWER_MAX17048_ADDR, POWER_MAX17048_REG_HIBRT,
                           hibernate, sizeof(hibernate)) == HAL_OK
             ? POWER_OK
             : POWER_I2C_ERROR;
}

Power_Status PowerInput_ReadCharger(Power_ChargerState* state) {
  if (state == NULL) {
    return POWER_BAD_ARGUMENT;
  }
  *state = POWER_CHARGER_UNKNOWN;
  return POWER_NOT_AVAILABLE;
}

Power_Status PowerInput_SetChargingEnabled(bool enabled) {
  Platform_Pin pin;

  if (!Platform_GetPin(PLATFORM_PIN_BQ25185_CE, &pin)) {
    return POWER_NOT_AVAILABLE;
  }
  Platform_GpioWrite(PLATFORM_PIN_BQ25185_CE,
                     enabled ? GPIO_PIN_RESET : GPIO_PIN_SET);
  return POWER_OK;
}

Power_Status PowerInput_SetRegulatorEnabled(bool enabled) {
  Platform_Pin pin;

  if (!Platform_GetPin(PLATFORM_PIN_TPS631000_EN, &pin)) {
    return POWER_NOT_AVAILABLE;
  }
  Platform_GpioWrite(PLATFORM_PIN_TPS631000_EN,
                     enabled ? GPIO_PIN_SET : GPIO_PIN_RESET);
  return POWER_OK;
}

Power_Status PowerInput_SetRegulatorMode(Power_RegulatorMode mode) {
  Platform_Pin pin;

  if (mode > POWER_REGULATOR_FORCED_PWM) {
    return POWER_BAD_ARGUMENT;
  }
  if (!Platform_GetPin(PLATFORM_PIN_TPS631000_MODE, &pin)) {
    return POWER_NOT_AVAILABLE;
  }
  Platform_GpioWrite(
      PLATFORM_PIN_TPS631000_MODE,
      mode == POWER_REGULATOR_FORCED_PWM ? GPIO_PIN_SET : GPIO_PIN_RESET);
  return POWER_OK;
}

void PowerInput_ScanButtons(uint32_t now_ms) {
  Power_Button button;

  for (button = POWER_BUTTON_UP; button < POWER_BUTTON_COUNT; ++button) {
    Platform_PinId pin_id;
    Power_ButtonState* state = &button_states[button];
    bool raw_pressed = PowerInput_GetButtonPin(button, &pin_id) &&
                       Platform_GpioRead(pin_id) == GPIO_PIN_SET;

    if (raw_pressed != state->raw_pressed) {
      state->raw_pressed = raw_pressed;
      state->raw_changed_ms = now_ms;
    }

    if (state->stable_pressed != state->raw_pressed &&
        now_ms - state->raw_changed_ms >= POWER_BUTTON_DEBOUNCE_MS) {
      state->stable_pressed = state->raw_pressed;
      if (state->stable_pressed) {
        state->held_reported = false;
        state->pressed_ms = now_ms;
        state->next_repeat_ms =
            now_ms + POWER_BUTTON_HOLD_MS + POWER_BUTTON_REPEAT_MS;
        (void)PowerInput_QueueEvent(button, POWER_BUTTON_PRESSED, now_ms);
      } else {
        (void)PowerInput_QueueEvent(button, POWER_BUTTON_RELEASED, now_ms);
      }
    }

    if (!state->stable_pressed) {
      continue;
    }
    if (!state->held_reported &&
        now_ms - state->pressed_ms >= POWER_BUTTON_HOLD_MS) {
      state->held_reported = true;
      (void)PowerInput_QueueEvent(button, POWER_BUTTON_HELD, now_ms);
    }
    if (state->held_reported &&
        (int32_t)(now_ms - state->next_repeat_ms) >= 0) {
      state->next_repeat_ms += POWER_BUTTON_REPEAT_MS;
      (void)PowerInput_QueueEvent(button, POWER_BUTTON_REPEATED, now_ms);
    }
  }
}

bool PowerInput_GetButtonEvent(Power_ButtonEvent* event) {
  if (event == NULL || event_tail == event_head) {
    return false;
  }

  *event = event_queue[event_tail];
  ++event_tail;
  if (event_tail >= POWER_BUTTON_EVENT_CAPACITY) {
    event_tail = 0u;
  }
  return true;
}

bool PowerInput_IsButtonPressed(Power_Button button) {
  if (button >= POWER_BUTTON_COUNT) {
    return false;
  }
  return button_states[button].stable_pressed ||
         (injected_pressed_mask & POWER_BUTTON_MASK(button)) != 0u;
}

uint32_t PowerInput_GetPhysicalPressedMask(void) {
  uint32_t mask = 0u;
  Power_Button button;

  for (button = POWER_BUTTON_UP; button <= POWER_BUTTON_BACK; ++button) {
    if (button_states[button].stable_pressed) {
      mask |= POWER_BUTTON_MASK(button);
    }
  }
  return mask;
}

uint32_t PowerInput_GetInjectedPressedMask(void) {
  return injected_pressed_mask;
}

bool PowerInput_InjectButtonEvent(Power_Button button,
                                  Power_ButtonEventType type,
                                  uint32_t time_ms) {
  if (button >= POWER_BUTTON_COUNT || type > POWER_BUTTON_REPEATED) {
    return false;
  }

  if (type == POWER_BUTTON_PRESSED) {
    injected_pressed_mask |= POWER_BUTTON_MASK(button);
  } else if (type == POWER_BUTTON_RELEASED) {
    injected_pressed_mask &= ~POWER_BUTTON_MASK(button);
  }
  return PowerInput_QueueEvent(button, type, time_ms);
}

bool PowerInput_CanSleep(void) {
  Power_Button button;

  if (event_head != event_tail || injected_pressed_mask != 0u ||
      (sleep_armed && wake_button_mask != 0u)) {
    return false;
  }
  for (button = POWER_BUTTON_UP; button <= POWER_BUTTON_BACK; ++button) {
    Platform_PinId pin_id;

    if (PowerInput_GetButtonPin(button, &pin_id) &&
        Platform_GpioRead(pin_id) == GPIO_PIN_SET) {
      return false;
    }
  }
  return true;
}

HAL_StatusTypeDef PowerInput_PrepareSleep(void) {
  if (!PowerInput_CanSleep()) {
    return HAL_BUSY;
  }
  wake_button_mask = 0u;
  wake_reason = POWER_WAKE_UNKNOWN;
  sleep_armed = true;
  return HAL_OK;
}

void PowerInput_HandleWake(void) {
  sleep_armed = false;
  wake_reason = wake_button_mask != 0u ? POWER_WAKE_BUTTON : POWER_WAKE_UNKNOWN;
}

Power_WakeReason PowerInput_GetWakeReason(void) { return wake_reason; }

uint32_t PowerInput_GetWakeButtonMask(void) { return wake_button_mask; }

void HAL_GPIO_EXTI_Callback(uint16_t gpio_pin) {
  uint32_t button_mask = 0u;

  if (!sleep_armed) {
    return;
  }
  switch (gpio_pin) {
    case GPIO_PIN_0:
      button_mask = POWER_BUTTON_MASK(POWER_BUTTON_UP);
      break;
    case GPIO_PIN_2:
      button_mask = POWER_BUTTON_MASK(POWER_BUTTON_SELECT);
      break;
    case GPIO_PIN_3:
      button_mask = POWER_BUTTON_MASK(POWER_BUTTON_BACK);
      break;
    case GPIO_PIN_4:
      button_mask = POWER_BUTTON_MASK(POWER_BUTTON_LEFT);
      break;
    case GPIO_PIN_6:
      button_mask = POWER_BUTTON_MASK(POWER_BUTTON_RIGHT);
      break;
    case GPIO_PIN_9:
      button_mask = POWER_BUTTON_MASK(POWER_BUTTON_DOWN);
      break;
    default:
      break;
  }
  if (button_mask != 0u) {
    wake_button_mask |= button_mask;
    wake_reason = POWER_WAKE_BUTTON;
  }
}
