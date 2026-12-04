#include "Rcc.h"
#include "board.h"
#include "Gpio.h"

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"

#include "Usart.h"
#include "Thermal_ECU.h"
#include "LCD.h"
#include "Temp_Filter.h"
#include "PWM.h"

#include "stm32f1xx_hal.h"
#include "stm32f1xx_hal_adc.h"
#include "stm32f1xx_hal_adc_ex.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

/* =========================================================
 * Configuration
 * ========================================================= */

#define ACQUISITION_PERIOD_MS       10U
#define CONTROL_PERIOD_MS           50U
#define ADC_TIMEOUT_MS              5U
#define LCD_UPDATE_PERIOD_MS        250U

#define ADC_MAX_VALUE               4095.0f
#define MAX_TEMPERATURE_C           100.0f

#define DEFAULT_COOLING_LOW_TEMP    40.0f
#define DEFAULT_COOLING_HIGH_TEMP   80.0f
#define MIN_ALLOWED_TEMP            0.0f
#define MAX_ALLOWED_TEMP            100.0f

#define UART_COMMAND_BUFFER_SIZE    64U

#define RELAY1_PIN                  5U
#define FAULT_BUTTON_PIN             GPIO_PIN_11  /* Panda Direct Mode SW1 = PB11 */
#define INVALID_CHANNEL             0xFFU

/* =========================================================
 * ADC Handle
 * ========================================================= */

ADC_HandleTypeDef hadc1;

/* =========================================================
 * Application Objects and Shared State
 * ========================================================= */

static QueueHandle_t snapshotQueue;
static SemaphoreHandle_t simInputMutex;
static SemaphoreHandle_t uartTxMutex;

static TaskHandle_t acquisitionTaskHandle = NULL;

/* One independent filter instance per temperature channel. */
static TemperatureFilter_Handle_t temperatureFilters[TEMP_CHANNELS_COUNT];

/* Simulated channels 1, 2 and 3. */
static float simulatedInputs[3] =
{
    30.0f,
    30.0f,
    30.0f
};

/* Runtime cooling configuration, initially LOW=40 C and HIGH=80 C. */
static float coolingLowTemp = DEFAULT_COOLING_LOW_TEMP;
static float coolingHighTemp = DEFAULT_COOLING_HIGH_TEMP;

/* Set once an emergency fault is injected. It remains latched. */
static volatile uint8 faultActive = 0U;
static volatile uint8 uartEmergencyBookkeepingPending = 0U;

/* Emergency response timing: configured for a 5ms deadline at 72MHz. */
#define EMERGENCY_DEADLINE_MS       5U
#define CPU_CLOCK_HZ                72000000UL
#define EMERGENCY_DEADLINE_CYCLES   ((CPU_CLOCK_HZ / 1000UL) * EMERGENCY_DEADLINE_MS)

volatile uint32 emergencyResponseTimeUs = 0U;
volatile uint32 emergencyResponseCycles = 0U;
volatile uint32 emergencyDeadlineMisses = 0U;
volatile uint32 emergencyResponseSamples = 0U;

/* System operating modes. */
typedef enum
{
    SYSTEM_MODE_NORMAL = 0U,
    SYSTEM_MODE_FAULT
} SystemMode_t;

/* Shared telemetry data between application tasks. */
typedef struct
{
    float coolingDemand;
    SystemMode_t systemMode;
    uint32 faultCounter;
} TelemetryState_t;

static volatile TelemetryState_t telemetryState =
{
    0.0f,
    SYSTEM_MODE_NORMAL,
    0U
};


/* CPU load in percent (filled in by the load-measurement code later). */
static volatile uint32 cpuLoadPercent = 0U;
/* L1-QA2: releases that were already late when the task finished. */
volatile uint32 acqDeadlineMisses = 0U;
volatile uint32 ctlDeadlineMisses = 0U;

/* Release-gap measurement (read in the debugger / quote in the README).
 * Gaps are in ticks (1 tick = 1 ms). Unsigned subtraction is tick-wrap safe.
 * To restart a measurement set min = 0xFFFFFFFF, max = 0 and seen = 0. */
typedef struct
{
    uint32 last;
    uint32 min;
    uint32 max;
    uint8 seen;
} ReleaseGap_t;

volatile ReleaseGap_t acqGap = { 0U, 0xFFFFFFFFU, 0U, 0U };
volatile ReleaseGap_t ctlGap = { 0U, 0xFFFFFFFFU, 0U, 0U };

static void RecordReleaseGap(volatile ReleaseGap_t *gapState)
{
    uint32 now = (uint32)xTaskGetTickCount();

    if (gapState->seen != 0U)
    {
        uint32 gap = now - gapState->last;

        if (gap < gapState->min) { gapState->min = gap; }
        if (gap > gapState->max) { gapState->max = gap; }
    }

    gapState->seen = 1U;
    gapState->last = now;
}

/* =========================================================
 * Function Prototypes
 * ========================================================= */

static void App_Init(void);
static void MX_ADC1_Init(void);
static void MX_FaultButton_Init(void);

static void AcquisitionTask(void *argument);
static void ControlTask(void *argument);
static void LcdDisplayTask(void *argument);
static void UartCommandTask(void *argument);
static void TelemetryTask(void *argument);
static void UartTransmitString(const char *text);

static void ProcessUartCommand(const char *command);
static void EmergencyFault(void);
static uint8 ClearFault(void);
static void UartEmergencyCallback(void);
static void UartEmergencyBookkeeping(void);
static void EmergencyResponseMeasurementInit(void);
static void EmergencyResponseMeasurementStop(uint32 startCycles);

static void Error_Handler(void);

/* =========================================================
 * Main
 * ========================================================= */

int main(void)
{
    HAL_Init();

    Rcc_Init();
    SystemCoreClockUpdate();

    (void)HAL_InitTick(TICK_INT_PRIORITY);

    Rcc_Enable(RCC_GPIOA);
    Rcc_Enable(RCC_GPIOB);

    /* Use all implemented priority bits for preemption. */
    NVIC_SetPriorityGrouping(0U);

    /* Initialize board buzzer pin and keep buzzer OFF. */
    Panda_DisableBuzzer();

    /* Initialize ADC1 channel 0 on PA0. */
    MX_ADC1_Init();

    /* Initialize Panda keypad Direct Mode SW1 as emergency fault input (PB11). */


    /* Initialize PWM on PA2 - TIM2 Channel 3. */
    Pwm_Init();
    Pwm_SetDuty(0U);

    /* Initialize Relay1 output. */
    Gpio_Init(GPIO_B, RELAY1_PIN, GPIO_OUTPUT, GPIO_PUSH_PULL);
    Gpio_WritePin(GPIO_B, RELAY1_PIN, LOW);

    /* Initialize fault LED: PANDA_RED2 (PA1). */
    Gpio_Init(
        PANDA_RED2_PORT,
        PANDA_RED2_PIN,
        GPIO_OUTPUT,
        GPIO_PUSH_PULL
    );
    Gpio_WritePin(PANDA_RED2_PORT, PANDA_RED2_PIN, LOW);

    /* Enable DWT cycle counter for deadline instrumentation. */
    EmergencyResponseMeasurementInit();

    /* Register callback before enabling the USART1 RX interrupt. */
    Usart1_SetEmergencyCallback(UartEmergencyCallback);
    Usart1_Init();

    App_Init();

    MX_FaultButton_Init();

    vTaskStartScheduler();

    /* Scheduler should never return. */
    for (;;)
    {
    }
}

/* =========================================================
 * ADC Initialization
 * ADC1 Channel 0 -> PA0
 * ========================================================= */

static void MX_ADC1_Init(void)
{
    ADC_ChannelConfTypeDef channelConfig = {0};

    hadc1.Instance = ADC1;

    hadc1.Init.ScanConvMode = ADC_SCAN_DISABLE;
    hadc1.Init.ContinuousConvMode = DISABLE;
    hadc1.Init.DiscontinuousConvMode = DISABLE;
    hadc1.Init.ExternalTrigConv = ADC_SOFTWARE_START;
    hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;
    hadc1.Init.NbrOfConversion = 1U;

    if (HAL_ADC_Init(&hadc1) != HAL_OK)
    {
        Error_Handler();
    }

    channelConfig.Channel = ADC_CHANNEL_0;
    channelConfig.Rank = ADC_REGULAR_RANK_1;
    channelConfig.SamplingTime = ADC_SAMPLETIME_55CYCLES_5;

    if (HAL_ADC_ConfigChannel(&hadc1, &channelConfig) != HAL_OK)
    {
        Error_Handler();
    }

    if (HAL_ADCEx_Calibration_Start(&hadc1) != HAL_OK)
    {
        Error_Handler();
    }
}

/* =========================================================
 * Emergency Fault Button Initialization
 * Panda Rev1 Keypad Direct Mode: SW1 -> PB11 (active LOW)
 * ========================================================= */

static void MX_FaultButton_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStruct = {0};

    __HAL_RCC_AFIO_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();

    GPIO_InitStruct.Pin = FAULT_BUTTON_PIN;
    GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
    GPIO_InitStruct.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

    HAL_NVIC_SetPriority(
        EXTI15_10_IRQn,
        configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY,
        0U
    );
    HAL_NVIC_EnableIRQ(EXTI15_10_IRQn);
}

/* =========================================================
 * HAL ADC MSP Initialization
 * ========================================================= */

void HAL_ADC_MspInit(ADC_HandleTypeDef *hadc)
{
    GPIO_InitTypeDef GPIO_InitStruct = {0};

    if (hadc->Instance == ADC1)
    {
        __HAL_RCC_GPIOA_CLK_ENABLE();
        __HAL_RCC_ADC1_CLK_ENABLE();

        /* PA0: analog input. */
        GPIO_InitStruct.Pin = GPIO_PIN_0;
        GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;
        HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

        /* ADC interrupt priority. */
        HAL_NVIC_SetPriority(
            ADC1_2_IRQn,
            configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY,
            0U
        );
        HAL_NVIC_EnableIRQ(ADC1_2_IRQn);
    }
}


extern void xPortSysTickHandler(void);

void SysTick_Handler(void)
{
    HAL_IncTick();

    if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
    {
        xPortSysTickHandler();
    }
}



/* =========================================================
 * ADC Interrupt Handler
 * ========================================================= */

void ADC1_2_IRQHandler(void)
{
    HAL_ADC_IRQHandler(&hadc1);
}

/* =========================================================
 * Application Initialization
 * ========================================================= */

/* Stress injection for the L1-QA3 stress test.
 * 0 = off (normal run). Set e.g. 60U to burn about 60 % of every 10 ms. */
#define STRESS_LOAD_PERCENT   0U

#if (STRESS_LOAD_PERCENT > 0U)
static void StressTask(void *argument)
{
    TickType_t lastWakeTime = xTaskGetTickCount();
    uint32 burnCycles = (SystemCoreClock / 10000U) * STRESS_LOAD_PERCENT;

    (void)argument;

    for (;;)
    {
        uint32 start = DWT->CYCCNT;

        while ((uint32)(DWT->CYCCNT - start) < burnCycles)
        {
            /* Burn CPU time. */
        }

        vTaskDelayUntil(&lastWakeTime, pdMS_TO_TICKS(10U));
    }
}
#endif

static void App_Init(void)
{
    BaseType_t status;
    uint8 i;

    /* Queue length = 1: always retain the latest complete snapshot. */
    snapshotQueue = xQueueCreate(
        1U,
        sizeof(TemperatureSnapshot_t)
    );

    if (snapshotQueue == NULL)
    {
        Error_Handler();
    }

    /* Protect shared simulated inputs. */
    simInputMutex = xSemaphoreCreateMutex();

    if (simInputMutex == NULL)
    {
        Error_Handler();
    }

    /* Serialize UART transmissions from command responses and telemetry. */
    uartTxMutex = xSemaphoreCreateMutex();

    if (uartTxMutex == NULL)
    {
        Error_Handler();
    }

    /* Create one independent filter instance per channel. */
    for (i = 0U; i < TEMP_CHANNELS_COUNT; i++)
    {
        temperatureFilters[i] = TemperatureFilter_Create();

        if (temperatureFilters[i] == NULL)
        {
            Error_Handler();
        }
    }

    /* Create Acquisition Task. */
    status = xTaskCreate(
        AcquisitionTask,
        "Acquisition",
        256U,
        NULL,
        tskIDLE_PRIORITY + 2U,
        NULL
    );

    if (status != pdPASS)
    {
        Error_Handler();
    }

    /* Create Control Task. */
    status = xTaskCreate(
        ControlTask,
        "Control",
        256U,
        NULL,
        tskIDLE_PRIORITY + 2U,
        NULL
    );

    if (status != pdPASS)
    {
        Error_Handler();
    }

    /* Create LCD Display Task. */
    status = xTaskCreate(
        LcdDisplayTask,
        "LCD",
        256U,
        NULL,
        tskIDLE_PRIORITY + 1U,
        NULL
    );

    if (status != pdPASS)
    {
        Error_Handler();
    }

    /* Create UART Command Task at higher priority for prompt command handling. */
    status = xTaskCreate(
        UartCommandTask,
        "UART",
        512U,
        NULL,
        tskIDLE_PRIORITY + 3U,
        NULL
    );

    if (status != pdPASS)
    {
        Error_Handler();
    }

    /* Create Telemetry Task: publish the latest snapshot every 100ms. */
    status = xTaskCreate(
        TelemetryTask,
        "Telemetry",
        256U,
        NULL,
        tskIDLE_PRIORITY + 1U,
        NULL
    );

    if (status != pdPASS)
    {
        Error_Handler();
    }

#if (STRESS_LOAD_PERCENT > 0U)
    status = xTaskCreate(
        StressTask,
        "Stress",
        128U,
        NULL,
        tskIDLE_PRIORITY + 1U,
        NULL
    );

    if (status != pdPASS)
    {
        Error_Handler();
    }
#endif
}

/* =========================================================
 * Acquisition Task
 * Period: 10ms
 * Channel 0: physical ADC input
 * Channels 1-3: simulated inputs
 * ========================================================= */

static void AcquisitionTask(void *argument)
{
    TickType_t lastWakeTime;

    float localInputs[3] =
    {
        30.0f,
        40.0f,
        50.0f
    };

    (void)argument;

    acquisitionTaskHandle = xTaskGetCurrentTaskHandle();
    lastWakeTime = xTaskGetTickCount();

    for (;;)
    {
        TemperatureSnapshot_t snapshot = {0};

        RecordReleaseGap(&acqGap);
        uint32 adcValue;
        uint8 maxFound = 0U;
        uint8 i;

        /* Clear any previous task notification. */
        (void)ulTaskNotifyTake(pdTRUE, 0U);

        /* Start ADC conversion. */
        if (HAL_ADC_Start_IT(&hadc1) == HAL_OK)
        {
            /* Wait for ADC conversion completion. */
            if (ulTaskNotifyTake(
                    pdTRUE,
                    pdMS_TO_TICKS(ADC_TIMEOUT_MS)
                ) > 0U)
            {
                adcValue = HAL_ADC_GetValue(&hadc1);

                snapshot.temperature[0] =
                    ((float)adcValue / ADC_MAX_VALUE)
                    * MAX_TEMPERATURE_C;

                snapshot.validity[0] = 1U;
            }
            else
            {
                /* ADC conversion timeout. */
                (void)HAL_ADC_Stop_IT(&hadc1);
                snapshot.validity[0] = 0U;
            }
        }
        else
        {
            /* ADC failed to start. */
            snapshot.validity[0] = 0U;
        }

        /* Read simulated inputs under mutex protection. */
        if (xSemaphoreTake(simInputMutex, 0U) == pdTRUE)
        {
            localInputs[0] = simulatedInputs[0];
            localInputs[1] = simulatedInputs[1];
            localInputs[2] = simulatedInputs[2];
            xSemaphoreGive(simInputMutex);
        }

        /* Update simulated channels 1, 2 and 3. */
        for (i = 0U; i < 3U; i++)
        {
            snapshot.temperature[i + 1U] = localInputs[i];
            snapshot.validity[i + 1U] = 1U;
        }

        /* Apply the independent filter belonging to each channel. */
        for (i = 0U; i < TEMP_CHANNELS_COUNT; i++)
        {
            if (snapshot.validity[i] != 0U)
            {
                snapshot.temperature[i] = TemperatureFilter_Update(
                    temperatureFilters[i],
                    snapshot.temperature[i]
                );
            }
        }

        /* Calculate maximum valid temperature. */
        snapshot.maxChannel = INVALID_CHANNEL;

        for (i = 0U; i < TEMP_CHANNELS_COUNT; i++)
        {
            if (snapshot.validity[i] != 0U)
            {
                if (maxFound == 0U)
                {
                    snapshot.maxChannel = i;
                    maxFound = 1U;
                }
                else if (snapshot.temperature[i] >
                         snapshot.temperature[snapshot.maxChannel])
                {
                    snapshot.maxChannel = i;
                }
            }
        }

        if (maxFound != 0U)
        {
            snapshot.maxTemperature =
                snapshot.temperature[snapshot.maxChannel];
        }
        else
        {
            snapshot.maxTemperature = 0.0f;
        }



        /* Timestamp in FreeRTOS ticks. */
        snapshot.timestamp = (uint32)xTaskGetTickCount();

        /* Publish latest complete snapshot. */
        (void)xQueueOverwrite(snapshotQueue, &snapshot);

        /* Wait until next 10ms period. */
        if (xTaskDelayUntil(&lastWakeTime, pdMS_TO_TICKS(ACQUISITION_PERIOD_MS)) == pdFALSE)
        {
            acqDeadlineMisses++;
        }
    }
}

/* =========================================================
 * Control Task
 * Period: 50ms
 * ========================================================= */

static void ControlTask(void *argument)
{
    TickType_t lastWakeTime;
    TemperatureSnapshot_t snapshot;

    (void)argument;
    lastWakeTime = xTaskGetTickCount();

    for (;;)
    {
        RecordReleaseGap(&ctlGap);

        if (xQueuePeek(snapshotQueue, &snapshot, 0U) == pdPASS)
        {
            if ((snapshot.maxChannel != INVALID_CHANNEL) &&
                (snapshot.maxChannel < TEMP_CHANNELS_COUNT) &&
                (snapshot.validity[snapshot.maxChannel] != 0U))
            {
                float maxTemperature;
                float coolingDemand;
                float localLowTemp;
                float localHighTemp;
                uint8 dutyPercent;

                maxTemperature = snapshot.temperature[snapshot.maxChannel];

                /* Take a consistent copy of the runtime thresholds. */
                taskENTER_CRITICAL();
                localLowTemp = coolingLowTemp;
                localHighTemp = coolingHighTemp;
                taskEXIT_CRITICAL();

                /* Calculate cooling demand using linear mapping. */
                if (maxTemperature <= localLowTemp)
                {
                    coolingDemand = 0.0f;
                }
                else if (maxTemperature >= localHighTemp)
                {
                    coolingDemand = 100.0f;
                }
                else
                {
                    coolingDemand =
                        ((maxTemperature - localLowTemp) /
                         (localHighTemp - localLowTemp)) * 100.0f;
                }

                dutyPercent = (uint8)coolingDemand;

                taskENTER_CRITICAL();
                telemetryState.coolingDemand = coolingDemand;
                taskEXIT_CRITICAL();

                /* Update PWM duty cycle. */
                Pwm_SetDuty(dutyPercent);

                /*
                 * Protect the fault check and relay write as one short
                 * critical section. This prevents ControlTask from turning
                 * the relay OFF immediately after an emergency command.
                 */
                taskENTER_CRITICAL();

                if (faultActive == 0U)
                {
                    if (maxTemperature >= localLowTemp)
                    {
                        Gpio_WritePin(GPIO_B, RELAY1_PIN, HIGH);
                    }
                    else
                    {
                        Gpio_WritePin(GPIO_B, RELAY1_PIN, LOW);
                    }
                }

                taskEXIT_CRITICAL();
            }
        }

        if (xTaskDelayUntil(&lastWakeTime, pdMS_TO_TICKS(CONTROL_PERIOD_MS)) == pdFALSE)
        {
            ctlDeadlineMisses++;
        }
    }
}

/* =========================================================
 * UART TX helper
 * Protects complete messages from interleaving between tasks.
 * ========================================================= */
static void UartTransmitString(const char *text)
{
    if (xSemaphoreTake(uartTxMutex, portMAX_DELAY) == pdTRUE)
    {
        Usart1_TransmitString(text);
        xSemaphoreGive(uartTxMutex);
    }
}

/* =========================================================
 * UART Command Task
 * Receives CRLF-terminated commands from the USART ring buffer.
 * ========================================================= */

static void UartCommandTask(void *argument)
{
    char commandBuffer[UART_COMMAND_BUFFER_SIZE];
    uint8 index = 0U;
    uint8 receivedByte;
    uint8 discardLine = 0U;

    (void)argument;

    for (;;)
    {
        /* Apply deferred telemetry bookkeeping for an ISR-triggered fault. */
        UartEmergencyBookkeeping();

        /* If bytes were lost, discard the partial command. */
        if (Usart1_GetAndClearRxOverflow() != 0U)
        {
            index = 0U;
            discardLine = 1U;
            UartTransmitString("NACK RX_OVERFLOW\r\n");
        }

        /* Drain all currently available bytes. */
        while (Usart1_ReadByteNonBlocking(&receivedByte) != 0U)
        {
            if (receivedByte == '\n')
            {
                if (discardLine != 0U)
                {
                    discardLine = 0U;
                    index = 0U;
                    continue;
                }

                /* Remove CR from CRLF line ending. */
                if ((index > 0U) && (commandBuffer[index - 1U] == '\r'))
                {
                    index--;
                }

                commandBuffer[index] = '\0';

                if (index > 0U)
                {
                    ProcessUartCommand(commandBuffer);
                }

                index = 0U;
            }
            else if (discardLine == 0U)
            {
                if (index < (UART_COMMAND_BUFFER_SIZE - 1U))
                {
                    commandBuffer[index++] = (char)receivedByte;
                }
                else
                {
                    /* Command too long: ignore until the next line ending. */
                    index = 0U;
                    discardLine = 1U;
                    UartTransmitString("NACK COMMAND_TOO_LONG\r\n");
                }
            }
        }

        /* Bounded polling interval for command reception. */
        vTaskDelay(pdMS_TO_TICKS(1U));
    }
}

/* =========================================================
 * Telemetry Task
 * Period: 100ms
 * Sends the latest coherent temperature snapshot over UART1.
 * ========================================================= */
static void TelemetryTask(void *argument)
{
    TickType_t lastWakeTime;
    TemperatureSnapshot_t snapshot;
    char telemetry[96];

    float localCoolingDemand;
    SystemMode_t localSystemMode;
    uint32 localFaultCounter;
    uint32 localCpuLoad;

    uint32 lastIdleCount = 0U;
    uint32 lastTotalCount = 0U;

    (void)argument;
    lastWakeTime = xTaskGetTickCount();

    for (;;)
    {
        /* CPU load over the last period: 100 % - idle share (DWT cycles). */
        {
            uint32 idleNow  = (uint32)ulTaskGetIdleRunTimeCounter();
            uint32 totalNow = (uint32)portGET_RUN_TIME_COUNTER_VALUE();
            uint32 dIdle    = idleNow - lastIdleCount;
            uint32 dTotal   = totalNow - lastTotalCount;
            uint32 unit     = dTotal / 100U;

            lastIdleCount  = idleNow;
            lastTotalCount = totalNow;

            if (unit != 0U)
            {
                uint32 idlePercent = dIdle / unit;

                if (idlePercent > 100U)
                {
                    idlePercent = 100U;
                }

                cpuLoadPercent = 100U - idlePercent;
            }
        }

        if (xQueuePeek(snapshotQueue, &snapshot, 0U) == pdPASS)
        {
            if ((snapshot.maxChannel != INVALID_CHANNEL) &&
                (snapshot.maxChannel < TEMP_CHANNELS_COUNT) &&
                (snapshot.validity[snapshot.maxChannel] != 0U))
            {
                /* Read shared telemetry data consistently. */
                taskENTER_CRITICAL();

                localCoolingDemand = telemetryState.coolingDemand;
                localSystemMode = telemetryState.systemMode;
                localFaultCounter = telemetryState.faultCounter;
                localCpuLoad = cpuLoadPercent;

                taskEXIT_CRITICAL();

                /* TEL,<ms>,<t0>,<t1>,<t2>,<t3>,<max>,<demand %>,<cpu %>,<mode>,<faults>
                 * A temperature of -1 means that channel is invalid. */
                (void)snprintf(
                    telemetry,
                    sizeof(telemetry),
                    "TEL,%lu,%d,%d,%d,%d,%d,%u,%lu,%s,%lu\r\n",
                    (unsigned long)snapshot.timestamp,
                    snapshot.validity[0] ? (int)snapshot.temperature[0] : -1,
                    snapshot.validity[1] ? (int)snapshot.temperature[1] : -1,
                    snapshot.validity[2] ? (int)snapshot.temperature[2] : -1,
                    snapshot.validity[3] ? (int)snapshot.temperature[3] : -1,
                    (int)snapshot.maxTemperature,
                    (unsigned int)localCoolingDemand,
                    (unsigned long)localCpuLoad,
                    (localSystemMode == SYSTEM_MODE_FAULT) ? "FAULT" : "NORMAL",
                    (unsigned long)localFaultCounter
                );
            }
            else
            {
                (void)snprintf(
                    telemetry,
                    sizeof(telemetry),
                    "TEL,TS=%lu,NO_VALID_CHANNEL\r\n",
                    (unsigned long)snapshot.timestamp
                );
            }

            UartTransmitString(telemetry);
        }

        vTaskDelayUntil(
            &lastWakeTime,
            pdMS_TO_TICKS(100U)
        );
    }
}
/* =========================================================
 * Command Parser
 * Supported:
 * SET_LOW <value>
 * SET_HIGH <value>
 * SET_SIM_CH <channel> <value>
 * INJECT_FAULT
 * CLEAR_FAULT
 * ========================================================= */

static uint8 ParseFloatValue(const char *text, float *value)
{
    char *endPointer;
    float parsedValue;

    parsedValue = strtof(text, &endPointer);

    if (endPointer == text)
    {
        return 0U;
    }

    if (*endPointer != '\0')
    {
        return 0U;
    }

    if (!isfinite(parsedValue))
    {
        return 0U;
    }

    if ((parsedValue < MIN_ALLOWED_TEMP) ||
        (parsedValue > MAX_ALLOWED_TEMP))
    {
        return 0U;
    }

    *value = parsedValue;

    return 1U;
}

static void ProcessUartCommand(const char *command)
{
    float value;
    unsigned int channel;
    char response[UART_COMMAND_BUFFER_SIZE + 16U];
    char *endPointer;
    unsigned long parsedChannel;
    const char *valueText;

    /* Emergency fault command. */
    if (strcmp(command, "INJECT_FAULT") == 0)
    {
        EmergencyFault();

        (void)snprintf(
            response,
            sizeof(response),
            "ACK %s\r\n",
            command
        );

        UartTransmitString(response);
        return;
    }

    /* Clear a latched emergency fault and return to normal control. */
    if (strcmp(command, "CLEAR_FAULT") == 0)
    {
        if (ClearFault() != 0U)
        {
            UartTransmitString("ACK CLEAR_FAULT\\r\\n");
        }
        else
        {
            UartTransmitString("NACK NO_ACTIVE_FAULT\\r\\n");
        }

        return;
    }

    /* SET_LOW command. */
    if (strncmp(command, "SET_LOW ", 8U) == 0)
    {
        valueText = command + 8U;

        if (ParseFloatValue(valueText, &value) == 0U)
        {
            UartTransmitString("NACK INVALID_LOW\r\n");
            return;
        }

        taskENTER_CRITICAL();

        if (value < coolingHighTemp)
        {
            coolingLowTemp = value;
            taskEXIT_CRITICAL();

            (void)snprintf(
                response,
                sizeof(response),
                "ACK %s\r\n",
                command
            );
        }
        else
        {
            taskEXIT_CRITICAL();
            (void)snprintf(
                response,
                sizeof(response),
                "NACK INVALID_LOW\r\n"
            );
        }

        UartTransmitString(response);
        return;
    }

    /* SET_HIGH command. */
    if (strncmp(command, "SET_HIGH ", 9U) == 0)
    {
        valueText = command + 9U;

        if (ParseFloatValue(valueText, &value) == 0U)
        {
            UartTransmitString("NACK INVALID_HIGH\r\n");
            return;
        }

        taskENTER_CRITICAL();

        if (value > coolingLowTemp)
        {
            coolingHighTemp = value;
            taskEXIT_CRITICAL();

            (void)snprintf(
                response,
                sizeof(response),
                "ACK %s\r\n",
                command
            );
        }
        else
        {
            taskEXIT_CRITICAL();
            (void)snprintf(
                response,
                sizeof(response),
                "NACK INVALID_HIGH\r\n"
            );
        }

        UartTransmitString(response);
        return;
    }

    /* SET_SIM_CH command. */
    if (strncmp(command, "SET_SIM_CH ", 11U) == 0)
    {
        valueText = command + 11U;

        parsedChannel = strtoul(valueText, &endPointer, 10);

        if ((endPointer == valueText) ||
            ((*endPointer != ' ') && (*endPointer != '\t')))
        {
            UartTransmitString("NACK INVALID_SIM_VALUE\r\n");
            return;
        }

        if ((parsedChannel < 1U) || (parsedChannel > 3U))
        {
            UartTransmitString("NACK INVALID_SIM_VALUE\r\n");
            return;
        }

        channel = (unsigned int)parsedChannel;

        /* Skip spaces between channel and temperature. */
        while ((*endPointer == ' ') || (*endPointer == '\t'))
        {
            endPointer++;
        }

        if (ParseFloatValue(endPointer, &value) == 0U)
        {
            UartTransmitString("NACK INVALID_SIM_VALUE\r\n");
            return;
        }

        if (xSemaphoreTake(simInputMutex, pdMS_TO_TICKS(10U)) == pdTRUE)
        {
            simulatedInputs[channel - 1U] = value;
            xSemaphoreGive(simInputMutex);

            (void)snprintf(
                response,
                sizeof(response),
                "ACK %s\r\n",
                command
            );
        }
        else
        {
            (void)snprintf(response, sizeof(response), "NACK BUSY\r\n");
        }

        UartTransmitString(response);
        return;
    }

    /* Unknown command or invalid syntax. */
    UartTransmitString("NACK UNKNOWN_COMMAND\r\n");
}
/* =========================================================
 * UART emergency callback
 * Called from USART1_IRQHandler: keep this strictly bounded.
 * No RTOS API, mutex, formatting, or blocking operation is allowed here.
 * ========================================================= */

static void EmergencyResponseMeasurementInit(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0U;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

static void EmergencyResponseMeasurementStop(uint32 startCycles)
{
    uint32 elapsedCycles = (uint32)(DWT->CYCCNT - startCycles);

    emergencyResponseCycles = elapsedCycles;
    emergencyResponseTimeUs = elapsedCycles / (CPU_CLOCK_HZ / 1000000UL);
    emergencyResponseSamples++;

    if (elapsedCycles > EMERGENCY_DEADLINE_CYCLES)
    {
        emergencyDeadlineMisses++;
    }
}

static void UartEmergencyCallback(void)
{
    uint32 startCycles = DWT->CYCCNT;
    if (faultActive == 0U)
    {
        faultActive = 1U;
        uartEmergencyBookkeepingPending = 1U;
    }

    /* Assert emergency outputs immediately using atomic GPIO set registers. */
    GPIOB->BSRR = GPIO_PIN_5 | GPIO_PIN_4; /* Relay1 + buzzer */
    GPIOA->BSRR = GPIO_PIN_1;              /* Fault LED */


    /* Stop timing after urgent GPIO outputs have been asserted. */
    EmergencyResponseMeasurementStop(startCycles);
}

/* Runs in UartCommandTask context, not in interrupt context. */
static void UartEmergencyBookkeeping(void)
{
    taskENTER_CRITICAL();

    if (uartEmergencyBookkeepingPending != 0U)
    {
        uartEmergencyBookkeepingPending = 0U;
        telemetryState.faultCounter++;
        telemetryState.systemMode = SYSTEM_MODE_FAULT;
    }

    taskEXIT_CRITICAL();
}


/* =========================================================
 * Emergency Fault Handler
 * Called from UartCommandTask context, not from an ISR.
 * ========================================================= */

static void EmergencyFault(void)
{
    taskENTER_CRITICAL();

    /* Count only the first activation of the latched fault. */
    if (faultActive == 0U)
    {
        faultActive = 1U;
        telemetryState.faultCounter++;
    }

    telemetryState.systemMode = SYSTEM_MODE_FAULT;

    /* Emergency outputs. */
    Gpio_WritePin(GPIO_B, RELAY1_PIN, HIGH);
    Gpio_WritePin(PANDA_BUZZER_PORT, PANDA_BUZZER_PIN, HIGH);
    Gpio_WritePin(PANDA_RED2_PORT, PANDA_RED2_PIN, HIGH);

    taskEXIT_CRITICAL();
}

/* =========================================================
 * Clear a latched emergency fault
 *
 * Relay1 is intentionally NOT switched OFF here. ControlTask will
 * resume normal relay control and update it on its next 50ms release.
 * ========================================================= */

static uint8 ClearFault(void)
{
    taskENTER_CRITICAL();

    if (faultActive == 0U)
    {
        taskEXIT_CRITICAL();
        return 0U;
    }

    /* Preserve the counter if an ISR fault's deferred bookkeeping
     * has not yet been processed by UartCommandTask. */
    if (uartEmergencyBookkeepingPending != 0U)
    {
        uartEmergencyBookkeepingPending = 0U;
        telemetryState.faultCounter++;
    }

    faultActive = 0U;
    telemetryState.systemMode = SYSTEM_MODE_NORMAL;

    /* Clear alarm outputs. Relay1 remains ON until ControlTask
     * applies the current temperature-based control decision. */
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_4, GPIO_PIN_RESET); /* Buzzer */
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_1, GPIO_PIN_RESET); /* Fault LED */

    taskEXIT_CRITICAL();

    return 1U;
}

/* =========================================================
 * LCD Display Task
 * Period: 250ms
 * Line 1: mode and maximum temperature
 * Line 2: cooling demand and the channel that holds the maximum
 * ========================================================= */

static void LcdDisplayTask(void *argument)
{
    TemperatureSnapshot_t snapshot;
    SystemMode_t mode;
    float demand;
    char line1[17];
    char line2[17];

    (void)argument;

    Lcd_Init();

    for (;;)
    {
        /* Read latest snapshot without removing it from the queue. */
        if (xQueuePeek(snapshotQueue, &snapshot, 0U) == pdPASS)
        {
            taskENTER_CRITICAL();
            demand = telemetryState.coolingDemand;
            mode = telemetryState.systemMode;
            taskEXIT_CRITICAL();

            if ((snapshot.maxChannel != INVALID_CHANNEL) &&
                (snapshot.maxChannel < TEMP_CHANNELS_COUNT))
            {
                (void)snprintf(line1, sizeof(line1), "%-6s  MAX:%3dC",
                               (mode == SYSTEM_MODE_FAULT) ? "FAULT" : "NORMAL",
                               (int)snapshot.maxTemperature);
                (void)snprintf(line2, sizeof(line2), "DEMAND:%3u%%  CH%u",
                               (unsigned int)demand,
                               (unsigned int)snapshot.maxChannel);
            }
            else
            {
                (void)snprintf(line1, sizeof(line1), "%-6s  MAX: --C",
                               (mode == SYSTEM_MODE_FAULT) ? "FAULT" : "NORMAL");
                (void)snprintf(line2, sizeof(line2), "DEMAND:%3u%%  CH-",
                               (unsigned int)demand);
            }

            Lcd_SetCursor(0U, 0U);
            Lcd_WriteString(line1);

            Lcd_SetCursor(1U, 0U);
            Lcd_WriteString(line2);
        }

        vTaskDelay(pdMS_TO_TICKS(LCD_UPDATE_PERIOD_MS));
    }
}

/* =========================================================
 * GPIO EXTI Callback - Emergency Fault Button
 * Runs in interrupt context: do not call FreeRTOS APIs here.
 * ========================================================= */

void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin == FAULT_BUTTON_PIN)
    {
        uint32 startCycles = DWT->CYCCNT;

        /* Latch the fault so ControlTask cannot turn Relay1 OFF, and ask
         * UartCommandTask to update the mode and fault counter. */
        if (faultActive == 0U)
        {
            faultActive = 1U;
            uartEmergencyBookkeepingPending = 1U;
        }

        /* Emergency outputs must be asserted immediately. */
        HAL_GPIO_WritePin(GPIOB, GPIO_PIN_5, GPIO_PIN_SET); /* Relay1 */
        HAL_GPIO_WritePin(GPIOB, GPIO_PIN_4, GPIO_PIN_SET); /* Buzzer */
        HAL_GPIO_WritePin(GPIOA, GPIO_PIN_1, GPIO_PIN_SET); /* Fault LED */

        /* Stop timing after urgent outputs have been asserted. */
        EmergencyResponseMeasurementStop(startCycles);
    }
}

/* =========================================================
 * EXTI15_10 IRQ Handler - PB11 / SW1
 * Keep this in main.c because this project has no stm32f1xx_it.c.
 * ========================================================= */
void EXTI15_10_IRQHandler(void)
{
    HAL_GPIO_EXTI_IRQHandler(FAULT_BUTTON_PIN);
}

/* =========================================================
 * ADC Conversion Complete Callback
 * ========================================================= */

void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *hadc)
{
    BaseType_t higherPriorityTaskWoken = pdFALSE;

    if ((hadc->Instance == ADC1) && (acquisitionTaskHandle != NULL))
    {
        vTaskNotifyGiveFromISR(
            acquisitionTaskHandle,
            &higherPriorityTaskWoken
        );

        portYIELD_FROM_ISR(higherPriorityTaskWoken);
    }
}

/* =========================================================
 * Error Handler
 * ========================================================= */

static void Error_Handler(void)
{
    taskDISABLE_INTERRUPTS();

    for (;;)
    {
    }
}

/* =========================================================
 * FreeRTOS Hooks
 * ========================================================= */

void vApplicationMallocFailedHook(void)
{
    Error_Handler();
}

void vApplicationStackOverflowHook(
    TaskHandle_t task,
    char *taskName
)
{
    (void)task;
    (void)taskName;

    Error_Handler();
}