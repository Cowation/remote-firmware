#include "platform_integration.h"

#include <limits.h>

#include "i2c.h"
#include "ir_subsystem.h"
#include "main.h"
#include "power_input.h"
#include "spi.h"
#include "tim.h"
#include "uart_diag.h"

#define PLATFORM_I2C_TIMEOUT_MS 10u
#define PLATFORM_FLASH_START 0x08000000u
#define PLATFORM_FLASH_END (PLATFORM_FLASH_START + PLATFORM_FLASH_BYTES)
#define PLATFORM_BUTTON_EXTI_MASK                                          \
  (BTN_UP_Pin | BTN_DOWN_Pin | BTN_LEFT_Pin | BTN_RIGHT_Pin | BTN_OK_Pin | \
   BTN_BACK_Pin)

extern const uint8_t __storage_start__[];
extern const uint8_t __storage_end__[];
extern void SystemClock_Config(void);

/* TIM2 capture and transmit-envelope scheduling are mutually exclusive. */
static volatile bool ir_carrier_active;
static volatile bool ir_capture_active;
static volatile bool ir_timing_active;
static volatile uint32_t scheduler_ticks;
static uint32_t critical_saved_primask;
static uint32_t critical_nesting;

void Platform_Init(void) {
  /* DWT provides a low-overhead microsecond clock at the fixed 72 MHz CPU rate. */
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  DWT->CYCCNT = 0u;
  DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
  Platform_IrTxGateSet(false);
}

void Platform_SchedulerInit(void) { scheduler_ticks = 0u; }

void Platform_SchedulerTickFromISR(void) { ++scheduler_ticks; }

void Platform_SchedulerRunOnce(void) { (void)scheduler_ticks; }

uint32_t Platform_Millis(void) { return HAL_GetTick(); }

uint32_t Platform_Micros(void) {
  return DWT->CYCCNT / (PLATFORM_CPU_HZ / 1000000u);
}

bool Platform_GetPin(Platform_PinId id, Platform_Pin* pin) {
  if (pin == NULL) {
    return false;
  }

  switch (id) {
    case PLATFORM_PIN_IR_RX:
      /* TSMP96000 SIG is connected to PA1 / TIM2_CH2. */
      pin->port = GPIOA;
      pin->pin = GPIO_PIN_1;
      return true;
    case PLATFORM_PIN_IR_TX_PWM:
      /* PA8 / TIM1_CH1 drives the D882P base network from the circuit sketch. */
      pin->port = GPIOA;
      pin->pin = GPIO_PIN_8;
      return true;
    case PLATFORM_PIN_DISPLAY_CS:
      pin->port = LCD_CS_GPIO_Port;
      pin->pin = LCD_CS_Pin;
      return true;
    case PLATFORM_PIN_DISPLAY_DC:
      pin->port = LCD_DC_GPIO_Port;
      pin->pin = LCD_DC_Pin;
      return true;
    case PLATFORM_PIN_DISPLAY_RESET:
      pin->port = LCD_RESET_GPIO_Port;
      pin->pin = LCD_RESET_Pin;
      return true;
    case PLATFORM_PIN_BUTTON_UP:
      pin->port = BTN_UP_GPIO_Port;
      pin->pin = BTN_UP_Pin;
      return true;
    case PLATFORM_PIN_BUTTON_DOWN:
      pin->port = BTN_DOWN_GPIO_Port;
      pin->pin = BTN_DOWN_Pin;
      return true;
    case PLATFORM_PIN_BUTTON_LEFT:
      pin->port = BTN_LEFT_GPIO_Port;
      pin->pin = BTN_LEFT_Pin;
      return true;
    case PLATFORM_PIN_BUTTON_RIGHT:
      pin->port = BTN_RIGHT_GPIO_Port;
      pin->pin = BTN_RIGHT_Pin;
      return true;
    case PLATFORM_PIN_BUTTON_SELECT:
      pin->port = BTN_OK_GPIO_Port;
      pin->pin = BTN_OK_Pin;
      return true;
    case PLATFORM_PIN_BUTTON_BACK:
      pin->port = BTN_BACK_GPIO_Port;
      pin->pin = BTN_BACK_Pin;
      return true;
    default:
      pin->port = NULL;
      pin->pin = 0u;
      return false;
  }
}

void Platform_GpioWrite(Platform_PinId id, GPIO_PinState state) {
  Platform_Pin pin;

  if (Platform_GetPin(id, &pin)) {
    HAL_GPIO_WritePin(pin.port, pin.pin, state);
  }
}

GPIO_PinState Platform_GpioRead(Platform_PinId id) {
  Platform_Pin pin;

  if (!Platform_GetPin(id, &pin)) {
    return GPIO_PIN_RESET;
  }
  return HAL_GPIO_ReadPin(pin.port, pin.pin);
}

HAL_StatusTypeDef Platform_I2cRead(uint8_t address_7bit, uint8_t reg,
                                   uint8_t* data, size_t len) {
  if (data == NULL || len == 0u || len > UINT16_MAX || address_7bit > 0x7Fu) {
    return HAL_ERROR;
  }
  return HAL_I2C_Mem_Read(&hi2c1, (uint16_t)address_7bit << 1, reg,
                          I2C_MEMADD_SIZE_8BIT, data, (uint16_t)len,
                          PLATFORM_I2C_TIMEOUT_MS);
}

HAL_StatusTypeDef Platform_I2cWrite(uint8_t address_7bit, uint8_t reg,
                                    const uint8_t* data, size_t len) {
  if (data == NULL || len == 0u || len > UINT16_MAX || address_7bit > 0x7Fu) {
    return HAL_ERROR;
  }
  return HAL_I2C_Mem_Write(&hi2c1, (uint16_t)address_7bit << 1, reg,
                           I2C_MEMADD_SIZE_8BIT, (uint8_t*)data, (uint16_t)len,
                           PLATFORM_I2C_TIMEOUT_MS);
}

HAL_StatusTypeDef Platform_SpiDmaTransmit(const uint8_t* data, size_t len) {
  if (data == NULL || len == 0u || len > UINT16_MAX) {
    return HAL_ERROR;
  }
  return HAL_SPI_Transmit_DMA(&hspi1, data, (uint16_t)len);
}

bool Platform_SpiDmaIsBusy(void) {
  return HAL_SPI_GetState(&hspi1) != HAL_SPI_STATE_READY;
}

HAL_StatusTypeDef Platform_IrCarrierStart(uint32_t carrier_hz) {
  uint32_t period_counts;

  if (carrier_hz < IR_CARRIER_MIN_HZ || carrier_hz > IR_CARRIER_MAX_HZ) {
    return HAL_ERROR;
  }
  if (ir_carrier_active) {
    Platform_IrCarrierStop();
  }

  /* TIM1 runs at 72 MHz; round ARR to the nearest requested carrier period. */
  period_counts = (PLATFORM_CPU_HZ + carrier_hz / 2u) / carrier_hz;
  if (period_counts < 2u || period_counts > 65536u) {
    return HAL_ERROR;
  }
  __HAL_TIM_SET_PRESCALER(&htim1, 0u);
  __HAL_TIM_SET_AUTORELOAD(&htim1, period_counts - 1u);
  __HAL_TIM_SET_COMPARE(&htim1, TIM_CHANNEL_1, period_counts / 3u);
  __HAL_TIM_SET_COUNTER(&htim1, 0u);
  htim1.Instance->EGR = TIM_EGR_UG;
  /* Run the PWM counter now, but keep PA8 disconnected until the first mark. */
  CLEAR_BIT(htim1.Instance->CCER, TIM_CCER_CC1E);
  __HAL_TIM_MOE_ENABLE(&htim1);
  __HAL_TIM_ENABLE(&htim1);
  ir_carrier_active = true;
  return HAL_OK;
}

void Platform_IrCarrierStop(void) {
  CLEAR_BIT(htim1.Instance->CCER, TIM_CCER_CC1E);
  CLEAR_BIT(htim1.Instance->CR1, TIM_CR1_CEN);
  CLEAR_BIT(htim1.Instance->BDTR, TIM_BDTR_MOE);
  ir_carrier_active = false;
}

void Platform_IrTxGateSet(bool enabled) {
  if (enabled && ir_carrier_active) {
    /* Restart phase at each mark and use CC1E as the circuit's logical gate. */
    __HAL_TIM_SET_COUNTER(&htim1, 0u);
    SET_BIT(htim1.Instance->CCER, TIM_CCER_CC1E);
    __HAL_TIM_MOE_ENABLE(&htim1);
  } else {
    CLEAR_BIT(htim1.Instance->CCER, TIM_CCER_CC1E);
  }
}

HAL_StatusTypeDef Platform_IrCaptureStart(void) {
  HAL_StatusTypeDef status;

  if (ir_timing_active || ir_capture_active) {
    return HAL_BUSY;
  }
  /* CubeMX configures TIM2 at 1 MHz, so captured ticks equal microseconds. */
  __HAL_TIM_SET_COUNTER(&htim2, 0u);
  __HAL_TIM_CLEAR_FLAG(&htim2, TIM_FLAG_CC2 | TIM_FLAG_CC2OF);
  status = HAL_TIM_IC_Start_IT(&htim2, TIM_CHANNEL_2);
  if (status == HAL_OK) {
    ir_capture_active = true;
  }
  return status;
}

void Platform_IrCaptureStop(void) {
  if (ir_capture_active) {
    (void)HAL_TIM_IC_Stop_IT(&htim2, TIM_CHANNEL_2);
  }
  ir_capture_active = false;
}

HAL_StatusTypeDef Platform_IrTimingSchedule(uint32_t delay_us) {
  if (delay_us == 0u || delay_us > PLATFORM_IR_TIMING_MAX_US ||
      ir_capture_active) {
    return HAL_ERROR;
  }

  /* CH1 is an internal compare event; its pin output remains disconnected. */
  __HAL_TIM_DISABLE_IT(&htim2, TIM_IT_CC1);
  CLEAR_BIT(htim2.Instance->CR1, TIM_CR1_CEN);
  CLEAR_BIT(htim2.Instance->CCMR1,
            TIM_CCMR1_CC1S | TIM_CCMR1_OC1M | TIM_CCMR1_OC1PE);
  CLEAR_BIT(htim2.Instance->CCER, TIM_CCER_CC1E);
  __HAL_TIM_SET_COUNTER(&htim2, 0u);
  __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, delay_us);
  __HAL_TIM_CLEAR_FLAG(&htim2, TIM_FLAG_CC1 | TIM_FLAG_CC1OF);
  __HAL_TIM_ENABLE_IT(&htim2, TIM_IT_CC1);
  __HAL_TIM_ENABLE(&htim2);
  ir_timing_active = true;
  return HAL_OK;
}

void Platform_IrTimingStop(void) {
  __HAL_TIM_DISABLE_IT(&htim2, TIM_IT_CC1);
  __HAL_TIM_CLEAR_FLAG(&htim2, TIM_FLAG_CC1 | TIM_FLAG_CC1OF);
  ir_timing_active = false;
  if (!ir_capture_active) {
    CLEAR_BIT(htim2.Instance->CR1, TIM_CR1_CEN);
  }
}

HAL_StatusTypeDef Platform_FlashUnlock(void) { return HAL_FLASH_Unlock(); }

void Platform_FlashLock(void) { (void)HAL_FLASH_Lock(); }

HAL_StatusTypeDef Platform_FlashErasePage(uint32_t page_address) {
  FLASH_EraseInitTypeDef erase = {0};
  uint32_t page_error;
  uint32_t storage_start = (uint32_t)(uintptr_t)__storage_start__;
  uint32_t storage_end = (uint32_t)(uintptr_t)__storage_end__;

  if (page_address < storage_start || page_address >= storage_end ||
      (page_address % PLATFORM_FLASH_PAGE_BYTES) != 0u) {
    return HAL_ERROR;
  }
  erase.TypeErase = FLASH_TYPEERASE_PAGES;
  erase.PageAddress = page_address;
  erase.NbPages = 1u;
  return HAL_FLASHEx_Erase(&erase, &page_error);
}

HAL_StatusTypeDef Platform_FlashProgramHalfWord(uint32_t address,
                                                uint16_t value) {
  uint32_t storage_start = (uint32_t)(uintptr_t)__storage_start__;
  uint32_t storage_end = (uint32_t)(uintptr_t)__storage_end__;

  if (address < storage_start || address + 1u >= storage_end ||
      (address & 1u) != 0u) {
    return HAL_ERROR;
  }
  return HAL_FLASH_Program(FLASH_TYPEPROGRAM_HALFWORD, address, value);
}

void Platform_EnterCritical(void) {
  uint32_t primask = __get_PRIMASK();

  __disable_irq();
  if (critical_nesting == 0u) {
    critical_saved_primask = primask;
  }
  ++critical_nesting;
}

void Platform_ExitCritical(void) {
  if (critical_nesting == 0u) {
    return;
  }
  --critical_nesting;
  if (critical_nesting == 0u && critical_saved_primask == 0u) {
    __enable_irq();
  }
}

bool Platform_CanEnterSleep(void) {
  return !Ir_CaptureIsActive() && !Ir_TransmitIsBusy() &&
         !Platform_SpiDmaIsBusy() && PowerInput_CanSleep() && UartDiag_IsIdle();
}

HAL_StatusTypeDef Platform_EnterSleep(void) {
  HAL_StatusTypeDef uart_status;

  if (!Platform_CanEnterSleep() || __get_PRIMASK() != 0u) {
    return HAL_BUSY;
  }
  if (UartDiag_PrepareSleep() != HAL_OK) {
    return HAL_BUSY;
  }

  HAL_SuspendTick();
  __disable_irq();
  SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;

  __HAL_GPIO_EXTI_CLEAR_IT(PLATFORM_BUTTON_EXTI_MASK);
  HAL_NVIC_ClearPendingIRQ(EXTI0_IRQn);
  HAL_NVIC_ClearPendingIRQ(EXTI2_IRQn);
  HAL_NVIC_ClearPendingIRQ(EXTI3_IRQn);
  HAL_NVIC_ClearPendingIRQ(EXTI4_IRQn);
  HAL_NVIC_ClearPendingIRQ(EXTI9_5_IRQn);

  /*
   * Recheck after clearing stale EXTI state. An edge between this check and
   * WFI remains pending and wakes STOP, avoiding the classic check/sleep race.
   */
  if (!PowerInput_CanSleep() ||
      __HAL_GPIO_EXTI_GET_IT(PLATFORM_BUTTON_EXTI_MASK) != RESET) {
    HAL_ResumeTick();
    (void)UartDiag_HandleWake();
    __enable_irq();
    return HAL_BUSY;
  }

  HAL_PWR_EnterSTOPMode(PWR_LOWPOWERREGULATOR_ON, PWR_STOPENTRY_WFI);

  /*
   * STOP switches SYSCLK to HSI and disables HSE/PLL. Restore CubeMX's clock
   * tree before allowing pending EXTI callbacks or peripheral work to run.
   */
  SystemClock_Config();
  HAL_ResumeTick();
  uart_status = UartDiag_HandleWake();
  __enable_irq();

  return SystemCoreClock == PLATFORM_CPU_HZ && uart_status == HAL_OK
             ? HAL_OK
             : HAL_ERROR;
}

void Platform_ReportFatalError(uint32_t code) {
  (void)code;
  Error_Handler();
}

HAL_StatusTypeDef Platform_RunTests(uint32_t test_mask,
                                    Platform_TestResult* result) {
  Platform_Pin pin;

  if (result == NULL) {
    return HAL_ERROR;
  }
  result->passed_mask = 0u;
  result->failed_mask = 0u;
  result->first_error = 0u;

  if ((test_mask & PLATFORM_TEST_CLOCKS) != 0u) {
    if (SystemCoreClock == PLATFORM_CPU_HZ) {
      result->passed_mask |= PLATFORM_TEST_CLOCKS;
    } else {
      result->failed_mask |= PLATFORM_TEST_CLOCKS;
      result->first_error = PLATFORM_TEST_CLOCKS;
    }
  }
  if ((test_mask & PLATFORM_TEST_GPIO) != 0u) {
    if (Platform_GetPin(PLATFORM_PIN_IR_RX, &pin) && pin.port == GPIOA &&
        pin.pin == GPIO_PIN_1 &&
        Platform_GetPin(PLATFORM_PIN_IR_TX_PWM, &pin) && pin.port == GPIOA &&
        pin.pin == GPIO_PIN_8) {
      result->passed_mask |= PLATFORM_TEST_GPIO;
    } else {
      result->failed_mask |= PLATFORM_TEST_GPIO;
      if (result->first_error == 0u) {
        result->first_error = PLATFORM_TEST_GPIO;
      }
    }
  }
  if ((test_mask & PLATFORM_TEST_TIMERS) != 0u) {
    if (htim1.Instance == TIM1 && htim2.Instance == TIM2 &&
        htim2.Init.Prescaler == 71u) {
      result->passed_mask |= PLATFORM_TEST_TIMERS;
    } else {
      result->failed_mask |= PLATFORM_TEST_TIMERS;
      if (result->first_error == 0u) {
        result->first_error = PLATFORM_TEST_TIMERS;
      }
    }
  }
  if ((test_mask & PLATFORM_TEST_SPI) != 0u) {
    if (hspi1.Instance == SPI1) {
      result->passed_mask |= PLATFORM_TEST_SPI;
    } else {
      result->failed_mask |= PLATFORM_TEST_SPI;
      if (result->first_error == 0u) {
        result->first_error = PLATFORM_TEST_SPI;
      }
    }
  }
  if ((test_mask & PLATFORM_TEST_I2C) != 0u) {
    if (hi2c1.Instance == I2C1) {
      result->passed_mask |= PLATFORM_TEST_I2C;
    } else {
      result->failed_mask |= PLATFORM_TEST_I2C;
      if (result->first_error == 0u) {
        result->first_error = PLATFORM_TEST_I2C;
      }
    }
  }
  if ((test_mask & PLATFORM_TEST_FLASH) != 0u) {
    uint32_t storage_start = (uint32_t)(uintptr_t)__storage_start__;
    uint32_t storage_end = (uint32_t)(uintptr_t)__storage_end__;

    if (storage_start >= PLATFORM_FLASH_START &&
        storage_end <= PLATFORM_FLASH_END &&
        storage_end - storage_start == 16u * PLATFORM_FLASH_PAGE_BYTES &&
        (storage_start % PLATFORM_FLASH_PAGE_BYTES) == 0u) {
      result->passed_mask |= PLATFORM_TEST_FLASH;
    } else {
      result->failed_mask |= PLATFORM_TEST_FLASH;
      if (result->first_error == 0u) {
        result->first_error = PLATFORM_TEST_FLASH;
      }
    }
  }

  return result->failed_mask == 0u ? HAL_OK : HAL_ERROR;
}
