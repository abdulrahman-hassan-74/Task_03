# Selected sources from the local FreeRTOS LTS release; no downloads required.
set(FREERTOS_KERNEL_DIR
        "${PROJECT_PATH}/FreeRTOSv202604.01/FreeRTOS-Kernel")

list(APPEND SOURCE_LIST
        "${FREERTOS_KERNEL_DIR}/croutine.c"
        "${FREERTOS_KERNEL_DIR}/event_groups.c"
        "${FREERTOS_KERNEL_DIR}/list.c"
        "${FREERTOS_KERNEL_DIR}/queue.c"
        "${FREERTOS_KERNEL_DIR}/stream_buffer.c"
        "${FREERTOS_KERNEL_DIR}/tasks.c"
        "${FREERTOS_KERNEL_DIR}/timers.c"
        "${FREERTOS_KERNEL_DIR}/portable/GCC/ARM_CM3/port.c"
        "${FREERTOS_KERNEL_DIR}/portable/MemMang/heap_1.c"
)

list(APPEND INCLUDE_LIST
        "${FREERTOS_KERNEL_DIR}/include"
        "${FREERTOS_KERNEL_DIR}/portable/GCC/ARM_CM3"
)
