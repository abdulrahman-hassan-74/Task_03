//
// Created by ahmed on 2026-11-30.
//

#include "LCD.h"
#include "Gpio.h"
#include "FreeRTOS.h"
#include "task.h"
#include "stm32f1xx.h"

#include <stddef.h>

/* Private functions */
static void Lcd_EnablePulse(void);
static void Lcd_SendNibble(uint8 nibble);
static void Lcd_SendByte(uint8 data, uint8 isData);
static void Lcd_DelayMs(uint32 delay);
static void Lcd_DelayUs(uint32 us);

/* Millisecond delay must only be called from a task context */
static void Lcd_DelayMs(uint32 delay)
{
    vTaskDelay(pdMS_TO_TICKS(delay));
}

/* Microsecond delay based on the DWT cycle counter, so it stays correct at
 * any CPU clock. The counter is enabled in Lcd_Init(). */
static void Lcd_DelayUs(uint32 us)
{
    uint32 start = DWT->CYCCNT;
    uint32 cycles = us * (SystemCoreClock / 1000000UL);

    while ((uint32)(DWT->CYCCNT - start) < cycles)
    {
        /* Busy wait. */
    }
}

static void Lcd_EnablePulse(void)
{
    Gpio_WritePin(LCD_EN_PORT, LCD_EN_PIN, HIGH);
    Lcd_DelayUs(2U);                       /* EN high time (min 450 ns) */
    Gpio_WritePin(LCD_EN_PORT, LCD_EN_PIN, LOW);
    Lcd_DelayUs(2U);                       /* EN low time before next nibble */
}

static void Lcd_SendNibble(uint8 nibble)
{
    Gpio_WritePin(LCD_D4_PORT, LCD_D4_PIN,
                  (nibble >> 0U) & 0x01U);

    Gpio_WritePin(LCD_D5_PORT, LCD_D5_PIN,
                  (nibble >> 1U) & 0x01U);

    Gpio_WritePin(LCD_D6_PORT, LCD_D6_PIN,
                  (nibble >> 2U) & 0x01U);

    Gpio_WritePin(LCD_D7_PORT, LCD_D7_PIN,
                  (nibble >> 3U) & 0x01U);

    Lcd_EnablePulse();
}

static void Lcd_SendByte(uint8 data, uint8 isData)
{
    Gpio_WritePin(LCD_RS_PORT, LCD_RS_PIN,
                  isData ? HIGH : LOW);

    /* Send upper nibble first */
    Lcd_SendNibble(data >> 4U);

    /* Then lower nibble */
    Lcd_SendNibble(data & 0x0FU);

    /* Most HD44780 commands/data need about 37-40 us to complete. */
    Lcd_DelayUs(50U);
}

void Lcd_Init(void)
{
    /* Enable the DWT cycle counter used by Lcd_DelayUs(). */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;

    /* Configure control pins */
    Gpio_Init(LCD_RS_PORT, LCD_RS_PIN,
              GPIO_OUTPUT, GPIO_PUSH_PULL);

    Gpio_Init(LCD_EN_PORT, LCD_EN_PIN,
              GPIO_OUTPUT, GPIO_PUSH_PULL);

    /* Configure data pins */
    Gpio_Init(LCD_D4_PORT, LCD_D4_PIN,
              GPIO_OUTPUT, GPIO_PUSH_PULL);

    Gpio_Init(LCD_D5_PORT, LCD_D5_PIN,
              GPIO_OUTPUT, GPIO_PUSH_PULL);

    Gpio_Init(LCD_D6_PORT, LCD_D6_PIN,
              GPIO_OUTPUT, GPIO_PUSH_PULL);

    Gpio_Init(LCD_D7_PORT, LCD_D7_PIN,
              GPIO_OUTPUT, GPIO_PUSH_PULL);

    /* Ensure all outputs start LOW */
    Gpio_WritePin(LCD_RS_PORT, LCD_RS_PIN, LOW);
    Gpio_WritePin(LCD_EN_PORT, LCD_EN_PIN, LOW);

    Gpio_WritePin(LCD_D4_PORT, LCD_D4_PIN, LOW);
    Gpio_WritePin(LCD_D5_PORT, LCD_D5_PIN, LOW);
    Gpio_WritePin(LCD_D6_PORT, LCD_D6_PIN, LOW);
    Gpio_WritePin(LCD_D7_PORT, LCD_D7_PIN, LOW);

    Lcd_DelayMs(40U);

    /* Initialize LCD in 4-bit mode */
    Lcd_SendNibble(0x03U);
    Lcd_DelayMs(5U);

    Lcd_SendNibble(0x03U);
    Lcd_DelayMs(1U);

    Lcd_SendNibble(0x03U);
    Lcd_DelayMs(1U);

    Lcd_SendNibble(0x02U);
    Lcd_DelayMs(1U);

    /* 4-bit, 2 lines, 5x8 font */
    Lcd_SendByte(0x28U, 0U);

    /* Display ON, cursor OFF */
    Lcd_SendByte(0x0CU, 0U);

    /* Entry mode: increment cursor */
    Lcd_SendByte(0x06U, 0U);

    Lcd_Clear();
}

void Lcd_Clear(void)
{
    Lcd_SendByte(0x01U, 0U);
    Lcd_DelayMs(2U);                       /* Clear needs about 1.52 ms */
}

void Lcd_SetCursor(uint8 row, uint8 column)
{
    uint8 address;

    if (row > 1U || column > 15U)
    {
        return;
    }

    address = (row == 0U)
              ? (0x00U + column)
              : (0x40U + column);

    Lcd_SendByte(0x80U | address, 0U);
}

void Lcd_WriteChar(char character)
{
    Lcd_SendByte((uint8)character, 1U);
}

void Lcd_WriteString(const char *string)
{
    if (string == NULL)
    {
        return;
    }

    while (*string != '\0')
    {
        Lcd_WriteChar(*string);
        string++;
    }
}