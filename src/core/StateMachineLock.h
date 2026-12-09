#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

// Serialises every public SystemStateMachine entry point.
//
// BleCtrl (priority 3) and LaserTask (priority 2) both call the state machine.
// Without a lock BleCtrl can run a whole call in the middle of a LaserTask
// call (docs/firmware_architecture.md §6.4). The mutex is recursive because a
// state-machine call can re-enter on the same task: public methods call each
// other, and a published SNAPSHOT event reads snapshot() synchronously.
//
// Lock order (deadlock rule): a task may hold LaserModule's
// profileTransitionMutex and then take this lock, never the reverse. While
// holding this lock the state machine only calls MeasurementFacts getters
// (MeasurementFactsMailbox, lock free; its publish() takes this lock), WaveControl (short critical sections) and the event sink
// (bounded queue timeout), none of which takes profileTransitionMutex.
class StateMachineLock {
 public:
  // Created in SystemStateMachine::begin(), before any other task exists.
  void create() {
    if (!handle_) handle_ = xSemaphoreCreateRecursiveMutexStatic(&storage_);
  }

  class Guard {
   public:
    explicit Guard(StateMachineLock& lock) : handle_(lock.handle_) {
      if (handle_) xSemaphoreTakeRecursive(handle_, portMAX_DELAY);
    }
    ~Guard() {
      if (handle_) xSemaphoreGiveRecursive(handle_);
    }
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;

   private:
    SemaphoreHandle_t handle_;
  };

 private:
  StaticSemaphore_t storage_{};
  SemaphoreHandle_t handle_ = nullptr;
};
