#ifndef PWM_H
#define PWM_H

#include <stdint.h>

void Pwm_Init(void);
void Pwm_SetDuty(uint8_t dutyPercent);

#endif