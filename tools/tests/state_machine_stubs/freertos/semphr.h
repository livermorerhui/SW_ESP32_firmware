#pragma once

// Host stand-in for a FreeRTOS recursive mutex, backed by std::recursive_mutex.
//
// g_fakeMutexDepth counts how deeply the mutex is held right now (all
// instances together). g_onFakeMutexReleased runs after the outermost release.
// The concurrency test uses both to model a higher-priority task that blocks
// on the lock and runs as soon as it is released.
#include <atomic>
#include <functional>
#include <mutex>

#include "freertos/FreeRTOS.h"

struct StaticSemaphore_t {
  std::recursive_mutex mutex;
};
typedef StaticSemaphore_t* SemaphoreHandle_t;

inline std::atomic<int> g_fakeMutexDepth{0};
inline std::function<void()> g_onFakeMutexReleased;

inline SemaphoreHandle_t xSemaphoreCreateRecursiveMutexStatic(StaticSemaphore_t* storage) {
  return storage;
}

inline BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t handle, TickType_t) {
  handle->mutex.lock();
  ++g_fakeMutexDepth;
  return pdTRUE;
}

inline BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t handle) {
  const int remaining = --g_fakeMutexDepth;
  handle->mutex.unlock();
  if (remaining == 0 && g_onFakeMutexReleased) g_onFakeMutexReleased();
  return pdTRUE;
}
