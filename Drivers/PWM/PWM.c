#include "PWM.h"
#include "stm32f1xx_hal.h"

#define PWM_FREQUENCY_HZ       1000U
#define PWM_TIMER_RESOLUTION   1000000U

static TIM_HandleTypeDef htim2;

void HAL_TIM_PWM_MspInit(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == TIM2)
    {
        __HAL_RCC_TIM2_CLK_ENABLE();
    }
}

void Pwm_Init(void)
{
    RCC_ClkInitTypeDef clockConfig;
    uint32_t flashLatency;
    uint32_t timerClock;

    /* Get TIM2 clock frequency */
    HAL_RCC_GetClockConfig(&clockConfig, &flashLatency);

    timerClock = HAL_RCC_GetPCLK1Freq();

    if (clockConfig.APB1CLKDivider != RCC_HCLK_DIV1)
    {
        timerClock *= 2U;
    }

    /* Configure TIM2 */
    htim2.Instance = TIM2;
    htim2.Init.Prescaler = (timerClock / PWM_TIMER_RESOLUTION) - 1U;
    htim2.Init.CounterMode = TIM_COUNTERMODE_UP;
    htim2.Init.Period = (PWM_TIMER_RESOLUTION / PWM_FREQUENCY_HZ) - 1U;
    htim2.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    htim2.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;

    if (HAL_TIM_PWM_Init(&htim2) != HAL_OK)
    {
        return;
    }

    /* Configure PA2 as TIM2_CH3 */
    __HAL_RCC_GPIOA_CLK_ENABLE();

    GPIO_InitTypeDef gpioConfig = {0};

    gpioConfig.Pin = GPIO_PIN_2;
    gpioConfig.Mode = GPIO_MODE_AF_PP;
    gpioConfig.Speed = GPIO_SPEED_FREQ_HIGH;

    HAL_GPIO_Init(GPIOA, &gpioConfig);

    /* Configure PWM Channel 3 */
    TIM_OC_InitTypeDef pwmConfig = {0};

    pwmConfig.OCMode = TIM_OCMODE_PWM1;
    pwmConfig.Pulse = 0;
    pwmConfig.OCPolarity = TIM_OCPOLARITY_HIGH;
    pwmConfig.OCFastMode = TIM_OCFAST_DISABLE;

    if (HAL_TIM_PWM_ConfigChannel(&htim2,
                                  &pwmConfig,
                                  TIM_CHANNEL_3) != HAL_OK)
    {
        return;
    }

    if (HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_3) != HAL_OK)
    {
        return;
    }
}

void Pwm_SetDuty(uint8_t dutyPercent)
{
    uint32_t compareValue;

    if (dutyPercent > 100U)
    {
        dutyPercent = 100U;
    }

    compareValue = ((uint32_t)dutyPercent *
                    (htim2.Init.Period + 1U)) / 100U;

    __HAL_TIM_SET_COMPARE(&htim2,
                          TIM_CHANNEL_3,
                          compareValue);
}