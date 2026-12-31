#pragma once

// Host stand-in for the FreeRTOS types SystemStateMachine uses.
#include <cstdint>

typedef int BaseType_t;
typedef uint32_t TickType_t;
#define pdTRUE 1
#define portMAX_DELAY 0xffffffffu
