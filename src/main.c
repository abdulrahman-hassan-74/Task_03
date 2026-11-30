
#include "Rcc.h"
#include "board.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "Usart.h"
#include "Thermal_ECU.h"

#include "stm32f1xx_hal.h"
#include "stm32f1xx_hal_adc.h"
#include "stm32f1xx_hal_adc_ex.h"


/* =========================================================
 * Configuration
 * ========================================================= */

#define ACQUISITION_PERIOD_MS       10U
#define ADC_TIMEOUT_MS              5U

#define ADC_MAX_VALUE               4095.0f
#define MAX_TEMPERATURE_C           100.0f

#define INVALID_CHANNEL             0xFFU


/* =========================================================
 * ADC Handle
 * ========================================================= */

ADC_HandleTypeDef hadc1;


/* =========================================================
 * Application Objects
 * ========================================================= */

static QueueHandle_t snapshotQueue;
static SemaphoreHandle_t simInputMutex;

static TaskHandle_t acquisitionTaskHandle = NULL;


/* Simulated channels: 1, 2 and 3 */

static float simulatedInputs[3] =
{
    30.0f,
    40.0f,
    50.0f
};


/* =========================================================
 * Function Prototypes
 * ========================================================= */

static void App_Init(void);
static void MX_ADC1_Init(void);
static void AcquisitionTask(void *argument);
static void Error_Handler(void);


/* =========================================================
 * Main
 * ========================================================= */

int main(void)
{
    /* Initialize HAL */
    HAL_Init();

    /* Initialize system clock */
    Rcc_Init();
    SystemCoreClockUpdate();

    /* Configure interrupt priority grouping */
    NVIC_SetPriorityGrouping(0U);

    /* Board initialization */
    Panda_DisableBuzzer();

    Rcc_Enable(RCC_GPIOA);

    /* Initialize ADC1 */
    MX_ADC1_Init();

    /* Initialize application objects and tasks */
    App_Init();

    /* Start FreeRTOS */
    vTaskStartScheduler();

    /* Scheduler should never return */
    for (;;)
    {
    }
}


/* =========================================================
 * ADC Initialization
 *
 * Configures ADC1 Channel 0 (PA0)
 * ========================================================= */

static void MX_ADC1_Init(void)
{
    ADC_ChannelConfTypeDef channelConfig = {0};

    /* Select ADC1 */
    hadc1.Instance = ADC1;

    /* ADC configuration */

    hadc1.Init.ScanConvMode = ADC_SCAN_DISABLE;

    hadc1.Init.ContinuousConvMode = DISABLE;

    hadc1.Init.DiscontinuousConvMode = DISABLE;

    hadc1.Init.ExternalTrigConv = ADC_SOFTWARE_START;

    hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;

    hadc1.Init.NbrOfConversion = 1U;


    /* Initialize ADC peripheral */

    if (HAL_ADC_Init(&hadc1) != HAL_OK)
    {
        Error_Handler();
    }


    /* Configure ADC Channel 0 */

    channelConfig.Channel = ADC_CHANNEL_0;

    channelConfig.Rank = ADC_REGULAR_RANK_1;

    channelConfig.SamplingTime = ADC_SAMPLETIME_55CYCLES_5;


    if (HAL_ADC_ConfigChannel(&hadc1, &channelConfig) != HAL_OK)
    {
        Error_Handler();
    }


    /* ADC Calibration */

    if (HAL_ADCEx_Calibration_Start(&hadc1) != HAL_OK)
    {
        Error_Handler();
    }
}


/* =========================================================
 * HAL ADC MSP Initialization
 *
 * Configures the hardware resources required by ADC1:
 * GPIOA clock, ADC1 clock, PA0 analog mode and NVIC.
 *
 * HAL_ADC_Init() calls this function automatically.
 * ========================================================= */

void HAL_ADC_MspInit(ADC_HandleTypeDef *hadc)
{
    GPIO_InitTypeDef GPIO_InitStruct = {0};

    if (hadc->Instance == ADC1)
    {
        /* Enable GPIOA clock */
        __HAL_RCC_GPIOA_CLK_ENABLE();

        /* Enable ADC1 clock */
        __HAL_RCC_ADC1_CLK_ENABLE();


        /* Configure PA0 as Analog Input */

        GPIO_InitStruct.Pin = GPIO_PIN_0;

        GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;

        HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);


        /* Configure ADC interrupt priority */
        NVIC_SetPriority(
            ADC1_2_IRQn,
            configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY
        );

        /* Enable ADC interrupt */
        NVIC_EnableIRQ(ADC1_2_IRQn);
    }
}


/* =========================================================
 * Application Initialization
 * ========================================================= */

static void App_Init(void)
{
    BaseType_t status;


    /* Create snapshot queue */

    snapshotQueue = xQueueCreate(
        1U,
        sizeof(TemperatureSnapshot_t)
    );

    if (snapshotQueue == NULL)
    {
        Error_Handler();
    }


    /* Create simulated inputs mutex */

    simInputMutex = xSemaphoreCreateMutex();

    if (simInputMutex == NULL)
    {
        Error_Handler();
    }


    /* Create Acquisition Task */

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
}


/* =========================================================
 * Acquisition Task
 *
 * Period: 10ms
 *
 * Channel 0: Physical ADC / Potentiometer
 * Channel 1: Simulated input
 * Channel 2: Simulated input
 * Channel 3: Simulated input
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

    /* Store task handle for ADC notification */
    acquisitionTaskHandle = xTaskGetCurrentTaskHandle();

    /* Initialize periodic reference */
    lastWakeTime = xTaskGetTickCount();


    for (;;)
    {
        TemperatureSnapshot_t snapshot = {0};

        uint32 adcValue;

        uint8 maxFound = 0U;


        /* -----------------------------------------
         * 1. Clear any previous pending notification
         * ----------------------------------------- */

        (void)ulTaskNotifyTake(pdTRUE, 0U);


        /* -----------------------------------------
         * 2. Start ADC conversion
         * ----------------------------------------- */

        if (HAL_ADC_Start_IT(&hadc1) == HAL_OK)
        {
            /* -----------------------------------------
             * 3. Wait for ADC conversion completion
             * ----------------------------------------- */

            if (ulTaskNotifyTake(
                    pdTRUE,
                    pdMS_TO_TICKS(ADC_TIMEOUT_MS)
                ) > 0U)
            {
                /* -----------------------------------------
                 * 4. Read ADC result
                 * ----------------------------------------- */

                adcValue = HAL_ADC_GetValue(&hadc1);


                /* -----------------------------------------
                 * 5. Convert ADC value to temperature
                 *
                 * ADC range: 0 - 4095
                 * Temperature: 0 - 100 C
                 * ----------------------------------------- */

                snapshot.temperature[0] =
                    ((float)adcValue / ADC_MAX_VALUE)
                    * MAX_TEMPERATURE_C;

                snapshot.validity[0] = 1U;
            }
            else
            {
                /* ADC conversion timeout */

                (void)HAL_ADC_Stop_IT(&hadc1);

                snapshot.validity[0] = 0U;
            }
        }
        else
        {
            /* ADC failed to start */

            snapshot.validity[0] = 0U;
        }


        /* -----------------------------------------
         * 6. Read simulated inputs
         * ----------------------------------------- */

        if (xSemaphoreTake(simInputMutex, 0U) == pdTRUE)
        {
            localInputs[0] = simulatedInputs[0];

            localInputs[1] = simulatedInputs[1];

            localInputs[2] = simulatedInputs[2];

            xSemaphoreGive(simInputMutex);
        }


        /* -----------------------------------------
         * 7. Update simulated channels 1, 2 and 3
         * ----------------------------------------- */

        for (uint8 i = 0U; i < 3U; i++)
        {
            snapshot.temperature[i + 1U] = localInputs[i];

            snapshot.validity[i + 1U] = 1U;
        }


        /* -----------------------------------------
         * 8. Calculate maximum valid temperature
         * ----------------------------------------- */

        snapshot.maxChannel = INVALID_CHANNEL;

        for (uint8 i = 0U; i < TEMP_CHANNELS_COUNT; i++)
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


        /* -----------------------------------------
         * 9. Set timestamp
         *
         * Unit: FreeRTOS ticks
         * ----------------------------------------- */

        snapshot.timestamp = (uint32)xTaskGetTickCount();


        /* -----------------------------------------
         * 10. Publish complete snapshot
         * ----------------------------------------- */

        (void)xQueueOverwrite(snapshotQueue, &snapshot);


        /* -----------------------------------------
         * 11. Wait for next 10ms release
         * ----------------------------------------- */

        vTaskDelayUntil(
            &lastWakeTime,
            pdMS_TO_TICKS(ACQUISITION_PERIOD_MS)
        );
    }
}


/* =========================================================
 * ADC Conversion Complete Callback
 *
 * Called automatically by HAL after ADC conversion.
 * ========================================================= */

void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *hadc)
{
    BaseType_t higherPriorityTaskWoken = pdFALSE;

    if ((hadc->Instance == ADC1) &&
        (acquisitionTaskHandle != NULL))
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
    char *taskName)
{
    (void)task;
    (void)taskName;

    Error_Handler();
}
