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

/* =========================================================
 * Function Prototypes
 * ========================================================= */

static void App_Init(void);
static void MX_ADC1_Init(void);

static void AcquisitionTask(void *argument);
static void ControlTask(void *argument);
static void LcdDisplayTask(void *argument);
static void UartCommandTask(void *argument);

static void ProcessUartCommand(const char *command);
static void EmergencyFault(void);

static void Error_Handler(void);

static void FormatChannel(
    char *buffer,
    uint8 channel,
    uint8 validity,
    float temperature
);

/* =========================================================
 * Main
 * ========================================================= */

int main(void)
{
    HAL_Init();

    Rcc_Init();
    SystemCoreClockUpdate();

    Rcc_Enable(RCC_GPIOA);
    Rcc_Enable(RCC_GPIOB);

    /* Use all implemented priority bits for preemption. */
    NVIC_SetPriorityGrouping(0U);

    /* Initialize board buzzer pin and keep buzzer OFF. */
    Panda_DisableBuzzer();

    /* Initialize UART1: 9600 baud, 8 data bits, no parity, 1 stop bit. */
    Usart1_Init();

    /* Initialize ADC1 channel 0 on PA0. */
    MX_ADC1_Init();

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

    App_Init();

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

        /* Timestamp in FreeRTOS ticks. */
        snapshot.timestamp = (uint32)xTaskGetTickCount();

        /* Publish latest complete snapshot. */
        (void)xQueueOverwrite(snapshotQueue, &snapshot);

        /* Wait until next 10ms period. */
        vTaskDelayUntil(
            &lastWakeTime,
            pdMS_TO_TICKS(ACQUISITION_PERIOD_MS)
        );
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
                {SE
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

        vTaskDelayUntil(
            &lastWakeTime,
            pdMS_TO_TICKS(CONTROL_PERIOD_MS)
        );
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
        /* If bytes were lost, discard the partial command. */
        if (Usart1_GetAndClearRxOverflow() != 0U)
        {
            index = 0U;
            discardLine = 1U;
            Usart1_TransmitString("NACK RX_OVERFLOW\r\n");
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
                    Usart1_TransmitString("NACK COMMAND_TOO_LONG\r\n");
                }
            }
        }

        /* Bounded polling interval for command reception. */
        vTaskDelay(pdMS_TO_TICKS(1U));
    }
}

/* =========================================================
 * Command Parser
 * Supported:
 * SET_LOW <value>
 * SET_HIGH <value>
 * SET_SIM_CH <channel> <value>
 * INJECT_FAULT
 * ========================================================= */

static void ProcessUartCommand(const char *command)
{
    float value;
    unsigned int channel;
    char extra;
    char response[UART_COMMAND_BUFFER_SIZE + 16U];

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
        Usart1_TransmitString(response);
        return;
    }

    /* Change LOW threshold only if the new value remains below HIGH. */
    if (sscanf(command, "SET_LOW %f %c", &value, &extra) == 1)
    {
        taskENTER_CRITICAL();

        if ((value >= MIN_ALLOWED_TEMP) &&
            (value <= MAX_ALLOWED_TEMP) &&
            (value < coolingHighTemp))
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
            (void)snprintf(response, sizeof(response), "NACK INVALID_LOW\r\n");
        }

        Usart1_TransmitString(response);
        return;
    }

    /* Change HIGH threshold only if the new value remains above LOW. */
    if (sscanf(command, "SET_HIGH %f %c", &value, &extra) == 1)
    {
        taskENTER_CRITICAL();

        if ((value >= MIN_ALLOWED_TEMP) &&
            (value <= MAX_ALLOWED_TEMP) &&
            (value > coolingLowTemp))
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
            (void)snprintf(response, sizeof(response), "NACK INVALID_HIGH\r\n");
        }

        Usart1_TransmitString(response);
        return;
    }

    /* Change one of the simulated channels (valid channel numbers: 1-3). */
    if (sscanf(command, "SET_SIM_CH %u %f %c", &channel, &value, &extra) == 2)
    {
        if ((channel < 1U) ||
            (channel > 3U) ||
            !(value >= MIN_ALLOWED_TEMP && value <= MAX_ALLOWED_TEMP))
        {
            Usart1_TransmitString("NACK INVALID_SIM_VALUE\r\n");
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

        Usart1_TransmitString(response);
        return;
    }

    /* Unknown command, invalid syntax or extra arguments. */
    Usart1_TransmitString("NACK UNKNOWN_COMMAND\r\n");
}

/* =========================================================
 * Emergency Fault Handler
 * Called from UartCommandTask context, not from an ISR.
 * ========================================================= */

static void EmergencyFault(void)
{
    /*
     * Keep the fault latch and all emergency output commands together.
     * ControlTask uses a matching critical section around its relay write.
     */
    taskENTER_CRITICAL();

    faultActive = 1U;

    /* Command Relay1 ON. */
    Gpio_WritePin(GPIO_B, RELAY1_PIN, HIGH);

    /* Sound buzzer. */
    Gpio_WritePin(PANDA_BUZZER_PORT, PANDA_BUZZER_PIN, HIGH);

    /* Assert fault LED. */
    Gpio_WritePin(PANDA_RED2_PORT, PANDA_RED2_PIN, HIGH);

    taskEXIT_CRITICAL();
}

/* =========================================================
 * Format Channel
 * ========================================================= */

static void FormatChannel(
    char *buffer,
    uint8 channel,
    uint8 validity,
    float temperature
)
{
    if (validity != 0U)
    {
        (void)snprintf(
            buffer,
            8U,
            "%u:%3dC",
            (unsigned int)channel,
            (int)temperature
        );
    }
    else
    {
        (void)snprintf(
            buffer,
            8U,
            "%u: --C",
            (unsigned int)channel
        );
    }
}

/* =========================================================
 * LCD Display Task
 * Period: 250ms
 * ========================================================= */

static void LcdDisplayTask(void *argument)
{
    TemperatureSnapshot_t snapshot;

    char channel0[8];
    char channel1[8];
    char channel2[8];
    char channel3[8];

    char line1[17];
    char line2[17];

    (void)argument;

    Lcd_Init();

    for (;;)
    {
        /* Read latest snapshot without removing it from the queue. */
        if (xQueuePeek(snapshotQueue, &snapshot, 0U) == pdPASS)
        {
            FormatChannel(channel0, 0U, snapshot.validity[0], snapshot.temperature[0]);
            FormatChannel(channel1, 1U, snapshot.validity[1], snapshot.temperature[1]);
            FormatChannel(channel2, 2U, snapshot.validity[2], snapshot.temperature[2]);
            FormatChannel(channel3, 3U, snapshot.validity[3], snapshot.temperature[3]);

            (void)snprintf(line1, sizeof(line1), "%s %s", channel0, channel1);
            (void)snprintf(line2, sizeof(line2), "%s %s", channel2, channel3);

            Lcd_SetCursor(0U, 0U);
            Lcd_WriteString(line1);

            Lcd_SetCursor(1U, 0U);
            Lcd_WriteString(line2);
        }

        vTaskDelay(pdMS_TO_TICKS(LCD_UPDATE_PERIOD_MS));
    }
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
