
#ifndef THERMAL_ECU_H
#define THERMAL_ECU_H

#include "Std_Types.h"

#define TEMP_CHANNELS_COUNT  4U

typedef struct
{
    float temperature[TEMP_CHANNELS_COUNT];
    uint8 validity[TEMP_CHANNELS_COUNT];

    uint32 timestamp;

    uint8 maxChannel;
    float maxTemperature;

} TemperatureSnapshot_t;

#endif
