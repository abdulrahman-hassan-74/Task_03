set(INCLUDE_LIST ${INCLUDE_LIST}
        "${ARM_DIR}/arm-none-eabi/include"
        "${PROJECT_PATH}/STM32-base/startup"
        "${PROJECT_PATH}/STM32-base-STM32Cube/CMSIS/ARM/inc"
        "${PROJECT_PATH}/STM32-base-STM32Cube/CMSIS/${SERIES_FOLDER}/inc"
        "${PROJECT_PATH}/include"
        "${PROJECT_PATH}/Lib"
        "${PROJECT_PATH}/Drivers/Rcc"
        "${PROJECT_PATH}/Drivers/Gpio"
        "${PROJECT_PATH}/Drivers/Usart"
        "${PROJECT_PATH}/Drivers/LCD"
        "${PROJECT_PATH}/Drivers/Thermal_ECU"
        "${PROJECT_PATH}/Drivers/Temp_Filter"
        "${PROJECT_PATH}/Drivers/PWM"
        "${PROJECT_PATH}/BSP/Panda"
        "${PROJECT_PATH}/STM32-base-STM32Cube/HAL/STM32F1xx/inc"

)

if(USE_HAL)
    set(INCLUDE_LIST ${INCLUDE_LIST} "${PROJECT_PATH}/STM32-base-STM32Cube/HAL/${SERIES_FOLDER}/inc")
endif ()
