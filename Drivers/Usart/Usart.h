
#ifndef USART_H
#define USART_H

#include "Std_Types.h"

#define Tx_OK  0U
#define Tx_NOK 1U

/* Initialize USART1: PA9 TX / PA10 RX, 9600 baud, 8N1. */
void Usart1_Init(void);

/* Transmit functions */
uint8 Usart1_TransmitByte(uint8 Byte);
void Usart1_TransmitString(const char *Str);

/* Non-blocking receive:
 * Returns 1 if a byte was read, otherwise returns 0.
 */
uint8 Usart1_ReadByteNonBlocking(uint8 *Byte);

/* Returns and clears the RX buffer overflow flag. */
uint8 Usart1_GetAndClearRxOverflow(void);

/* Blocking receive, retained for backward compatibility. */
uint8 Usart1_RecieveByte(void);

#endif
