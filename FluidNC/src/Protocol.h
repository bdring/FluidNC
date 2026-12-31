// Copyright (c) 2011-2016 Sungeun K. Jeon for Gnea Research LLC
// Copyright (c) 2009-2011 Simen Svale Skogsrud
// Copyright (c) 2018 -	Bart Dring
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#pragma once

#include "State.h"

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "Config.h"
#include "Alarm.h"

// Line buffer size from the serial input stream to be executed.Also, governs the size of
// each of the startup blocks, as they are each stored as a string of this size.
//
// NOTE: Not a problem except for extreme cases, but the line buffer size can be too small
// and g-code blocks can get truncated. Officially, the g-code standards support up to 256
// characters. In future versions, this will be increased, when we know how much extra
// memory space we can invest into here or we re-write the g-code parser not to have this
// buffer.

const int LINE_BUFFER_SIZE = 256;

void protocol_reset();

void protocol_init();

// Starts the main loop. It handles all incoming characters from the serial port and executes
// them as they complete. It is also responsible for finishing the initialization procedures.
void protocol_main_loop();

// Checks and executes a realtime command at various stop points in main program
void protocol_execute_realtime();
void protocol_exec_rt_system();

// Executes the auto cycle feature, if enabled.
void protocol_auto_cycle_start();

// Block until all buffered steps are executed
void protocol_buffer_synchronize();

// Block until the spindle has reached the commanded state, while handling realtime
// commands.  Returns false if a reset or alarm ended the wait.
// Use this from GCode execution.  Event handlers must never wait.
bool protocol_wait_spindle();

// The same for use inside the suspend loop.  It does not nest another suspend.
// If for_restore is true, it also returns false if the safety door reopens.
bool protocol_wait_spindle_suspended(bool for_restore);

// Disables the stepper motors or schedules it to happen
void protocol_disable_steppers();
void protocol_cancel_disable_steppers();

void protocol_do_motion_cancel();

extern volatile bool rtCycleStop;

extern volatile bool runLimitLoop;

// Set by protocol_do_late_reset() (and similar) for polling_loop() to consume
// by aborting whatever job was running at the time. Job::nest() clears it
// when starting a fresh job stack, so a job that did not exist yet when the
// flag was raised - e.g. the after_reset macro that the same reset queues -
// does not inherit it (FluidNC issue #1861).
extern volatile const char* unwind_cause;

#include <map>
extern const std::map<ExecAlarm, const char*> AlarmNames;

const char* alarmString(ExecAlarm alarmNumber);

#include "Event.h"
enum AccessoryOverride {
    SpindleStopOvr = 1,
    FloodToggle    = 2,
    MistToggle     = 3,
};

extern const ArgEvent feedOverrideEvent;
extern const ArgEvent rapidOverrideEvent;
extern const ArgEvent spindleOverrideEvent;
extern const ArgEvent accessoryOverrideEvent;
extern const ArgEvent limitEvent;
extern const ArgEvent faultPinEvent;
extern const ArgEvent pinActiveEvent;
extern const ArgEvent pinInactiveEvent;

extern const ArgEvent reportStatusEvent;

extern const NoArgEvent safetyDoorEvent;
extern const NoArgEvent feedHoldEvent;
extern const NoArgEvent cycleStartEvent;
extern const NoArgEvent cycleStopEvent;
extern const NoArgEvent motionCancelEvent;
extern const NoArgEvent sleepEvent;
extern const NoArgEvent rtResetEvent;
extern const NoArgEvent debugEvent;
extern const NoArgEvent unhomedEvent;
extern const NoArgEvent startEvent;
extern const NoArgEvent restartEvent;
extern const NoArgEvent fullResetEvent;

extern const NoArgEvent runStartupLinesEvent;
extern const NoArgEvent homingButtonEvent;

// extern const NoArgEvent statusReportEvent;

extern QueueHandle_t event_queue;

extern bool pollingPaused;

struct EventItem {
    const Event* event;
    void*        arg;
};

void protocol_send_event(const Event*, void* arg = 0);
void protocol_handle_events();

void send_alarm(ExecAlarm alarm);
void send_alarm_from_ISR(ExecAlarm alarm);

inline void protocol_send_event(const Event* evt, uint32_t arg) {
    protocol_send_event(evt, reinterpret_cast<void*>(arg));
}

void protocol_send_event_from_ISR(const Event* evt, void* arg = 0);

void drain_messages();

// If called on the polling task (the message_queue drainer), dequeue and ship
// one queued log message immediately and return true; otherwise a no-op that
// returns false.  enqueue_log_message() uses this so a log burst from the
// polling task itself cannot block forever on a full queue.
bool poll_task_drain_one_message();

// Copy a line onto cmd_queue for protocol_main_loop to execute.  Returns false
// if the queue is full.  Called by execute_line() on the polling task.
class Channel;
bool cmd_queue_defer(const char* line, Channel& channel);

extern uint32_t heapLowWater;
extern uint32_t maxBlockLowWater;  // largest-free-block low-water; UINT_MAX where unavailable
