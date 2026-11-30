//
// Created by ahmed on 2026-11-30.
//

#ifndef STM32F103_RTOS_TEMPLATE_LCD_H
#define STM32F103_RTOS_TEMPLATE_LCD_H

#ifndef LCD_H
#define LCD_H

#include "Std_Types.h"

/* LCD control pins */
#define LCD_RS_PORT     GPIO_A
#define LCD_RS_PIN      11U

#define LCD_EN_PORT     GPIO_A
#define LCD_EN_PIN      8U

/* LCD data pins: D4, D5, D6, D7 */
#define LCD_D4_PORT     GPIO_B
#define LCD_D4_PIN      15U

#define LCD_D5_PORT     GPIO_B
#define LCD_D5_PIN      14U

#define LCD_D6_PORT     GPIO_B
#define LCD_D6_PIN      13U

#define LCD_D7_PORT     GPIO_B
#define LCD_D7_PIN      12U

void Lcd_Init(void);
void Lcd_Clear(void);
void Lcd_SetCursor(uint8 row, uint8 column);
void Lcd_WriteChar(char character);
void Lcd_WriteString(const char *string);

#endif

#endif //STM32F103_RTOS_TEMPLATE_LCD_H
