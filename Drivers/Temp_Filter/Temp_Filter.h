//
// Created by ahmed on 2026-11-30.
//

#ifndef STM32F103_RTOS_TEMPLATE_TEMP_FILTER_H
#define STM32F103_RTOS_TEMPLATE_TEMP_FILTER_H

typedef struct TemperatureFilterContext *TemperatureFilter_Handle_t;

TemperatureFilter_Handle_t TemperatureFilter_Create(void);

float TemperatureFilter_Update(
    TemperatureFilter_Handle_t filter,
    float input
);

#endif //STM32F103_RTOS_TEMPLATE_TEMP_FILTER_H
