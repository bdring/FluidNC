// Copyright (c) 2011-2016 Sungeun K. Jeon for Gnea Research LLC
// Copyright (c) 2009-2011 Simen Svale Skogsrud
// Copyright (c) 2018 -	Bart Dring
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

/*
  Protocol.cpp - execution state machine
*/

#include "Protocol.h"
#include "Event.h"

#include <climits>      // UINT_MAX
#include <string_view>  // std::string_view (single-block line preview)

#include "Machine/MachineConfig.h"
#include "Machine/Homing.h"
#include "Report.h"               // report_feedback_message
#include "Limit.h"                // limits_get_state, soft_limit
#include "Planner.h"              // plan_get_current_block
#include "SettingsDefinitions.h"  // gcode_echo
#include "Machine/LimitPin.h"
#include "Job.h"
#include "Driver/restart.h"
#include "Driver/watchdog.h"
#include "Driver/heap.h"
#include "Driver/Console.h"  // Console
#include <cstdio>            // snprintf  // platform_max_free_block()

#include <cstring>  // strncpy
#include <memory>   // std::unique_ptr

volatile ExecAlarm lastAlarm;  // The most recent alarm code

volatile const char* unwind_cause = nullptr;

const std::map<ExecAlarm, const char*> AlarmNames = {
    { ExecAlarm::None, "None" },
    { ExecAlarm::HardLimit, "Hard Limit" },
    { ExecAlarm::SoftLimit, "Soft Limit" },
    { ExecAlarm::AbortCycle, "Abort Cycle" },
    { ExecAlarm::ProbeFailInitial, "Probe Fail Initial" },
    { ExecAlarm::ProbeFailContact, "Probe Fail Contact" },
    { ExecAlarm::HomingFailReset, "Homing Fail Reset" },
    { ExecAlarm::HomingFailDoor, "Homing Fail Door" },
    { ExecAlarm::HomingFailPulloff, "Homing Fail Pulloff" },
    { ExecAlarm::HomingFailApproach, "Homing Fail Approach" },
    { ExecAlarm::SpindleControl, "Spindle Control" },
    { ExecAlarm::StartupPin, "Input Pin Initially On" },
    { ExecAlarm::HomingAmbiguousSwitch, "Ambiguous Switch" },
    { ExecAlarm::HardStop, "Hard Stop" },
    { ExecAlarm::Unhomed, "Unhomed" },
    { ExecAlarm::Init, "Init" },
    { ExecAlarm::ExpanderReset, "Expander Reset" },
    { ExecAlarm::GCodeError, "GCode Error" },
    { ExecAlarm::ProbeHardLimit, "Probe Hard Limit" },
};

const char* alarmString(ExecAlarm alarmNumber) {
    auto it = AlarmNames.find(alarmNumber);
    return it == AlarmNames.end() ? NULL : it->second;
}

static volatile bool rtSafetyDoor;

volatile bool runLimitLoop;  // Interface to show_limits()

static void protocol_exec_rt_suspend();
static void protocol_do_safety_door();

// Spindle stop override control states.
struct SpindleStopBits {
    uint8_t enabled : 1;
    uint8_t initiate : 1;
    uint8_t restore : 1;
    uint8_t restoreCycle : 1;
};
union SpindleStop {
    uint8_t         value;
    SpindleStopBits bit;
};

static SpindleStop spindle_stop_ovr;

void protocol_reset() {
    probing                = false;
    soft_limit             = false;
    rtSafetyDoor           = false;
    spindle_stop_ovr.value = 0;
}

static int32_t idleEndTime = 0;

/*
  PRIMARY LOOP:
*/
static void request_safety_door() {
    rtSafetyDoor = true;
}

TaskHandle_t outputTask  = nullptr;
TaskHandle_t pollingTask = nullptr;

QueueHandle_t message_queue;

// Was 15 when a dedicated priority-2 task drained the queue preemptively.
// Now the polling task drains it once per pass, so a command that logs a
// burst before yielding needs room here or it self-throttles on
// enqueue_log_message()'s retry (up to ~250 ms).  128 * 16 B = 2 KB.
static constexpr UBaseType_t MESSAGE_QUEUE_DEPTH = 128;

// Ship one queued log message to its channel.  Runs on the polling task
// (drain_output() below) and, synchronously, from drain_messages().
static void process_one_message(LogMessage& message) {
    // print_msg() can throw - std::bad_alloc under heap exhaustion.  An
    // exception escaping the polling task's try block still unwinds the whole
    // pass; drop the message instead.  Own the queued string in a unique_ptr
    // so it is freed on every path (throw included), and always release the
    // ref so a closing channel can be reaped.
    std::unique_ptr<std::string> owned(message.isString ? static_cast<std::string*>(message.line) : nullptr);
    try {
        if (!message.channel->is_closing()) {
            const char* text = message.isString ? owned->c_str() : static_cast<const char*>(message.line);
            message.channel->print_msg(message.level, text);
        }
    } catch (...) {}
    message.channel->release_log_ref();
}

// Drain up to `max` queued log messages.  Non-blocking: the polling task
// calls this once per pass instead of a dedicated output task blocking on
// the queue.  Channel writes here are non-blocking too (WSChannel defers a
// full send queue to its pollLine()), so a wedged client cannot stall the
// polling loop.
static void drain_output(int max) {
    LogMessage message;
    for (int i = 0; i < max && xQueueReceive(message_queue, &message, 0) == pdTRUE; ++i) {
        process_one_message(message);
        feed_watchdog();
    }
}

// Flush all currently-queued messages.  From the polling task (the drainer)
// this runs inline; from any other task it waits for the polling task to
// drain, so channel writes stay on SUPPORT_TASK_CORE as before.
void drain_messages() {
    if (xTaskGetCurrentTaskHandle() == pollingTask) {
        LogMessage message;
        while (xQueueReceive(message_queue, &message, 0) == pdTRUE) {
            process_one_message(message);
            feed_watchdog();
        }
    } else {
        while (uxQueueMessagesWaiting(message_queue)) {
            vTaskDelay(1);
        }
    }
}

// Make room in message_queue from the one task that would otherwise deadlock
// waiting for it to drain: the polling task is the drainer, so if it fills the
// queue itself (a burst of log_* before it reaches drain_output()), a blocking
// xQueueSend would wait forever.  Ship one message inline and report success so
// the caller can retry.  A no-op (returns false) on every other task.
bool poll_task_drain_one_message() {
    if (xTaskGetCurrentTaskHandle() != pollingTask) {
        return false;
    }
    LogMessage message;
    if (xQueueReceive(message_queue, &message, 0) != pdTRUE) {
        return false;
    }
    process_one_message(message);
    return true;
}

// One line of input handed from the polling task (core 0, producer) to
// protocol_main_loop (core 1, consumer).  The line is copied into the queue
// item; xQueueSend/xQueueReceive supply the memory barrier that makes it safe
// to read on the other core.  Depth 1 keeps the strict one-line-in-flight flow
// control of the previous single-slot handoff.
struct LineItem {
    Channel* channel;  // source; holds a processing_ref until the line is acked
    char     line[Channel::maxLine];
};
static constexpr UBaseType_t CMD_QUEUE_DEPTH = 1;
// Job::rewind_current_line() assumes at most one line is in flight ahead of
// the job's line counter.
static_assert(CMD_QUEUE_DEPTH == 1, "rewind_current_line() assumes a single in-flight line");
QueueHandle_t                cmd_queue        = nullptr;

bool cmd_queue_defer(const char* line, Channel& channel) {
    LineItem item;
    item.channel = &channel;
    strncpy(item.line, line, Channel::maxLine - 1);
    item.line[Channel::maxLine - 1] = '\0';
    return xQueueSend(cmd_queue, &item, 0) == pdTRUE;
}

// Poll the registered serial-style channels for one line and route it through
// execute_line() on the polling task.  When no job runs this feeds cmd_queue;
// during a job it services interloper commands (run inline or rejected in
// execute_line, never queued), so they are not stuck behind a consumer that is
// blocked in the planner.
static void poll_input_channel() {
    char buf[Channel::maxLine];
    if (Channel* ch = pollChannels(buf)) {
        Error rc = execute_line(buf, *ch, AuthenticationLevel::LEVEL_GUEST, false);
        if (rc != Error::Deferred) {
            // Ran inline or was rejected - the polling task still holds the ref.
            ch->ack(rc);
            ch->release_processing_ref();
        }
    }
}

const uint32_t heapWarnThreshold = 15000;

uint32_t        heapLowWater           = UINT_MAX;
static uint32_t heapLowWaterReported   = UINT_MAX;
static uint32_t heapLowWaterReportTime = 0;

// Low-water mark of the largest contiguous free block, i.e. the biggest single
// allocation that would have succeeded.  Tracks fragmentation, which total-free
// low-water misses.  Stays UINT_MAX on platforms where platform_max_free_block()
// returns 0 (no API).
uint32_t maxBlockLowWater = UINT_MAX;

// Deliberately allocation-free.  This fires when the heap is nearly gone, and
// the normal logging path builds a std::string to do its work.  At the point
// where that allocation fails, the runtime cannot allocate the std::bad_alloc
// object either, so it calls std::terminate() outright and no catch block can
// intervene - the warning that you are about to run out of memory must not be
// the thing that finishes you off.  Straight to the console for the same
// reason: whatever is consuming the heap is often the network stack.
static void report_low_memory(uint32_t bytes) {
    char msg[48];
    int  len = snprintf(msg, sizeof(msg), "[MSG:WARN: Low memory: %u bytes]\n", static_cast<unsigned>(bytes));
    if (len > 0) {
        Console.write(reinterpret_cast<const uint8_t*>(msg), static_cast<size_t>(len));
    }
}

// Heap instrumentation.  Called from poll_once(), i.e. on SUPPORT_TASK_CORE,
// so none of it lands on the motion core: xPortGetFreeHeapSize() is a cheap
// counter read, but platform_max_free_block() walks the free list under the
// global heap spinlock, and none of these numbers are time-critical.  The
// low-water globals are written only here and read lock-free elsewhere ($heap,
// WebUI, status reports); a 32-bit load/store is atomic on both cores and a
// stale read only skews a diagnostic.
static void heap_monitor_poll() {
    // Total-free low-water: sampled every pass.  poll_once() runs at ~1 kHz
    // (its leading vTaskDelay(1)), cheap enough for a counter read and quick
    // enough to catch transient dips the throttled path below would miss.
    uint32_t freeHeap = xPortGetFreeHeapSize();
    if (freeHeap < heapLowWater) {
        heapLowWater = freeHeap;
    }

    // Largest-free-block low-water and the low-memory warning: the block walk
    // is the expensive part, so throttle to ~5 Hz.
    static uint32_t lastSlowSample = 0;
    if ((uint32_t)(getCpuTicks() - lastSlowSample) < (uint32_t)usToCpuTicks(200000)) {
        return;
    }
    lastSlowSample = getCpuTicks();

    if (size_t maxBlock = platform_max_free_block()) {
        if (maxBlock < maxBlockLowWater) {
            maxBlockLowWater = maxBlock;
        }
    }

    // Consider reporting when the minimum has not yet been reported and it is low enough.
    if (heapLowWater < heapLowWaterReported && heapLowWater < heapWarnThreshold) {
        // Report only if it has been a while since the last report or if the memory has
        // dropped significantly (2k bytes) since the last report.
        // This prevents a cycle where the reporting itself consumes some heap and triggers another
        // report, but the true minimum is reported eventually, and large drops are reported immediately.
        uint32_t ticksSinceReported = (getCpuTicks() - heapLowWaterReportTime);
        if ((heapLowWater < heapLowWaterReported - 2048) || (ticksSinceReported > (uint32_t)usToCpuTicks(200000))) {
            report_low_memory(heapLowWater);
            heapLowWaterReported   = heapLowWater;
            heapLowWaterReportTime = getCpuTicks();
        }
    }
}

bool pollingPaused = false;

// One pass of the polling loop.  Factored out of polling_loop() so that the
// whole pass can be wrapped in a try block; "continue" becomes "return".
static void poll_once() {

        // Poll the input sources waiting for a complete line to arrive
        /*feedLoopWDT(), */ vTaskDelay(1);
        report_watchdog_timeouts();
        // Polling is paused when xmodem is using a channel for binary upload
        if (pollingPaused) {
            // xmodem only pauses channel *input*; log output must keep moving
            // or every logging task backs up on a full message_queue for the
            // duration of the binary transfer.
            drain_output(MESSAGE_QUEUE_DEPTH);
            feed_watchdog();
            vTaskDelay(100);
            return;
        }

        // Polling without an argument checks for realtime characters
        // Polling with an argument both checks for realtime characters and
        // returns a line-oriented command if one is ready.
        pollChannels();

        // Ship queued log output (formerly the dedicated "output" task).
        drain_output(MESSAGE_QUEUE_DEPTH);

        for (auto const& module : Modules()) {
            module->poll();
            feed_watchdog();
        }

        heap_monitor_poll();

        // Checks unwind_cause against the job stack and aborts atomically
        // with it, so a nest() that concurrently starts a fresh job (and
        // clears the flag itself) can't be seen mid-transition and have its
        // brand-new job killed by a cause meant for whatever used to be on
        // the stack (FluidNC issue #1861).
        if (Job::consume_unwind_cause()) {
            return;
        }

        if (!Job::active()) {
            // No job: every line goes to cmd_queue.  Gate on queue room so a
            // slow consumer bounds read-ahead - the flow control the old
            // single slot gave.
            if (uxQueueSpacesAvailable(cmd_queue)) {
                poll_input_channel();
            }
        } else {
            if (state_is(State::Alarm) || state_is(State::ConfigAlarm) || state_is(State::Critical)) {
                log_debug("Unwinding from Alarm");
                Job::abort();
                return;
            }

            // Job channel has priority: feed it while cmd_queue has room, but
            // not while a line we already handed off is still in flight.
            // protocol_main_loop frees the cmd_queue slot on xQueueReceive,
            // before execute_line() runs, so a $sd/run that is about to nest a
            // child file has not nested it yet; reading the next line here - or
            // hitting EOF and unnesting - would pull the parent out from under
            // that pending nest.  The processing ref, held from just before the
            // handoff below until the consumer's ack, is the "line in flight"
            // signal; gating on it restores the barrier that the old
            // single-slot activeChannel handoff provided for free.
            char buf[Channel::maxLine];
            if (uxQueueSpacesAvailable(cmd_queue)) {
                if (Channel* channel = Job::channel(); channel && channel->pending_processing_refs() == 0) {
                    channel->setLineStartPosition(channel->position());
                    auto status = channel->pollLine(buf);
                    switch (status) {
                        case Error::Ok:
                            // From the job channel, so execute_line() defers it.
                            // Hold a processing_ref from here to the consumer's ack.
                            if (channel->try_acquire_processing_ref()) {
                                if (execute_line(buf, *channel, AuthenticationLevel::LEVEL_GUEST, false) != Error::Deferred) {
                                    channel->release_processing_ref();  // not queued after all
                                }
                            }
                            break;
                        case Error::NoData:
                            break;
                        case Error::Eof:
                            if (Job::take_autorestore()) {
                                // M73 was used in this job, so restore the
                                // modal state it saved, as the job's own last
                                // line and therefore at its call level.  The
                                // channel stays at EOF, so the next pass,
                                // once this line is acked, unnests the job.
                                char m72[] = "M72";
                                if (channel->try_acquire_processing_ref()) {
                                    if (execute_line(m72, *channel, AuthenticationLevel::LEVEL_GUEST, false) != Error::Deferred) {
                                        channel->release_processing_ref();  // not queued after all
                                    }
                                }
                                break;
                            }
                            notifyf("Job done", "%s job sent", channel->name());
                            log_debug(channel->name() << " job sent");
                            Job::unnest();
                            break;
                        default: {
                            Channel* ldr = Job::leader_channel();
                            if (ldr) {
                                log_error_to(*ldr,
                                             static_cast<int>(status) << " (" << errorString(status) << ") in "
                                                                      << channel->name() << " at line " << channel->lineNumber());
                            }
                            Job::abort(status);
                            break;
                        }
                    }
                }
            }

            // Also service the other channels every pass, so interloper reads
            // and rejections happen promptly.  execute_line() runs or rejects
            // them on this task; they never enter cmd_queue, so no queue gate.
            poll_input_channel();
        }

        // Ship anything an inline command just produced, this pass rather than
        // next.
        drain_output(MESSAGE_QUEUE_DEPTH);
    }

// Reporting allocates, so if the heap is what failed this can throw again.
// Swallow that too - an exception escaping the polling task is fatal.
static void report_poll_exception(const char* what) {
    try {
        log_error("Polling error: " << what << ", free heap " << xPortGetFreeHeapSize());
    } catch (...) {}
}

// A job must survive a transient failure in the IO machinery.  Losing WiFi can
// squeeze the heap hard enough that an ordinary std::string allocation throws
// std::bad_alloc, and an exception escaping a raw FreeRTOS task calls
// std::terminate(), which panics the controller and kills the job with it.
// Catch here instead and take another pass; motion planning and stepping do
// not allocate, so the job keeps running.
void polling_loop(void* unused) {
    add_watchdog_to_task();
    for (;;) {
        if (should_exit()) {
            break;
        }
        try {
            poll_once();
        } catch (const std::exception& ex) {
            report_poll_exception(ex.what());
            feed_watchdog();
            vTaskDelay(1);
        } catch (...) {
            report_poll_exception("unknown exception");
            feed_watchdog();
            vTaskDelay(1);
        }
    }
}

void stop_polling() {
    if (pollingTask) {
        vTaskSuspend(pollingTask);
    }
}

void start_polling() {
    if (pollingTask) {
        vTaskResume(pollingTask);
    } else {
        xTaskCreateAffinitySet(polling_loop,      // task
                                "poller",          // name for task
                                8192,              // size of task stack
                                0,                 // parameters
                                1,                 // priority
                                (1 << SUPPORT_TASK_CORE),  // affinity mask
                                &pollingTask       // task handle
        );
        // The polling task also drains message_queue (see drain_output()).
        // outputTask must stay non-null so Channel::sendLine() enqueues
        // instead of printing inline in the producer's context.
        outputTask = pollingTask;
    }
}

static void alarm_msg(ExecAlarm alarm_code) {
    log_info_to(allChannels, "ALARM: " << alarmString(alarm_code));
    log_stream(allChannels, "ALARM:" << static_cast<int>(alarm_code));
    delay_ms(500);  // Force delay to ensure message clears serial write buffer.
}

void protocol_main_loop() {
    add_watchdog_to_task();
    start_polling();

    // ---------------------------------------------------------------------------------
    // Primary loop! Upon a system abort, this exits back to main() to reset the system.
    // This is also where the system idles while waiting for something to do.
    // ---------------------------------------------------------------------------------
    for (;; vTaskDelay(1)) {
        if (should_exit()) {
            break;
        }
        // A line collected by the polling task.  xQueueReceive supplies the
        // barrier that makes item.line fully visible here.
        LineItem item;
        if (xQueueReceive(cmd_queue, &item, 0)) {
            Channel* channel = item.channel;
            if (channel->is_closing()) {
                // No ack() -- the channel is on its way out -- but still
                // clear its pending-ack gate: the ref release just below is
                // what actually lets it be reaped, so nothing else will ever
                // ack this line for it (see Channel::_pending_ack).
                channel->clear_pending_ack();
                channel->release_processing_ref();
            } else {
                if (gcode_echo->get()) {
                    report_echo_line_received(item.line, allChannels);
                }

                Channel* ldr         = Job::leader_channel();
                Channel* out_channel = ldr ? ldr : channel;

                // Single-step mode: pause before each job line exactly like an inferred
                // M0 ahead of that line, reporting a preview of what will run next. The
                // line is only executed once a cycle start releases the hold.
                //
                // Job::at_stop_line() reuses this same pre-dispatch pause for a
                // persistent, debugger-style breakpoint, regardless of single_block_pin
                // -- see $Breakpoint/Set/Clear/List (ProcessSettings.cpp) and
                // Job::breakpoints() (Job.h). It's a live check against whatever job is
                // currently on top of the stack, not a value snapshotted at nest() time,
                // so setting or clearing a breakpoint takes effect immediately even on a
                // file that's already running. Preceded by $C, a breakpoint stops a
                // check-mode dry run at the target line with gc_state reconstructed as
                // of that line; without $C first, it stops a normal run there instead.
                // The check below therefore also fires while in CheckMode, which the
                // plain single-block case does not. A breakpoint stays armed after being
                // hit, firing again on every later visit to that line (e.g. inside a
                // WHILE loop) until explicitly cleared.
                if ((config->_control->_singleBlockPin.get() || Job::at_stop_line()) && Job::active() && !sys.abort()) {
                    protocol_buffer_synchronize();  // Finish all remaining buffered motion before pausing.

                    // protocol_buffer_synchronize() pumps realtime commands, during which the
                    // polling task can Job::abort() (Alarm/Critical/unwind_cause) and empty the
                    // job stack, or nest/unnest something -- so re-fetch both jc and atStopLine
                    // fresh afterward rather than trusting the outer condition's now-stale
                    // values. jc->lineNumber() still matches item.line because CMD_QUEUE_DEPTH
                    // == 1 and poll_once() will not read another job line while our
                    // processing_ref is held -- exactly one job line is ever in flight; a
                    // deeper queue would let that skew.
                    Channel* jc         = Job::channel();
                    bool     atStopLine = jc && Job::at_stop_line();
                    if (jc && (!state_is(State::CheckMode) || atStopLine)) {
                        if (atStopLine) {
                            bool wasDryRun = state_is(State::CheckMode);
                            log_info("Job reached line " << jc->lineNumber());
                            // Only a check-mode dry run needs to be kicked out of CheckMode
                            // here; a future breakpoint on a normal (non-check-mode) job would
                            // already be in Cycle, and forcing Idle then would be wrong.
                            if (wasDryRun) {
                                set_state(State::Idle);

                                // A dry run may have a restart_macro configured, to move into
                                // position and re-establish spindle/coolant state (using
                                // #<_target_x/y/z>, #<_spindle_cw>, #<_rpm>, #<_flood>, #<_mist>,
                                // which reflect gc_state as reconstructed by the dry run) before
                                // resuming the file for real -- see Machine/Macros.cpp. Same
                                // shape as Spindle's m6_macro: typically just a delegating line
                                // like "$SD/Run=restart.nc", since a real restart sequence needs
                                // real conditionals, (PRINT ...), and its own explicit M0 pauses
                                // that don't fit in one config-file line. It runs in normal (not
                                // single block) mode; single block mode (below) is switched on
                                // only once it finishes and control returns here.
                                if (!config->_macros->_restart_macro.get().empty()) {
                                    // The breakpoint stays armed (it's never auto-cleared -- see
                                    // Job::at_stop_line() above) so re-reaching this line once the
                                    // macro unnests re-triggers this same handler, this time with
                                    // wasDryRun false, falling through to the plain single-block
                                    // pause below. Rewind first, so the line reads correctly again
                                    // once the macro unnests back to it; item.line (this file's
                                    // line, just rewound) must not run this pass -- the macro's own
                                    // first line is polled and dispatched fresh next pass instead.
                                    Job::rewind_current_line();
                                    config->_macros->_restart_macro.run(out_channel);
                                    channel->release_processing_ref();
                                    continue;
                                }
                            }
                            if (!config->_control->_singleBlockPin.get()) {
                                protocol_send_event(&pinActiveEvent, &config->_control->_singleBlockPin);
                            }
                        }
                        std::string_view preview(item.line);
                        bool             truncated = preview.size() > 20;
                        if (truncated) {
                            preview = preview.substr(0, 20);
                        }
                        log_info("Step " << jc->name() << ":" << jc->lineNumber() << " " << preview << (truncated ? "..." : ""));

                        // protocol_execute_realtime() processes the feedhold event and then, because
                        // the resulting suspend state is non-zero, blocks inside
                        // protocol_exec_rt_suspend() until a cycle start clears it. So this call is
                        // itself the wait for resume; nothing further is needed after it.
                        //
                        // protocol_exec_rt_suspend()'s wait loop also returns as soon as sys.abort()
                        // is set, without clearing suspend -- that's the normal path for a reset
                        // while paused here, not just a resume. Without the sys.abort() check below,
                        // a reset issued while waiting would still fall through to execute_line() and
                        // run the very line the reset was meant to discard.
                        protocol_send_event(&feedHoldEvent);
                        protocol_execute_realtime();
                        if (sys.abort()) {
                            // Must "continue", not fall through: reaching execute_line() below
                            // would run item.line, the very line this reset should discard.
                            // The trade-off is that the loop-bottom "sys.set_abort(false)" is
                            // skipped this pass, so abort stays set one extra iteration (~1ms)
                            // versus the normal post-execute_line abort path. Harmless here --
                            // should_exit() is constant-false on ESP32 and the planner is
                            // already flushed -- and it clears on the next pass.
                            channel->release_processing_ref();
                            continue;
                        }
                    }
                }

                // Job::dispatch_channel, not out_channel (which execute_line()
                // itself is called with, and may be the job leader instead of
                // `channel` -- see its declaration), is what a deferred ack
                // started by this line must target: it is `channel` that
                // holds the processing ref this dispatch will skip releasing
                // below on Error::Deferred.
                Job::dispatch_channel = channel;
                Error status_code     = execute_line(item.line, *out_channel, AuthenticationLevel::LEVEL_GUEST, true);
                Job::dispatch_channel = nullptr;

                // Error::Deferred means the line started a job (M6's
                // tool-change macro, $SD/Run, $LocalFS/Run) whose completion
                // -- not this dispatch -- owns the ack; see Job::nest()'s
                // ack_channel argument and FluidNC issue #1862. Hold this
                // LineItem's processing ref until then, same as the other
                // Error::Deferred producers in this file.
                if (status_code != Error::Deferred) {
                    // If the line was aborted, avoid writing a stale reply
                    // to the channel mid-teardown -- but still clear its
                    // pending-ack gate (Channel::_pending_ack), or it would
                    // never accept another line: nothing else is going to
                    // ack this one now.
                    if (!sys.abort()) {
                        channel->ack(status_code);
                    } else {
                        channel->clear_pending_ack();
                    }
                    channel->release_processing_ref();
                }
            }
        }

        // Auto-cycle start any queued moves.
        protocol_auto_cycle_start();
        protocol_execute_realtime();  // Runtime command check point.
        sys.process_changes();

        if (sys.abort()) {
            sys.set_abort(false);
        }

        // check to see if we should disable the stepper drivers
        // If idleEndTime is 0, no disable is pending.

        // "(ticks() - EndTime) > 0" is a twos-complement arithmetic trick
        // for avoiding problems when the number space wraps around from
        // negative to positive or vice-versa.  It always works if EndTime
        // is set to "timer() + N" where N is less than half the number
        // space.  Using "timer() > EndTime" fails across the positive to
        // negative transition using signed comparison, and across the
        // negative to positive transition using unsigned.

        if (idleEndTime && (getCpuTicks() - idleEndTime) > 0) {
            idleEndTime = 0;  //
            Axes::set_disable(true, false);
        }
    }
    return; /* Never reached */
}

// Block until all buffered steps are executed or in a cycle state. Works with feed hold
// during a synchronize call, if it should happen. Also, waits for clean cycle end.
void protocol_buffer_synchronize() {
    do {
        // Restart motion if there are blocks in the planner queue
        protocol_auto_cycle_start();
        protocol_execute_realtime();  // Check and execute run-time commands
        if (sys.abort()) {
            return;  // Check for system abort
        }
    } while (plan_get_current_block() || state_is(State::Cycle));
}

// Auto-cycle start triggers when there is a motion ready to execute and if the main program is not
// actively parsing commands.
// NOTE: This function is called from the main loop, buffer sync, and mc_move_motors() only and executes
// when one of these conditions exist respectively: There are no more blocks sent (i.e. streaming// is finished, single commands), a command that needs to wait for the motions in the buffer to
// execute calls a buffer sync, or the planner buffer is full and ready to go.
void protocol_auto_cycle_start() {
    if (plan_get_current_block() != NULL && !state_is(State::Cycle) && !state_is(State::Hold)) {  // Check if there are any blocks in the buffer.
        protocol_send_event(&cycleStartEvent);                                                    // If so, execute them
    }
}

// This function is the general interface to the real-time command execution system. It is called
// from various check points in the main program, primarily where there may be a while loop waiting
// for a buffer to clear space or any point where the execution time from the last check point may
// be more than a fraction of a second. This is a way to execute realtime commands asynchronously
// (aka multitasking) with g-code parsing and planning functions. This function also serves
// as an interface for the interrupts to set the system realtime flags, where only the main program
// handles them, removing the need to define more computationally-expensive volatile variables. This
// also provides a controlled way to execute certain tasks without having two or more instances of
// the same task, such as the planner recalculating the buffer upon a feedhold or overrides.
// NOTE: The sys_rt_exec_state.bit variable flags are set by any process, step or serial interrupts, pinouts,
// limit switches, or the main program.
void protocol_execute_realtime() {
    protocol_exec_rt_system();
    if (sys.suspend().value) {
        protocol_exec_rt_suspend();
    }
}

static void protocol_run_startup_lines() {
    config->_macros->_startup_line0.run(&allChannels);
    config->_macros->_startup_line1.run(&allChannels);
}

static void protocol_do_start_homing() {
    Machine::Homing::run_cycles(Machine::Homing::AllCycles);
}

static void protocol_do_soft_restart() {
#if SUPPORT_LISTENERS
    auto listeners = Listeners::SysListenerFactory::objects();
    for (auto l : listeners) {
        l->beforeVariableReset();
    }
#endif

    // Reset primary systems.
    system_reset();
    protocol_reset();
    gc_init();  // Set g-code parser to default state
    // Spindle should be set either by the configuration
    // or by the post-configuration fixup, but we test
    // it anyway just for safety.  We want to avoid any
    // possibility of crashing at this point.

    plan_reset();  // Clear block buffer and planner variables

    if (!state_is(State::ConfigAlarm)) {
        if (spindle) {
            spindle->stop();
            gc_ovr_changed();
        }
        Stepper::reset();  // Clear stepper subsystem variables
    }

    // Sync cleared gcode and planner positions to current system position.
    plan_sync_position();
    gc_sync_position();
    allChannels.flushRx();
    report_init_message(allChannels);
    mc_init();

#if SUPPORT_LISTENERS
    for (auto l : listeners) {
        l->afterVariableReset();
    }
#endif

    // Check for and report alarm state after a reset, error, or an initial power up.
    // NOTE: Sleep mode disables the stepper drivers and position can't be guaranteed.
    // Re-initialize the sleep state as an ALARM mode to ensure user homes or acknowledges.
    if (state_is(State::ConfigAlarm)) {
        report_error_message(Message::ConfigAlarmLock);
        return;
    }

    // The door input reports only changes, so a door that stayed open
    // across the reset would go unnoticed.  Check its level here, before
    // the after_reset macro can start anything.
    if (state_is(State::Idle) && config->_control->safety_door_ajar()) {
        protocol_do_safety_door();
    }

    if (state_is(State::Idle)) {
        config->_macros->_after_reset.run(&allChannels);
    }
}

static void protocol_do_start() {
    report_recompute_pin_string();
    if (report_pin_string.length()) {
        log_warn("Input pin(s) active on startup:" << report_pin_string);
    }

    protocol_send_event(&restartEvent);
    if (!state_is(State::Starting)) {
        return;
    }
    set_state(State::Critical);

    if (FORCE_INITIALIZATION_ALARM) {
        // Force ALARM state upon a power-cycle or hard reset.
        send_alarm(ExecAlarm::Init);
        return;
    }
    Homing::set_all_axes_unhomed();
    if (Homing::unhomed_axes()) {
        // If there is an axis with homing configured, enter Alarm state on startup
        send_alarm(ExecAlarm::Unhomed);
    } else {
        set_state(State::Idle);
    }
    protocol_send_event(&runStartupLinesEvent);
}

static void protocol_do_alarm(void* alarmVoid) {
    lastAlarm = (ExecAlarm)((int)(intptr_t)alarmVoid);
    if (spindle->_off_on_alarm) {
        spindle->stop();
    }
    // It is important to do set_state() before alarm_msg() because the
    // latter can cause a task switch that can introduce a race condition
    // whereby polling_loop() does not see the state change.
    if (lastAlarm == ExecAlarm::ExpanderReset) {
        set_state(State::Critical);  // Set system alarm state
        alarm_msg(lastAlarm);
        report_error_message(Message::MustReboot);
        return;
    }
    if (lastAlarm == ExecAlarm::HardLimit || lastAlarm == ExecAlarm::HardStop) {
        protocol_disable_steppers();
        Homing::set_all_axes_unhomed();
        set_state(State::Critical);  // Set system alarm state
        alarm_msg(lastAlarm);
        report_error_message(Message::CriticalEvent);
        return;
    }
    if (lastAlarm == ExecAlarm::SoftLimit) {
        set_state(State::Critical);  // Set system alarm state
        alarm_msg(lastAlarm);
        report_error_message(Message::CriticalEvent);
        return;
    }
    set_state(State::Alarm);
    alarm_msg(lastAlarm);
}

static void protocol_start_holding() {
    if (!(sys.suspend().bit.motionCancel || sys.suspend().bit.jogCancel)) {  // Block, if already holding.
        sys.step_control = {};
        Stepper::update_plan_block_parameters();
        sys.step_control.executeHold = true;  // Initiate suspend state with active flag.
    }
}

static void protocol_cancel_jogging() {
    if (!(sys.suspend().bit.motionCancel || sys.suspend().bit.jogCancel)) {  // Block, if already holding.
        sys.step_control = {};
        Stepper::update_plan_block_parameters();
        sys.step_control.executeHold = true;  // Initiate suspend state with active flag.
        auto suspend                 = sys.suspend();
        suspend.bit.jogCancel        = true;
        sys.set_suspend(suspend);
    }
}

static void protocol_hold_complete() {
    auto suspend             = sys.suspend();
    suspend.value            = 0;
    suspend.bit.holdComplete = true;
    sys.set_suspend(suspend);
}

void protocol_do_motion_cancel() {
    // log_debug("protocol_do_motion_cancel " << state_name());
    // Execute and flag a motion cancel with deceleration and return to idle. Used primarily by probing cycle
    // to halt and cancel the remainder of the motion.

    // MOTION_CANCEL only occurs during a CYCLE, but a HOLD and SAFETY_DOOR may have been initiated
    // beforehand. Motion cancel affects only a single planner block motion, while jog cancel
    // will handle and clear multiple planner block motions.
    switch (sys.state()) {
        case State::Alarm:
        case State::ConfigAlarm:
        case State::CheckMode:
            return;  // Do not set motionCancel

        case State::Idle:
            protocol_hold_complete();
            break;

        case State::Cycle:
            protocol_start_holding();
            break;

        case State::Jog:
            protocol_cancel_jogging();
            // When jogging, we do not set motionCancel, hence return not break
            return;

        case State::Homing:
            // XXX maybe motion cancel should stop homing
        case State::Sleep:
        case State::Hold:
        case State::SafetyDoor:
            break;

        default:
            break;
    }

    auto suspend             = sys.suspend();
    suspend.bit.motionCancel = true;
    sys.set_suspend(suspend);
}

static void protocol_do_feedhold() {
    if (runLimitLoop) {
        runLimitLoop = false;  // Hack to stop show_limits()
        return;
    }
    // log_debug("protocol_do_feedhold " << state_name());
    // Execute a feed hold with deceleration, if required. Then, suspend system.
    switch (sys.state()) {
        case State::ConfigAlarm:
        case State::Alarm:
        case State::CheckMode:
        case State::SafetyDoor:
        case State::Sleep:
            return;  // Do not change the state to Hold

        case State::Homing:
            // XXX maybe feedhold should stop homing
            log_info("Feedhold ignored while homing; use Reset instead");
            return;
        case State::Hold:
            break;

        case State::Idle:
            protocol_hold_complete();
            break;

        case State::Cycle:
            protocol_start_holding();
            break;

        case State::Jog:
            protocol_cancel_jogging();
            return;  // Do not change the state to Hold

        default:
            break;
    }
    set_state(State::Hold);
}

static void protocol_do_safety_door() {
    // log_debug("protocol_do_safety_door " << int(sys.state()));
    // Execute a safety door stop with a feed hold and disable spindle/coolant.
    // NOTE: Safety door differs from feed holds by stopping everything no matter state, disables powered
    // devices (spindle/coolant), and blocks resuming until switch is re-engaged.

    report_feedback_message(Message::SafetyDoorAjar);
    switch (sys.state()) {
        case State::ConfigAlarm:
            return;
        case State::Alarm:
        case State::CheckMode:
        case State::Sleep:
            rtSafetyDoor = false;
            return;  // Do not change the state to SafetyDoor

        case State::Hold:
            break;
        case State::Homing:
            Machine::Homing::fail(ExecAlarm::HomingFailDoor);
            break;
        case State::SafetyDoor:
            if (!sys.suspend().bit.jogCancel && sys.suspend().bit.initiateRestore) {  // Actively restoring
                // Set hold and reset appropriate control flags to restart parking sequence.
                if (sys.step_control.executeSysMotion) {
                    Stepper::update_plan_block_parameters();  // Notify stepper module to recompute for hold deceleration.
                    sys.step_control                  = {};
                    sys.step_control.executeHold      = true;
                    sys.step_control.executeSysMotion = true;

                    auto suspend             = sys.suspend();
                    suspend.bit.holdComplete = false;
                    sys.set_suspend(suspend);
                }  // else NO_MOTION is active.

                {
                    auto suspend                = sys.suspend();
                    suspend.bit.retractComplete = false;
                    suspend.bit.initiateRestore = false;
                    suspend.bit.restoreComplete = false;
                    suspend.bit.restartRetract  = true;
                    sys.set_suspend(suspend);
                }
            }
            break;
        case State::Idle:
            protocol_hold_complete();
            break;
        case State::Cycle:
            protocol_start_holding();
            break;
        case State::Jog:
            protocol_cancel_jogging();
            break;

        default:  // Held, Critical
            break;
    }
    if (!sys.suspend().bit.jogCancel) {
        // If jogging, leave the safety door event pending until the jog cancel completes
        rtSafetyDoor = false;
        set_state(State::SafetyDoor);
    }
    // NOTE: This flag doesn't change when the door closes, unlike sys.state. Ensures any parking motions
    // are executed if the door switch closes and the state returns to HOLD.
    {
        auto suspend               = sys.suspend();
        suspend.bit.safetyDoorAjar = true;
        sys.set_suspend(suspend);
    }
}

static void protocol_do_sleep() {
    // log_debug("protocol_do_sleep " << state_name());
    switch (sys.state()) {
        case State::ConfigAlarm:
        case State::Alarm: {
            auto suspend                = sys.suspend();
            suspend.bit.retractComplete = true;
            suspend.bit.holdComplete    = true;
            sys.set_suspend(suspend);
            break;
        }

        case State::Idle:
            protocol_hold_complete();
            break;

        case State::Cycle:
        case State::Jog:
            protocol_start_holding();
            // Unlike other hold events, sleep does not set jogCancel
            break;

        case State::CheckMode:
        case State::Sleep:
        case State::Hold:
        case State::Homing:
        case State::SafetyDoor:
            break;

        default:
            break;
    }
    set_state(State::Sleep);
}

void protocol_cancel_disable_steppers() {
    // Cancel any pending stepper disable.
    idleEndTime = 0;
}

static void protocol_do_initiate_cycle() {
    // log_debug("protocol_do_initiate_cycle " << state_name());
    // Start cycle only if queued motions exist in planner buffer and the motion is not canceled.
    sys.step_control = {};  // Restore step control to normal operation
    plan_block_t* pb;
    if ((pb = plan_get_current_block()) && !sys.suspend().bit.motionCancel) {
        auto suspend  = sys.suspend();
        suspend.value = 0;  // Break suspend state.
        sys.set_suspend(suspend);
        set_state(pb->is_jog ? State::Jog : State::Cycle);
        Stepper::prep_buffer();  // Initialize step segment buffer before beginning cycle.
        Stepper::wake_up();
    } else {  // Otherwise, do nothing. Set and resume IDLE state.
        auto suspend  = sys.suspend();
        suspend.value = 0;  // Break suspend state.
        sys.set_suspend(suspend);
        set_state(State::Idle);
    }
}
static void protocol_initiate_homing_cycle() {
    // log_debug("protocol_initiate_homing_cycle " << state_name());
    sys.step_control = {};  // Restore step control to normal operation
    auto suspend     = sys.suspend();
    suspend.value    = 0;  // Break suspend state.
    sys.set_suspend(suspend);
    sys.step_control.executeSysMotion = true;  // Set to execute homing motion and clear existing flags.
    Stepper::prep_buffer();                    // Initialize step segment buffer before beginning cycle.
    Stepper::wake_up();
}

static void protocol_do_cycle_start() {
    // log_debug("protocol_do_cycle_start " << state_name());
    // Execute a cycle start by starting the stepper interrupt to begin executing the blocks in queue.

    // Resume door state when parking motion has retracted and door has been closed.
    switch (sys.state()) {
        case State::SafetyDoor:
            if (!sys.suspend().bit.safetyDoorAjar) {
                if (sys.suspend().bit.restoreComplete) {
                    set_state(State::Idle);
                    protocol_do_initiate_cycle();
                } else if (sys.suspend().bit.retractComplete) {
                    auto suspend                = sys.suspend();
                    suspend.bit.initiateRestore = true;
                    sys.set_suspend(suspend);
                }
            }
            break;
        case State::Idle:
            protocol_do_initiate_cycle();
            break;
        case State::Homing:
            protocol_initiate_homing_cycle();
            break;
        case State::Hold:
            // Normally resume only when the hold is complete and ready to resume.
            // Also resume when there is no motion pending AND no deceleration is
            // in progress: a hold entered from a non-moving state (a spurious
            // feed hold while Idle, or one arriving by a path that never called
            // protocol_hold_complete()) has nothing to decelerate, so
            // holdComplete would never be set and the state would otherwise be
            // an inescapable dead end for ~.  The executeHold check keeps a real
            // decelerating hold - where prep_buffer() may have already discarded
            // the planner block while decel segments are still draining - from
            // being released early.
            if (sys.suspend().bit.holdComplete ||
                (plan_get_current_block() == nullptr && !sys.step_control.executeHold)) {
                if (spindle_stop_ovr.value) {
                    spindle_stop_ovr.bit.restoreCycle = true;  // Set to restore in suspend routine and cycle start after.
                } else {
                    protocol_do_initiate_cycle();
                }
            }
            break;
        case State::ConfigAlarm:
        case State::Alarm:
        case State::CheckMode:
        case State::Sleep:
        case State::Cycle:
        case State::Jog:
            break;
        default:
            break;
    }
}

void protocol_disable_steppers() {
    if (state_is(State::Homing)) {
        // Leave steppers enabled while homing
        Axes::set_disable(false, false);
        return;
    }
    if (state_is(State::Sleep)) {
        // Disable steppers immediately in sleep or alarm state
        Axes::set_disable(true, true);
        return;
    }
    if (Stepping::_idleMsecs == 255) {
        // Leave steppers enabled if configured for "stay enabled"
        Axes::set_disable(false, false);
        return;
    }
    // Otherwise, schedule stepper disable in a few milliseconds
    // unless a disable time has already been scheduled
    if (idleEndTime == 0) {
        idleEndTime = usToEndTicks(Stepping::_idleMsecs * 1000);
        // idleEndTime 0 means that a stepper disable is not scheduled. so if we happen to
        // land on 0 as an end time, just push it back by one microsecond to get off 0.
        if (idleEndTime == 0) {
            idleEndTime = 1;
        }
    }
}

void protocol_do_cycle_stop() {
    // log_debug("protocol_do_cycle_stop " << state_name());
    protocol_disable_steppers();

    switch (sys.state()) {
        case State::Hold:
        case State::SafetyDoor:
        case State::Sleep:
            // Reinitializes the cycle plan and stepper system after a feed hold for a resume. Called by
            // realtime command execution in the main program, ensuring that the planner re-plans safely.
            // NOTE: Bresenham algorithm variables are still maintained through both the planner and stepper
            // cycle reinitializations. The stepper path should continue exactly as if nothing has happened.
            // NOTE: cycleStopEvent is set by the stepper subsystem when a cycle or feed hold completes.
            if (!soft_limit && !sys.suspend().bit.jogCancel) {
                // Hold complete. Set to indicate ready to resume.  Remain in HOLD or DOOR states until user
                // has issued a resume command or reset.
                plan_cycle_reinitialize();
                if (sys.step_control.executeHold) {
                    auto suspend             = sys.suspend();
                    suspend.bit.holdComplete = true;
                    sys.set_suspend(suspend);
                }
                sys.step_control.executeHold      = false;
                sys.step_control.executeSysMotion = false;
                break;
            }
            // Fall through
            [[fallthrough]];
        case State::ConfigAlarm:
        case State::Alarm:
            break;
        case State::CheckMode:
        case State::Idle:
        case State::Cycle:
        case State::Jog:
            // Motion complete. Includes CYCLE/JOG/HOMING states and jog cancel/motion cancel/soft limit events.
            // NOTE: Motion and jog cancel both immediately return to idle after the hold completes.
            if (sys.suspend().bit.jogCancel) {  // For jog cancel, flush buffers and sync positions.
                sys.step_control = {};
                plan_reset();
                Stepper::reset();
                gc_sync_position();
                plan_sync_position();
            }
            if (sys.suspend().bit.safetyDoorAjar) {  // Only occurs when safety door opens during jog.
                auto suspend             = sys.suspend();
                suspend.bit.jogCancel    = false;
                suspend.bit.holdComplete = true;
                sys.set_suspend(suspend);
                set_state(State::SafetyDoor);
            } else {
                auto suspend  = sys.suspend();
                suspend.value = 0;
                sys.set_suspend(suspend);

                set_state(State::Idle);
            }
            break;
        case State::Homing:
            Machine::Homing::cycleStop();
            break;
        default:  // Held, Critical
            break;
    }
}

static void update_velocities() {
    plan_update_velocity_profile_parameters();
}

// This is the final phase of the shutdown activity for a reset
// The stuff herein is not necessarily safe to do in an ISR.
static void protocol_do_late_reset() {
    // Kill spindle and coolant.
    spindle->stop();
    gc_ovr_changed();
    config->_coolant->stop();

    protocol_disable_steppers();
    Stepping::reset();

    // turn off all User I/O immediately
    config->_userOutputs->all_off();

    sys.set_abort(true);

    // Kill whatever job is on the stack right here, synchronously, instead of
    // only setting unwind_cause for polling_loop (a separate task) to notice
    // and act on later. The restart - requested by our caller right after this
    // - runs after_reset via Job::nest() on this same task; if that raced
    // ahead of polling_loop's abort, the freshly nested after_reset job would
    // still find the old job on the stack and inherit the abort meant for it
    // (FluidNC issue #1861). Aborting here guarantees the stack is empty
    // before after_reset ever nests.
    Job::abort();
    unwind_cause = "Reset";
}

void protocol_exec_rt_system() {
    if (rtSafetyDoor) {
        protocol_do_safety_door();
    }

    protocol_handle_events();

    // Reload step segment buffer
    switch (sys.state()) {
        case State::ConfigAlarm:
        case State::Alarm:
        case State::CheckMode:
        case State::Idle:
        case State::Sleep:
        default:  // Held, Critical
            break;
        case State::Cycle:
        case State::Hold:
        case State::SafetyDoor:
        case State::Homing:
        case State::Jog:
            Stepper::prep_buffer();
            break;
    }
}

static void protocol_manage_spindle() {
    // Feed hold manager. Controls spindle stop override states.
    // NOTE: Hold ensured as completed by condition check at the beginning of suspend routine.
    if (spindle_stop_ovr.value) {
        // Handles beginning of spindle stop
        if (spindle_stop_ovr.bit.initiate) {
            if (gc_state.modal.spindle != SpindleState::Disable) {
                spindle->spinDown();
                gc_ovr_changed();
                spindle_stop_ovr.value       = 0;
                spindle_stop_ovr.bit.enabled = true;  // Set stop override state to enabled, if de-energized.
            } else {
                spindle_stop_ovr.value = 0;  // Clear stop override state
            }
            // Handles restoring of spindle state
        } else if (spindle_stop_ovr.bit.restore || spindle_stop_ovr.bit.restoreCycle) {
            if (gc_state.modal.spindle != SpindleState::Disable) {
                report_feedback_message(Message::SpindleRestore);
                if (spindle->isRateAdjusted()) {
                    // When in laser mode, defer turn on until cycle starts
                    sys.step_control.updateSpindleSpeed = true;
                } else {
                    config->_parking->restore_spindle();
                    gc_ovr_changed();
                }
            }
            if (spindle_stop_ovr.bit.restoreCycle) {
                protocol_send_event(&cycleStartEvent);  // Resume program.
            }
            spindle_stop_ovr.value = 0;  // Clear stop override state
        }
    } else {
        // Handles spindle state during hold. NOTE: Spindle speed overrides may be altered during hold state.
        // NOTE: sys.step_control.updateSpindleSpeed is automatically reset upon resume in step generator.
        if (sys.step_control.updateSpindleSpeed) {
            config->_parking->restore_spindle();
            sys.step_control.updateSpindleSpeed = false;
        }
    }
}

// Handles system suspend procedures, such as feed hold, safety door, and parking motion.
// The system will enter this loop, create local variables for suspend tasks, and return to
// whatever function that invoked the suspend, resuming normal operation.
static void protocol_exec_rt_suspend() {
    config->_parking->setup();

    if (spindle->isRateAdjusted()) {
        protocol_send_event(&accessoryOverrideEvent, (void*)AccessoryOverride::SpindleStopOvr);
    }

    while (sys.suspend().value) {
        if (sys.abort()) {
            return;
        }
        // if a jogCancel comes in and we have a jog "in-flight" (parsed and handed over to mc_move_motors()),
        //  then we need to cancel it before it reaches the planner.  otherwise we may try to move way out of
        //  normal bounds, especially with senders that issue a series of jog commands before sending a cancel.
        if (sys.suspend().bit.jogCancel) {
            mc_cancel_jog();
        }
        // Block until initial hold is complete and the machine has stopped motion.
        if (sys.suspend().bit.holdComplete) {
            // Parking manager. Handles de/re-energizing, switch state checks, and parking motions for
            // the safety door and sleep states.
            if (state_is(State::SafetyDoor) || state_is(State::Sleep)) {
                // Handles retraction motions and de-energizing.
                config->_parking->set_target();
                if (!sys.suspend().bit.retractComplete) {
                    // Ensure any prior spindle stop override is disabled at start of safety door routine.
                    spindle_stop_ovr.value = 0;  // Disable override

                    // Execute slow pull-out parking retract motion. Parking requires homing enabled, the
                    // current location not exceeding the parking target location, and laser mode disabled.
                    // NOTE: State will remain DOOR, until the de-energizing and retract is complete.
                    config->_parking->park(sys.suspend().bit.restartRetract);

                    auto suspend                = sys.suspend();
                    suspend.bit.retractComplete = true;
                    suspend.bit.restartRetract  = false;
                    sys.set_suspend(suspend);
                } else {
                    if (state_is(State::Sleep)) {
                        report_feedback_message(Message::SleepMode);
                        // Spindle and coolant should already be stopped, but do it again just to be sure.
                        spindle->spinDown();
                        config->_coolant->off();
                        gc_ovr_changed();
                        Stepper::go_idle();  // Stop stepping and maybe disable steppers
                        while (!sys.abort()) {
                            protocol_exec_rt_system();  // Do nothing until reset.
                        }
                        return;  // Abort received. Return to re-initialize.
                    }
                    // Allows resuming from parking/safety door. Polls to see if safety door is closed and ready to resume.
                    if (state_is(State::SafetyDoor) && !config->_control->safety_door_ajar()) {
                        if (sys.suspend().bit.safetyDoorAjar) {
                            log_info("Safety door closed.  Issue cycle start to resume");
                        }
                        auto suspend               = sys.suspend();
                        suspend.bit.safetyDoorAjar = false;  // Reset door ajar flag to denote ready to resume.
                        sys.set_suspend(suspend);
                    }
                    if (sys.suspend().bit.initiateRestore) {
                        config->_parking->unpark(sys.suspend().bit.restartRetract);

                        if (!sys.suspend().bit.restartRetract && state_is(State::SafetyDoor) && !sys.suspend().bit.safetyDoorAjar) {
                            set_state(State::Idle);
                            protocol_send_event(&cycleStartEvent);  // Resume program.
                        }
                    }
                }
            } else {
                protocol_manage_spindle();
            }
        }
        protocol_exec_rt_system();
    }
}

static void protocol_do_feed_override(void* incrementvp) {
    int32_t increment = int((intptr_t)incrementvp);
    Percent percent;
    if (increment == FeedOverride::Default) {
        percent = FeedOverride::Default;
    } else {
        percent = sys.f_override() + increment;
        if (percent > FeedOverride::Max) {
            percent = FeedOverride::Max;
        } else if (percent < FeedOverride::Min) {
            percent = FeedOverride::Min;
        }
    }
    if (percent != sys.f_override()) {
        sys.set_f_override(percent);
        update_velocities();
        gc_ovr_changed();
    }
}

static void protocol_do_rapid_override(void* percentvp) {
    Percent percent = Percent(intptr_t(percentvp));
    if (percent != sys.r_override()) {
        sys.set_r_override(percent);
        update_velocities();
        gc_ovr_changed();
    }
}

static void protocol_do_spindle_override(void* incrementvp) {
    Percent percent;
    int32_t increment = intptr_t(incrementvp);
    if (increment == SpindleSpeedOverride::Default) {
        percent = SpindleSpeedOverride::Default;
    } else {
        percent = sys.spindle_speed_ovr() + increment;
        if (percent > SpindleSpeedOverride::Max) {
            percent = SpindleSpeedOverride::Max;
        } else if (percent < SpindleSpeedOverride::Min) {
            percent = SpindleSpeedOverride::Min;
        }
    }
    if (percent != sys.spindle_speed_ovr()) {
        sys.set_spindle_speed_ovr(percent);
        sys.step_control.updateSpindleSpeed = true;
        gc_ovr_changed();

        // If spindle is on, tell it the RPM has been overridden
        // When moving, the override is handled by the stepping code
        if (gc_state.modal.spindle != SpindleState::Disable && !inMotionState()) {
            spindle->setState(gc_state.modal.spindle, gc_state.spindle_speed);
            gc_ovr_changed();
        }
    }
}

static void protocol_do_accessory_override(void* type) {
    switch (int(intptr_t(type))) {
        case AccessoryOverride::SpindleStopOvr:
            // Spindle stop override allowed only while in HOLD state.
            if (state_is(State::Hold)) {
                if (spindle_stop_ovr.value == 0) {
                    spindle_stop_ovr.bit.initiate = true;
                } else if (spindle_stop_ovr.bit.enabled) {
                    spindle_stop_ovr.bit.restore = true;
                }
                gc_ovr_changed();
            }
            break;
        case AccessoryOverride::FloodToggle:
            // NOTE: Since coolant state always performs a planner sync whenever it changes, the current
            // run state can be determined by checking the parser state.
            if (config->_coolant->hasFlood() && (state_is(State::Idle) || state_is(State::Cycle) || state_is(State::Hold))) {
                gc_state.modal.coolant.Flood = !gc_state.modal.coolant.Flood;
                config->_coolant->set_state(gc_state.modal.coolant);
                gc_ovr_changed();
            }
            break;
        case AccessoryOverride::MistToggle:
            if (config->_coolant->hasMist() && (state_is(State::Idle) || state_is(State::Cycle) || state_is(State::Hold))) {
                gc_state.modal.coolant.Mist = !gc_state.modal.coolant.Mist;
                config->_coolant->set_state(gc_state.modal.coolant);
                gc_ovr_changed();
            }
            break;
        default:
            break;
    }
}

static void protocol_do_limit(void* arg) {
    Machine::LimitPin* limit = (Machine::LimitPin*)arg;
    if (state_is(State::Homing)) {
        Machine::Homing::limitReached();
        return;
    }
    if ((state_is(State::Cycle) || state_is(State::Jog) || state_is(State::Idle) || state_is(State::Hold) || state_is(State::SafetyDoor)) &&
        limit->isHard()) {
        mc_critical(ExecAlarm::HardLimit);
    }
    log_debug("Limit switch tripped for " << Axes::axisName(limit->_axis) << " motor " << limit->_motorNum);
}
static void protocol_do_fault_pin(void* arg) {
    if (inMotionState() || state_is(State::Idle) || state_is(State::Hold) || state_is(State::SafetyDoor)) {
        mc_critical(ExecAlarm::HardStop);  // Initiate system kill.
    }
    ControlPin* pin = (ControlPin*)arg;
    log_info("Stopped by " << pin->legend());
}
// A soft reset requests the restart with this flag instead of an event.  Stopping
// the spindle can block for seconds while inputs keep filling event_queue, and a
// dropped restart leaves the planned motion in place to be auto-started.
// Only the protocol task touches it.
static bool restart_pending = false;

void protocol_do_rt_reset() {
    if (state_is(State::Homing)) {
        Machine::Homing::fail(ExecAlarm::HomingFailReset);
    } else if (state_is(State::Cycle) || state_is(State::Jog) || sys.step_control.executeHold || sys.step_control.executeSysMotion) {
        // Stepper::reset() puts the step ISR to sleep and empties the segment
        // buffer.  stop_stepping() only ended the current pulse: the ISR kept
        // draining up to _segments more segments (about 10 ms each) while
        // alarm_msg() slept, so the machine kept moving after the reset.
        Stepper::reset();  // Stop stepping immediately, possibly losing position
        protocol_do_alarm((void*)ExecAlarm::AbortCycle);
    } else if (state_is(State::Critical)) {
        if (Homing::unhomed_axes()) {
            protocol_do_alarm((void*)ExecAlarm::Unhomed);
        } else {
            set_state(State::Idle);
        }
    } else if (state_is(State::Sleep)) {
        protocol_do_alarm((void*)ExecAlarm::AbortCycle);
    } else if (!state_is(State::Alarm)) {
        set_state(State::Idle);
    }
    protocol_do_late_reset();
    restart_pending = true;
}

void protocol_do_pin_active(void* vpInputPin) {
    auto inputPin = static_cast<InputPin*>(vpInputPin);
    if (inputPin) {  // Safety check; null inputPin should not happen
        inputPin->trigger(true);
    }
}
void protocol_do_pin_inactive(void* vpInputPin) {
    auto inputPin = static_cast<InputPin*>(vpInputPin);
    if (inputPin) {  // Safety check; null inputPin should not happen
        inputPin->trigger(false);
    }
}

void report_realtime_status_wrap(void* arg) {
    return report_realtime_status(*(Channel*)arg);
}

const ArgEvent feedOverrideEvent { protocol_do_feed_override };
const ArgEvent rapidOverrideEvent { protocol_do_rapid_override };
const ArgEvent spindleOverrideEvent { protocol_do_spindle_override };
const ArgEvent accessoryOverrideEvent { protocol_do_accessory_override };
const ArgEvent limitEvent { protocol_do_limit };
const ArgEvent faultPinEvent { protocol_do_fault_pin };
const ArgEvent reportStatusEvent { report_realtime_status_wrap };
const ArgEvent pinActiveEvent { protocol_do_pin_active };
const ArgEvent pinInactiveEvent { protocol_do_pin_inactive };

const NoArgEvent safetyDoorEvent { request_safety_door };
const NoArgEvent feedHoldEvent { protocol_do_feedhold };
const NoArgEvent cycleStartEvent { protocol_do_cycle_start };
const NoArgEvent cycleStopEvent { protocol_do_cycle_stop };
const NoArgEvent motionCancelEvent { protocol_do_motion_cancel };
const NoArgEvent sleepEvent { protocol_do_sleep };
const NoArgEvent debugEvent { report_realtime_debug };
const NoArgEvent startEvent { protocol_do_start };
const NoArgEvent restartEvent { protocol_do_soft_restart };
const NoArgEvent fullResetEvent { restart };
const NoArgEvent runStartupLinesEvent { protocol_run_startup_lines };
const NoArgEvent homingButtonEvent { protocol_do_start_homing };

const NoArgEvent rtResetEvent { protocol_do_rt_reset };

// The problem is that report_realtime_status needs a channel argument
// Event statusReportEvent { protocol_do_status_report(XXX) };
const ArgEvent alarmEvent { (void (*)(void*))protocol_do_alarm };

QueueHandle_t event_queue;

void protocol_init() {
    event_queue   = xQueueCreate(50, sizeof(EventItem));
    message_queue = xQueueCreate(MESSAGE_QUEUE_DEPTH, sizeof(LogMessage));
    cmd_queue     = xQueueCreate(CMD_QUEUE_DEPTH, sizeof(LineItem));
}

void IRAM_ATTR protocol_send_event_from_ISR(const Event* evt, void* arg) {
    EventItem item { evt, arg };
    xQueueSendFromISR(event_queue, &item, NULL);
}
void protocol_send_event(const Event* evt, void* arg) {
    EventItem item { evt, arg };
    xQueueSend(event_queue, &item, 0);
}
void protocol_handle_events() {
    feed_watchdog();
    EventItem item;
    while (xQueueReceive(event_queue, &item, 0)) {
        item.event->run(item.arg);
        feed_watchdog();
    }
    // After the queue is drained, so events queued before the reset run first.
    if (restart_pending) {
        restart_pending = false;
        protocol_do_soft_restart();
    }
}
void send_alarm(ExecAlarm alarm) {
    protocol_send_event(&alarmEvent, (void*)alarm);
}
void IRAM_ATTR send_alarm_from_ISR(ExecAlarm alarm) {
    protocol_send_event_from_ISR(&alarmEvent, (void*)alarm);
}
