#include "Usart.h"
#include "Usart_Private.h"
#include "Gpio.h"
#include "Rcc.h"
#include "stm32f1xx.h"

#include <stddef.h>

/* Ring buffer size must be a power of 2.
 * One slot is reserved to distinguish full from empty.
 * Therefore, usable capacity = 63 bytes.
 */
#define USART1_RX_BUFFER_SIZE  64U
#define USART1_RX_BUFFER_MASK  (USART1_RX_BUFFER_SIZE - 1U)

static volatile uint8 rxBuffer[USART1_RX_BUFFER_SIZE];
static volatile uint8 rxHead = 0U;
static volatile uint8 rxTail = 0U;
static volatile uint8 rxOverflow = 0U;

/* TX ring buffer (power of 2, one slot reserved -> 255 usable bytes).
 * Producers (tasks) only advance txHead; the USART1 ISR only advances txTail.
 * Producers must be serialized by the caller (e.g. a mutex).
 */
#define USART1_TX_BUFFER_SIZE  256U
#define USART1_TX_BUFFER_MASK  (USART1_TX_BUFFER_SIZE - 1U)

static volatile uint8  txBuffer[USART1_TX_BUFFER_SIZE];
static volatile uint32 txHead = 0U;
static volatile uint32 txTail = 0U;

/* Bounded recognizer for the exact emergency command line. */
#define USART1_EMERGENCY_COMMAND "INJECT_FAULT"
#define USART1_EMERGENCY_COMMAND_LENGTH 12U

static volatile uint8 emergencyMatchIndex = 0U;
static volatile uint8 emergencyLineInvalid = 0U;
static void (*emergencyCallback)(void) = NULL;

void Usart1_SetEmergencyCallback(void (*callback)(void))
{
    emergencyCallback = callback;
}

static void Usart1_CheckEmergencyCommand(uint8 receivedByte)
{
    if ((receivedByte == '\r') || (receivedByte == '\n'))
    {
        if ((emergencyLineInvalid == 0U) &&
            (emergencyMatchIndex == USART1_EMERGENCY_COMMAND_LENGTH) &&
            (emergencyCallback != NULL))
        {
            emergencyCallback();
        }

        emergencyMatchIndex = 0U;
        emergencyLineInvalid = 0U;
    }
    else if (emergencyLineInvalid == 0U)
    {
        if ((emergencyMatchIndex < USART1_EMERGENCY_COMMAND_LENGTH) &&
            (receivedByte == (uint8)USART1_EMERGENCY_COMMAND[emergencyMatchIndex]))
        {
            emergencyMatchIndex++;
        }
        else
        {
            /* Reject extra characters, prefixes, and malformed command lines. */
            emergencyLineInvalid = 1U;
        }
    }
}


/* Called once during system initialization.
 * Rcc_Init() and SystemCoreClockUpdate() must have run before this. */
void Usart1_Init(void)
{
    Rcc_Enable(RCC_GPIOA);
    Rcc_Enable(RCC_USART1);

    Gpio_Init(GPIO_A, USART1_TX_PIN, GPIO_AF, GPIO_PUSH_PULL);
    Gpio_Init(GPIO_A, USART1_RX_PIN, GPIO_INPUT, GPIO_PULL_UP);

    rxHead = 0U;
    rxTail = 0U;
    rxOverflow = 0U;
    txHead = 0U;
    txTail = 0U;
    emergencyMatchIndex = 0U;
    emergencyLineInvalid = 0U;

    USART1->CR1 = 0U;
    USART1->CR2 = 0U;
    USART1->CR3 = 0U;

    /* PCLK2 = HCLK = SystemCoreClock (APB2 prescaler = /1), 9600 baud. */
    USART1->BRR =
        (SystemCoreClock + USART1_BAUD_RATE / 2UL)
        / USART1_BAUD_RATE;

    /* Clear pending receive flags. */
    (void)USART1->SR;
    (void)USART1->DR;

    /* Priority 5 is compatible with FreeRTOS critical-section masking.
     * This ISR and its callback do not call any FreeRTOS API.
     */
    NVIC_SetPriority(USART1_IRQn, 5U);
    NVIC_EnableIRQ(USART1_IRQn);

    /* Enable USART, transmitter, receiver and RX interrupt.
     * The TXE interrupt is enabled only while there is data to send. */
    USART1->CR1 =
        USART_CR1_TE |
        USART_CR1_RE |
        USART_CR1_UE |
        USART_CR1_RXNEIE;
}


/* Queue len bytes for transmission: all or nothing, never blocks.
 * Returns Tx_OK if queued, Tx_NOK if the TX buffer lacks space. */
static uint8 Usart1_QueueBytes(const uint8 *data, uint32 len)
{
    uint32 head;
    uint32 freeSpace;
    uint32 i;

    head = txHead;
    freeSpace = (txTail - head - 1U) & USART1_TX_BUFFER_MASK;

    if (len > freeSpace)
    {
        return Tx_NOK;
    }

    for (i = 0U; i < len; i++)
    {
        txBuffer[head] = data[i];
        head = (head + 1U) & USART1_TX_BUFFER_MASK;
    }

    txHead = head;                      /* publish after the data is written */
    USART1->CR1 |= USART_CR1_TXEIE;     /* ISR drains the buffer */

    return Tx_OK;
}


/* Transmit one byte (queued, non-blocking). */
uint8 Usart1_TransmitByte(uint8 Byte)
{
    return Usart1_QueueBytes(&Byte, 1U);
}


/* Transmit a null-terminated string (queued, non-blocking, all or nothing). */
uint8 Usart1_TransmitString(const char *Str)
{
    uint32 len = 0U;

    if (Str == NULL)
    {
        return Tx_NOK;
    }

    while (Str[len] != '\0')
    {
        len++;
    }

    return Usart1_QueueBytes((const uint8 *)Str, len);
}


/* Non-blocking read from the RX ring buffer. */
uint8 Usart1_ReadByteNonBlocking(uint8 *Byte)
{
    uint8 tail;
    uint8 head;

    if (Byte == NULL)
    {
        return 0U;
    }

    tail = rxTail;
    head = rxHead;

    if (tail == head)
    {
        return 0U; /* Buffer empty. */
    }

    *Byte = rxBuffer[tail];

    rxTail = (uint8)((tail + 1U) & USART1_RX_BUFFER_MASK);

    return 1U;
}


/* Get and clear the overflow flag. */
uint8 Usart1_GetAndClearRxOverflow(void)
{
    uint8 overflow;

    overflow = rxOverflow;
    rxOverflow = 0U;

    return overflow;
}


/* Blocking receive retained for compatibility. */
uint8 Usart1_RecieveByte(void)
{
    uint8 receivedByte;

    while (Usart1_ReadByteNonBlocking(&receivedByte) == 0U)
    {
        /* Wait until a byte becomes available. */
    }

    return receivedByte;
}


/* USART1 interrupt handler.
 * RX: buffering is retained, and a bounded recognizer detects the exact
 *     INJECT_FAULT line and invokes the registered emergency callback.
 * TX: run-to-completion state machine, one byte per TXE interrupt
 *     (IDLE: TXEIE off / SENDING: TXEIE on until the buffer is empty).
 */
void USART1_IRQHandler(void)
{
    uint32 status;
    uint8 receivedByte;
    uint8 nextHead;

    status = USART1->SR;

    if ((status & (USART_SR_RXNE |
                   USART_SR_ORE |
                   USART_SR_PE |
                   USART_SR_FE |
                   USART_SR_NE)) != 0U)
    {
        /* Reading DR after SR clears RXNE and receive error flags. */
        receivedByte = (uint8)USART1->DR;

        /* Discard bytes associated with receive errors. */
        if ((status & (USART_SR_RXNE |
                       USART_SR_ORE |
                       USART_SR_PE |
                       USART_SR_FE |
                       USART_SR_NE)) == USART_SR_RXNE)
        {
            Usart1_CheckEmergencyCommand(receivedByte);

            nextHead = (uint8)((rxHead + 1U) &
                               USART1_RX_BUFFER_MASK);

            if (nextHead != rxTail)
            {
                rxBuffer[rxHead] = receivedByte;
                rxHead = nextHead;
            }
            else
            {
                /* Buffer full: discard newest byte. */
                rxOverflow = 1U;
            }
        }
        else
        {
            /* An RX error invalidates the current command line. */
            emergencyMatchIndex = 0U;
            emergencyLineInvalid = 1U;
        }
    }

    /* TX step: send one byte, or go idle when the buffer is empty. */
    if (((USART1->CR1 & USART_CR1_TXEIE) != 0U) &&
        ((status & USART_SR_TXE) != 0U))
    {
        if (txTail != txHead)
        {
            USART1->DR = txBuffer[txTail];
            txTail = (txTail + 1U) & USART1_TX_BUFFER_MASK;
        }
        else
        {
            USART1->CR1 &= ~USART_CR1_TXEIE;

            /* A producer may have queued data just before TXEIE was cleared. */
            if (txTail != txHead)
            {
                USART1->CR1 |= USART_CR1_TXEIE;
            }
        }
    }
}