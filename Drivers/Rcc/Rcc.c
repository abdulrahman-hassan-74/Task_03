#include "Rcc.h"
#include "Rcc_Private.h"
#include "stm32f1xx.h"

/* NOTE: stm32f1xx.h defines its own SET_BIT/CLEAR_BIT/READ_BIT macros that take
 * a bit MASK, not a bit POSITION. This file therefore does not use those names;
 * all bit operations below are written out explicitly.
 */

#define RCC_HSE_STARTUP_TIMEOUT 0x5000UL

/* System clock setup:
 *  - 8 MHz HSE crystal present : PLL = HSE x 9        = 72 MHz
 *  - HSE missing / not starting: PLL = (HSI / 2) x 16 = 64 MHz (HSI limit)
 * HCLK = SYSCLK, APB2 = HCLK, APB1 = HCLK / 2, ADC clock = PCLK2 / 6.
 * Callers must run SystemCoreClockUpdate() afterwards.
 */
void Rcc_Init(void)
{
    uint32_t timeout = RCC_HSE_STARTUP_TIMEOUT;
    uint32_t pllConfig;

    /* Make sure we are running from HSI before changing anything. */
    RCC->CR |= RCC_CR_HSION;
    while ((RCC->CR & RCC_CR_HSIRDY) == 0U) { }

    RCC->CFGR &= ~RCC_CFGR_SW;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_HSI) { }

    /* Try the external 8 MHz crystal. */
    RCC->CR |= RCC_CR_HSEON;
    while (((RCC->CR & RCC_CR_HSERDY) == 0U) && (timeout != 0U))
    {
        timeout--;
    }

    if (timeout != 0U)
    {
        pllConfig = RCC_CFGR_PLLSRC | RCC_CFGR_PLLMULL9;   /* 8 MHz x 9 = 72 MHz */
    }
    else
    {
        RCC->CR &= ~RCC_CR_HSEON;                          /* no crystal: give up */
        pllConfig = RCC_CFGR_PLLMULL16;                    /* 4 MHz x 16 = 64 MHz */
    }

    /* Flash needs 2 wait states above 48 MHz; set it before raising the clock. */
    FLASH->ACR = FLASH_ACR_PRFTBE | FLASH_ACR_LATENCY_2;

    /* HPRE = /1, PPRE2 = /1, PPRE1 = /2 (max 36 MHz), ADCPRE = /6 (max 14 MHz). */
    RCC->CFGR = pllConfig | RCC_CFGR_PPRE1_DIV2 | RCC_CFGR_ADCPRE_DIV6;

    RCC->CR |= RCC_CR_PLLON;
    while ((RCC->CR & RCC_CR_PLLRDY) == 0U) { }

    RCC->CFGR |= RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL) { }
}

void Rcc_Enable(uint8 PeripheralId)
{
    uint8 BusId = PeripheralId / 32U;
    uint8 PeripheralBitPosition = PeripheralId % 32U;

    switch (BusId) {
        case RCC_AHB:
            RCC_AHBENR |= (1UL << PeripheralBitPosition);
            (void)RCC_AHBENR;
            break;
        case RCC_APB1:
            RCC_APB1ENR |= (1UL << PeripheralBitPosition);
            (void)RCC_APB1ENR;
            break;
        case RCC_APB2:
            RCC_APB2ENR |= (1UL << PeripheralBitPosition);
            (void)RCC_APB2ENR;
            break;
        default:
            break;
    }
}

void Rcc_Disable(uint8 PeripheralId)
{
    uint8 BusId = PeripheralId / 32U;
    uint8 PeripheralBitPosition = PeripheralId % 32U;

    switch (BusId) {
        case RCC_AHB:
            RCC_AHBENR &= ~(1UL << PeripheralBitPosition);
            break;
        case RCC_APB1:
            RCC_APB1ENR &= ~(1UL << PeripheralBitPosition);
            break;
        case RCC_APB2:
            RCC_APB2ENR &= ~(1UL << PeripheralBitPosition);
            break;
        default:
            break;
    }
}