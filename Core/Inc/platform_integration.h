/**
 * @file platform_integration.h
 * @brief Shared STM32 board helpers used by every module.
 */
#ifndef PLATFORM_INTEGRATION_H
#define PLATFORM_INTEGRATION_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "stm32f1xx_hal.h"

/** @brief STM32F103C8 clock and memory limits. */
#define PLATFORM_CPU_HZ 72000000u
#define PLATFORM_SRAM_BYTES (20u * 1024u)
#define PLATFORM_FLASH_BYTES (64u * 1024u)
#define PLATFORM_FLASH_PAGE_BYTES 1024u
#define PLATFORM_IR_TIMING_MAX_US 60000u

/** @brief Logical board signals. The .c file maps these to real STM32 pins. */
typedef enum {
  PLATFORM_PIN_IR_RX,
  PLATFORM_PIN_IR_TX_PWM,
  PLATFORM_PIN_IR_TX_GATE,
  PLATFORM_PIN_DISPLAY_CS,
  PLATFORM_PIN_DISPLAY_DC,
  PLATFORM_PIN_DISPLAY_RESET,
  PLATFORM_PIN_DISPLAY_BACKLIGHT,
  PLATFORM_PIN_MAX17048_ALRT,
  PLATFORM_PIN_BQ25185_STAT1,
  PLATFORM_PIN_BQ25185_STAT2,
  PLATFORM_PIN_BQ25185_CE,
  PLATFORM_PIN_BQ25185_TS_MR,
  PLATFORM_PIN_TPS631000_EN,
  PLATFORM_PIN_TPS631000_MODE,
  PLATFORM_PIN_BUTTON_UP,
  PLATFORM_PIN_BUTTON_DOWN,
  PLATFORM_PIN_BUTTON_LEFT,
  PLATFORM_PIN_BUTTON_RIGHT,
  PLATFORM_PIN_BUTTON_SELECT,
  PLATFORM_PIN_BUTTON_BACK,
  PLATFORM_PIN_BUTTON_POWER,
} Platform_PinId;

/** @brief One STM32 GPIO pin. */
typedef struct {
  GPIO_TypeDef* port;
  uint16_t pin;
} Platform_Pin;

/** @brief Board checks used during bring-up. */
typedef enum {
  PLATFORM_TEST_CLOCKS = 0x01u,
  PLATFORM_TEST_GPIO = 0x02u,
  PLATFORM_TEST_TIMERS = 0x04u,
  PLATFORM_TEST_SPI = 0x08u,
  PLATFORM_TEST_I2C = 0x10u,
  PLATFORM_TEST_FLASH = 0x20u,
} Platform_TestMask;

/** @brief Result from a bring-up test run. */
typedef struct {
  uint32_t passed_mask;
  uint32_t failed_mask;
  uint32_t first_error;
} Platform_TestResult;

/** @brief Initialize user-owned platform services after CubeMX init. */
void Platform_Init(void);

/** @brief Set up the simple cooperative scheduler. */
void Platform_SchedulerInit(void);

/** @brief Notify the scheduler from SysTick or another timer ISR. */
void Platform_SchedulerTickFromISR(void);

/** @brief Run one scheduler step. Must not block for long periods. */
void Platform_SchedulerRunOnce(void);

/** @brief Milliseconds since startup. */
uint32_t Platform_Millis(void);

/** @brief Microseconds since startup, used for IR timing. */
uint32_t Platform_Micros(void);

/** @brief Get the STM32 GPIO behind a logical board signal. */
bool Platform_GetPin(Platform_PinId id, Platform_Pin* pin);

/** @brief Write a logical GPIO output. */
void Platform_GpioWrite(Platform_PinId id, GPIO_PinState state);

/** @brief Read a logical GPIO input. */
GPIO_PinState Platform_GpioRead(Platform_PinId id);

/** @brief Read an I2C register. Address is an unshifted 7-bit address. */
HAL_StatusTypeDef Platform_I2cRead(uint8_t address_7bit, uint8_t reg,
                                   uint8_t* data, size_t len);

/** @brief Write an I2C register. Address is an unshifted 7-bit address. */
HAL_StatusTypeDef Platform_I2cWrite(uint8_t address_7bit, uint8_t reg,
                                    const uint8_t* data, size_t len);

/** @brief Start an SPI-DMA transfer for the display. */
HAL_StatusTypeDef Platform_SpiDmaTransmit(const uint8_t* data, size_t len);

/** @brief true while the SPI-DMA buffer is still in use. */
bool Platform_SpiDmaIsBusy(void);

/**
 * @brief Configure and start the IR carrier timer with its output gated off.
 *
 * @param[in] carrier_hz Requested carrier frequency in hertz.
 * @retval HAL_OK The carrier timer started successfully.
 * @retval HAL_ERROR The requested frequency is unsupported.
 */
HAL_StatusTypeDef Platform_IrCarrierStart(uint32_t carrier_hz);

/**
 * @brief Stop the IR carrier timer and force its output off.
 */
void Platform_IrCarrierStop(void);

/**
 * @brief Gate the carrier output for a waveform mark or space.
 *
 * @param[in] enabled true to drive a carrier mark; false for an idle space.
 */
void Platform_IrTxGateSet(bool enabled);

/**
 * @brief Start 1 MHz timer capture for the TSMP96000 receiver output.
 *
 * @retval HAL_OK Receiver capture started successfully.
 * @retval HAL_BUSY TIM2 is already used by capture or transmit timing.
 * @retval HAL_ERROR The HAL timer operation failed.
 */
HAL_StatusTypeDef Platform_IrCaptureStart(void);

/**
 * @brief Stop timer capture for the IR receiver.
 */
void Platform_IrCaptureStop(void);

/**
 * @brief Schedule one transmit-envelope interrupt relative to now.
 *
 * @param[in] delay_us Delay in microseconds, from 1 through
 *                     PLATFORM_IR_TIMING_MAX_US.
 * @retval HAL_OK The interrupt was scheduled.
 * @retval HAL_ERROR The delay is invalid or TIM2 is capturing receiver input.
 */
HAL_StatusTypeDef Platform_IrTimingSchedule(uint32_t delay_us);

/**
 * @brief Stop the transmit-envelope timer interrupt.
 */
void Platform_IrTimingStop(void);

/** @brief Unlock internal Flash before erase/program operations. */
HAL_StatusTypeDef Platform_FlashUnlock(void);

/** @brief Lock internal Flash after erase/program operations. */
void Platform_FlashLock(void);

/** @brief Erase one 1 KB Flash page. */
HAL_StatusTypeDef Platform_FlashErasePage(uint32_t page_address);

/** @brief Program one halfword into Flash. */
HAL_StatusTypeDef Platform_FlashProgramHalfWord(uint32_t address,
                                                uint16_t value);

/** @brief Disable interrupts for a short critical section. */
void Platform_EnterCritical(void);

/** @brief Re-enable interrupts after Platform_EnterCritical(). */
void Platform_ExitCritical(void);

/** @brief true if all modules are ready for sleep. */
bool Platform_CanEnterSleep(void);

/**
 * @brief Enter STOP mode with the low-power regulator and restore the PLL.
 *
 * @retval HAL_OK STOP mode was entered and the 72 MHz clock was restored.
 * @retval HAL_BUSY A peripheral, queued event, UART transmission, or button
 *                  made sleep unsafe.
 * @retval HAL_ERROR The restored clock does not match PLATFORM_CPU_HZ.
 */
HAL_StatusTypeDef Platform_EnterSleep(void);

/** @brief Report a fatal error, usually over UART or by trapping. */
void Platform_ReportFatalError(uint32_t code);

/** @brief Run selected board bring-up tests. */
HAL_StatusTypeDef Platform_RunTests(uint32_t test_mask,
                                    Platform_TestResult* result);

#ifdef __cplusplus
}
#endif

#endif /* PLATFORM_INTEGRATION_H */
