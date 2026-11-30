//
// Created by ahmed on 2026-11-30.
//

#include "Temp_Filter.h"

#define FILTER_POOL_SIZE    4U

struct TemperatureFilterContext
{
    float previousOutput;
    unsigned char initialized;
};

static struct TemperatureFilterContext filters[FILTER_POOL_SIZE];
static unsigned char filterCount = 0U;

TemperatureFilter_Handle_t TemperatureFilter_Create(void)
{
    TemperatureFilter_Handle_t filter;

    if (filterCount >= FILTER_POOL_SIZE)
    {
        return (TemperatureFilter_Handle_t)0;
    }

    filter = &filters[filterCount];

    filter->previousOutput = 0.0f;
    filter->initialized = 0U;

    filterCount++;

    return filter;
}

float TemperatureFilter_Update(
    TemperatureFilter_Handle_t filter,
    float input
)
{
    if (filter == (TemperatureFilter_Handle_t)0)
    {
        return input;
    }

    if (filter->initialized == 0U)
    {
        filter->previousOutput = input;
        filter->initialized = 1U;
    }
    else
    {
        filter->previousOutput =
            (input + filter->previousOutput) / 2.0f;
    }

    return filter->previousOutput;
}