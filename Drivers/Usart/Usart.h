#ifndef USART_H
#define USART_H

#include "Std_Types.h"

#define Tx_OK  0U
#define Tx_NOK 1U

/* Initialize USART1: PA9 TX / PA10 RX, 9600 baud, 8N1.
 * Baud rate is derived from SystemCoreClock (call SystemCoreClockUpdate()
 * after Rcc_Init() and before this function).
 */
void Usart1_Init(void);

/* Register callback for the complete INJECT_FAULT RX command.
 * Runs in USART1 interrupt context: callback must be bounded and must not
 * block or call FreeRTOS APIs.
 */
void Usart1_SetEmergencyCallback(void (*callback)(void));

/* Transmit functions: queue into the TX ring buffer, never block.
 * Return Tx_OK if queued, Tx_NOK if the buffer has no room (nothing queued).
 * Concurrent callers must be serialized by the caller (e.g. a mutex).
 */
uint8 Usart1_TransmitByte(uint8 Byte);
uint8 Usart1_TransmitString(const char *Str);

/* Non-blocking receive:
 * Returns 1 if a byte was read, otherwise returns 0.
 */
uint8 Usart1_ReadByteNonBlocking(uint8 *Byte);

/* Returns and clears the RX buffer overflow flag. */
uint8 Usart1_GetAndClearRxOverflow(void);

/* Blocking receive, retained for backward compatibility. */
uint8 Usart1_RecieveByte(void);

#endif