/**
 * @file uart_diag.h
 * @brief Interrupt-driven UART diagnostic transport.
 */
#ifndef UART_DIAG_H
#define UART_DIAG_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>

#include "stm32f1xx_hal.h"

#define UART_DIAG_LINE_MAX 96u

typedef enum {
  UART_DIAG_LINE_NONE,
  UART_DIAG_LINE_READY,
  UART_DIAG_LINE_TOO_LONG,
} UartDiag_LineStatus;

/** @brief Enable USART1 interrupts and arm the receive path. */
void UartDiag_Init(void);

/** @brief Start pending non-blocking transmissions. */
void UartDiag_Service(void);

/** @brief true after every queued diagnostic byte has left USART1. */
bool UartDiag_IsIdle(void);

/** @brief Abort the idle USART transaction state before STOP mode. */
HAL_StatusTypeDef UartDiag_PrepareSleep(void);

/** @brief Reinitialize USART1 and its receive interrupt after STOP mode. */
HAL_StatusTypeDef UartDiag_HandleWake(void);

/** @brief Pop one newline-terminated command. */
UartDiag_LineStatus UartDiag_GetLine(char* line, size_t capacity);

/** @brief Queue bytes for non-blocking transmission. */
void UartDiag_Write(const char* text);

/** @brief Queue text followed by CRLF. */
void UartDiag_WriteLine(const char* text);

/** @brief Report and clear a receive-ring overflow. */
bool UartDiag_TakeRxOverflow(void);

#ifdef __cplusplus
}
#endif

#endif /* UART_DIAG_H */
