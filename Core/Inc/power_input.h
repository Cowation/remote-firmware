/**
 * @file power_input.h
 * @brief Battery, charger, regulator, and button input API.
 */
#ifndef POWER_INPUT_H
#define POWER_INPUT_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

#include "stm32f1xx_hal.h"

#define POWER_MAX17048_ADDR 0x36u
#define POWER_MAX17048_REG_VCELL 0x02u
#define POWER_MAX17048_REG_SOC 0x04u
#define POWER_MAX17048_REG_MODE 0x06u
#define POWER_MAX17048_REG_HIBRT 0x0Au
#define POWER_MAX17048_REG_CONFIG 0x0Cu
#define POWER_MAX17048_REG_STATUS 0x1Au

/** @brief Result of a power/input operation. */
typedef enum {
  POWER_OK,
  POWER_I2C_ERROR,
  POWER_BAD_READING,
  POWER_NOT_AVAILABLE,
  POWER_BAD_ARGUMENT,
} Power_Status;

/** @brief MAX17048 battery reading. */
typedef struct {
  uint16_t voltage_mv;
  uint8_t percent;
  bool alert;
} Power_Battery;

/** @brief BQ25185 charger state from STAT pins. */
typedef enum {
  POWER_CHARGER_UNKNOWN,
  POWER_CHARGER_NOT_CHARGING,
  POWER_CHARGER_CHARGING,
  POWER_CHARGER_DONE,
  POWER_CHARGER_FAULT,
} Power_ChargerState;

/** @brief TPS631000 operating mode. */
typedef enum {
  POWER_REGULATOR_POWER_SAVE,
  POWER_REGULATOR_FORCED_PWM,
} Power_RegulatorMode;

/** @brief Full power snapshot for UI and sleep decisions. */
typedef struct {
  Power_Battery battery;
  Power_ChargerState charger;
  Power_RegulatorMode regulator_mode;
  bool regulator_enabled;
  bool low_battery;
} Power_State;

/** @brief Logical user buttons. */
typedef enum {
  POWER_BUTTON_UP,
  POWER_BUTTON_DOWN,
  POWER_BUTTON_LEFT,
  POWER_BUTTON_RIGHT,
  POWER_BUTTON_SELECT,
  POWER_BUTTON_BACK,
  POWER_BUTTON_POWER,
  POWER_BUTTON_COUNT,
} Power_Button;

#define POWER_BUTTON_MASK(button) (1u << (uint32_t)(button))

/** @brief Debounced button event type. */
typedef enum {
  POWER_BUTTON_PRESSED,
  POWER_BUTTON_RELEASED,
  POWER_BUTTON_HELD,
  POWER_BUTTON_REPEATED,
} Power_ButtonEventType;

/** @brief One debounced button event. */
typedef struct {
  Power_Button button;
  Power_ButtonEventType type;
  uint32_t time_ms;
} Power_ButtonEvent;

/** @brief Why the board woke from sleep. */
typedef enum {
  POWER_WAKE_UNKNOWN,
  POWER_WAKE_BUTTON,
  POWER_WAKE_CHARGER,
  POWER_WAKE_IR,
  POWER_WAKE_RESET,
} Power_WakeReason;

/** @brief Initialize MAX17048, charger pins, regulator pins, and buttons. */
HAL_StatusTypeDef PowerInput_Init(void);

/** @brief Read battery, charger, and regulator state. */
Power_Status PowerInput_ReadState(Power_State* state);

/** @brief Read MAX17048 voltage, percentage, and alert state. */
Power_Status PowerInput_ReadBattery(Power_Battery* battery);

/** @brief Ask MAX17048 to restart its battery estimate. */
Power_Status PowerInput_BatteryQuickStart(void);

/** @brief Enable or disable MAX17048 hibernate behavior. */
Power_Status PowerInput_SetBatteryHibernate(bool enabled);

/** @brief Decode BQ25185 STAT pins. */
Power_Status PowerInput_ReadCharger(Power_ChargerState* state);

/** @brief Enable or disable BQ25185 charging if CE is wired. */
Power_Status PowerInput_SetChargingEnabled(bool enabled);

/** @brief Enable or disable the TPS631000 regulator if EN is wired. */
Power_Status PowerInput_SetRegulatorEnabled(bool enabled);

/** @brief Select TPS631000 power-save or forced-PWM mode. */
Power_Status PowerInput_SetRegulatorMode(Power_RegulatorMode mode);

/** @brief Scan buttons. Call this regularly from the scheduler. */
void PowerInput_ScanButtons(uint32_t now_ms);

/** @brief Get the next debounced button event, if one exists. */
bool PowerInput_GetButtonEvent(Power_ButtonEvent* event);

/** @brief true if a button is currently pressed. */
bool PowerInput_IsButtonPressed(Power_Button button);

/** @brief Debounced mask of buttons asserted by the physical GPIO inputs. */
uint32_t PowerInput_GetPhysicalPressedMask(void);

/** @brief Mask of buttons currently held through diagnostic injection. */
uint32_t PowerInput_GetInjectedPressedMask(void);

/**
 * @brief Inject one diagnostic event into the physical-button event queue.
 *
 * UART tests use this API so injected and physical inputs follow the same
 * application path. Press/release events also update the diagnostic pressed
 * mask, allowing combinations to be represented faithfully.
 */
bool PowerInput_InjectButtonEvent(Power_Button button,
                                  Power_ButtonEventType type, uint32_t time_ms);

/** @brief true if power/input is ready for sleep. */
bool PowerInput_CanSleep(void);

/** @brief Prepare power/input hardware before sleep. */
HAL_StatusTypeDef PowerInput_PrepareSleep(void);

/** @brief Recheck power/input hardware after wake. */
void PowerInput_HandleWake(void);

/** @brief Return the last known wake reason. */
Power_WakeReason PowerInput_GetWakeReason(void);

/**
 * @brief Button mask latched by EXTI while STOP-mode entry was armed.
 *
 * Bits use POWER_BUTTON_MASK() and cover UP, DOWN, LEFT, RIGHT, SELECT, and
 * BACK.
 */
uint32_t PowerInput_GetWakeButtonMask(void);

#ifdef __cplusplus
}
#endif

#endif /* POWER_INPUT_H */
