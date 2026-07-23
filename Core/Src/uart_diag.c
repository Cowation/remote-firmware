#include "uart_diag.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "platform_integration.h"
#include "usart.h"

#define UART_DIAG_RX_CAPACITY 128u
#define UART_DIAG_TX_CAPACITY 2048u
#define UART_DIAG_TX_CHUNK_BYTES 64u

static uint8_t rx_ring[UART_DIAG_RX_CAPACITY];
static uint8_t tx_ring[UART_DIAG_TX_CAPACITY];
static volatile uint16_t rx_head;
static volatile uint16_t rx_tail;
static volatile uint16_t tx_head;
static volatile uint16_t tx_tail;
static volatile uint16_t tx_active_length;
static volatile bool tx_active;
static volatile bool rx_overflow;
static uint8_t rx_byte;
static char line_buffer[UART_DIAG_LINE_MAX];
static size_t line_length;
static bool line_discarding;

static uint16_t UartDiag_Advance(uint16_t index, uint16_t capacity) {
  ++index;
  return index == capacity ? 0u : index;
}

static bool UartDiag_PopRx(uint8_t* byte) {
  bool available = false;

  Platform_EnterCritical();
  if (rx_tail != rx_head) {
    *byte = rx_ring[rx_tail];
    rx_tail = UartDiag_Advance(rx_tail, UART_DIAG_RX_CAPACITY);
    available = true;
  }
  Platform_ExitCritical();
  return available;
}

void UartDiag_Init(void) {
  rx_head = 0u;
  rx_tail = 0u;
  tx_head = 0u;
  tx_tail = 0u;
  tx_active_length = 0u;
  tx_active = false;
  rx_overflow = false;
  line_length = 0u;
  line_discarding = false;

  HAL_NVIC_SetPriority(USART1_IRQn, 4u, 0u);
  HAL_NVIC_EnableIRQ(USART1_IRQn);
  if (HAL_UART_Receive_IT(&huart1, &rx_byte, 1u) != HAL_OK) {
    rx_overflow = true;
  }
}

void UartDiag_Service(void) {
  uint16_t length;

  if (tx_active || tx_tail == tx_head) {
    return;
  }

  length = tx_head > tx_tail ? (uint16_t)(tx_head - tx_tail)
                             : (uint16_t)(UART_DIAG_TX_CAPACITY - tx_tail);
  if (length > UART_DIAG_TX_CHUNK_BYTES) {
    length = UART_DIAG_TX_CHUNK_BYTES;
  }
  tx_active_length = length;
  tx_active = true;
  if (HAL_UART_Transmit_IT(&huart1, &tx_ring[tx_tail], length) != HAL_OK) {
    tx_active = false;
    tx_active_length = 0u;
  }
}

bool UartDiag_IsIdle(void) {
  bool idle;

  Platform_EnterCritical();
  idle = !tx_active && tx_tail == tx_head;
  Platform_ExitCritical();
  return idle;
}

HAL_StatusTypeDef UartDiag_PrepareSleep(void) {
  if (!UartDiag_IsIdle()) {
    return HAL_BUSY;
  }

  /*
   * USART registers are retained in STOP, including TXE/TC interrupt enables.
   * Abort the otherwise-idle HAL transaction state so a retained flag cannot
   * restart a zero-length interrupt transfer after the clock is restored.
   */
  return HAL_UART_Abort(&huart1);
}

HAL_StatusTypeDef UartDiag_HandleWake(void) {
  if (HAL_UART_DeInit(&huart1) != HAL_OK || HAL_UART_Init(&huart1) != HAL_OK) {
    return HAL_ERROR;
  }
  UartDiag_Init();
  return rx_overflow ? HAL_ERROR : HAL_OK;
}

UartDiag_LineStatus UartDiag_GetLine(char* line, size_t capacity) {
  uint8_t byte;

  if (line == NULL || capacity == 0u) {
    return UART_DIAG_LINE_TOO_LONG;
  }

  while (UartDiag_PopRx(&byte)) {
    if (byte == '\r') {
      continue;
    }
    if (byte == '\n') {
      if (line_discarding) {
        line_discarding = false;
        line_length = 0u;
        return UART_DIAG_LINE_TOO_LONG;
      }
      if (line_length >= capacity) {
        line_length = 0u;
        return UART_DIAG_LINE_TOO_LONG;
      }
      memcpy(line, line_buffer, line_length);
      line[line_length] = '\0';
      line_length = 0u;
      return UART_DIAG_LINE_READY;
    }
    if (line_discarding) {
      continue;
    }
    if (line_length + 1u >= sizeof(line_buffer)) {
      line_discarding = true;
      line_length = 0u;
      continue;
    }
    line_buffer[line_length++] = (char)byte;
  }

  return UART_DIAG_LINE_NONE;
}

void UartDiag_Write(const char* text) {
  size_t index;

  if (text == NULL) {
    return;
  }

  Platform_EnterCritical();
  for (index = 0u; text[index] != '\0'; ++index) {
    uint16_t next = UartDiag_Advance(tx_head, UART_DIAG_TX_CAPACITY);

    if (next == tx_tail) {
      break;
    }
    tx_ring[tx_head] = (uint8_t)text[index];
    tx_head = next;
  }
  Platform_ExitCritical();
}

void UartDiag_WriteLine(const char* text) {
  UartDiag_Write(text);
  UartDiag_Write("\r\n");
}

bool UartDiag_TakeRxOverflow(void) {
  bool overflow;

  Platform_EnterCritical();
  overflow = rx_overflow;
  rx_overflow = false;
  Platform_ExitCritical();
  return overflow;
}

void USART1_IRQHandler(void) { HAL_UART_IRQHandler(&huart1); }

void HAL_UART_RxCpltCallback(UART_HandleTypeDef* huart) {
  if (huart->Instance == USART1) {
    uint16_t next = UartDiag_Advance(rx_head, UART_DIAG_RX_CAPACITY);

    if (next == rx_tail) {
      rx_overflow = true;
    } else {
      rx_ring[rx_head] = rx_byte;
      rx_head = next;
    }
    if (HAL_UART_Receive_IT(&huart1, &rx_byte, 1u) != HAL_OK) {
      rx_overflow = true;
    }
  }
}

void HAL_UART_TxCpltCallback(UART_HandleTypeDef* huart) {
  if (huart->Instance == USART1) {
    uint16_t length = tx_active_length;

    while (length > 0u) {
      tx_tail = UartDiag_Advance(tx_tail, UART_DIAG_TX_CAPACITY);
      --length;
    }
    tx_active_length = 0u;
    tx_active = false;
  }
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef* huart) {
  if (huart->Instance == USART1) {
    rx_overflow = true;
    (void)HAL_UART_Receive_IT(&huart1, &rx_byte, 1u);
  }
}
