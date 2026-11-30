// Copyright 2022 Mitch Bradley
//
// Interface to the ESP32 alarm timer for step timing
// Uses the timer_ll API from ESP-IDF v4.4.1

#include "Platform.h"
#include "hal/timer_ll.h"
#include "esp_intr_alloc.h"

#include <esp_idf_version.h>

#if ESP_IDF_VERSION_MAJOR < 5

static const uint32_t fTimers = 80000000;  // the frequency of ESP32 timers

static bool (*timer_isr_callback)(void);

static void IRAM_ATTR timer_isr(void* arg) {
    // esp_intr_alloc_intrstatus() takes care of filtering based on the interrupt status register
    timer_ll_clear_intr_status(&TIMERG0, TIMER_0);

    if (timer_isr_callback()) {
        // We could just pass the result of timer_isr_callback() as
        // the argument to timer_ll_set_alarm_enable(), but the
        // enable is automatically cleared when the alarm occurs,
        // so setting it to false is redundant.  Writing the
        // device register is much slower than a branch, so
        // this way of doing it is the most efficient.
        timer_ll_set_alarm_enable(&TIMERG0, TIMER_0, true);
    }
}

// Possibly-unnecessary optimization to avoid rewriting the alarm value
static uint32_t old_ticks = 0xffffffff;

void IRAM_ATTR stepTimerStart() {
    timer_ll_set_alarm_value(&TIMERG0, TIMER_0, 10ULL);  // Interrupt very soon to start the stepping
    old_ticks = 10ULL;
    timer_ll_set_alarm_enable(&TIMERG0, TIMER_0, true);
    timer_ll_set_counter_enable(&TIMERG0, TIMER_0, true);
}

void IRAM_ATTR stepTimerSetTicks(uint32_t ticks) {
    if (ticks != old_ticks) {
        timer_ll_set_alarm_value(&TIMERG0, TIMER_0, (uint64_t)ticks);
        old_ticks = ticks;
    }
}

void IRAM_ATTR stepTimerStop() {
    timer_ll_set_counter_enable(&TIMERG0, TIMER_0, false);
    timer_ll_set_alarm_enable(&TIMERG0, TIMER_0, false);
}

uint32_t stepTimerInit(bool (*callback)(void)) {
    timer_ll_intr_disable(&TIMERG0, TIMER_0);
    timer_ll_set_counter_enable(&TIMERG0, TIMER_0, TIMER_PAUSE);
    timer_ll_set_counter_value(&TIMERG0, TIMER_0, 0ULL);

    timer_ll_set_divider(&TIMERG0, TIMER_0, fTimers / STEPPING_FREQUENCY);
    timer_ll_set_counter_increase(&TIMERG0, TIMER_0, true);
    timer_ll_intr_disable(&TIMERG0, TIMER_0);
    timer_ll_clear_intr_status(&TIMERG0, TIMER_0);
    timer_ll_set_alarm_enable(&TIMERG0, TIMER_0, false);
    timer_ll_set_auto_reload(&TIMERG0, TIMER_0, true);
    timer_ll_set_counter_enable(&TIMERG0, TIMER_0, false);
    timer_ll_set_counter_value(&TIMERG0, TIMER_0, 0);

    timer_isr_callback = callback;

    esp_intr_alloc_intrstatus(timer_group_periph_signals.groups[TIMER_GROUP_0].t0_irq_id,
                              ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LEVEL3,
                              timer_ll_get_intr_status_reg(&TIMERG0),
                              1 << TIMER_0,
                              timer_isr,
                              NULL,
                              NULL);

    timer_ll_intr_enable(&TIMERG0, TIMER_0);
    return STEPPING_FREQUENCY;
}

#else
#    include <esp_attr.h>
#    include <esp_compiler.h>
// #    include "esp_intr_types.h"
#    if ESP_IDF_VERSION_MAJOR >= 6
#        include "hal/timer_periph.h"
#    else
#        include "soc/timer_periph.h"
#    endif

#    if CONFIG_IDF_TARGET_ESP32P4
#        include "esp_private/periph_ctrl.h"
#    endif

#    define IRAM IRAM_ATTR

#    define TIMER_0 0
static const uint32_t fTimers = 80000000;  // the frequency of ESP32 timers... SdB TODO FIXME: Or is it?

static bool (*timer_isr_callback)(void);

static void IRAM timer_isr(void* arg) {
    // esp_intr_alloc_intrstatus() takes care of filtering based on the interrupt status register
    timer_ll_clear_intr_status(&TIMERG0, TIMER_LL_EVENT_ALARM(TIMER_0));

    if (timer_isr_callback()) {
        // We could just pass the result of timer_isr_callback() as
        // the argument to timer_ll_enable_alarm(), but the
        // enable is automatically cleared when the alarm occurs,
        // so setting it to false is redundant.  Writing the
        // device register is much slower than a branch, so
        // this way of doing it is the most efficient.
        timer_ll_enable_alarm(&TIMERG0, TIMER_0, true);
    }
}

// Possibly-unnecessary optimization to avoid rewriting the alarm value
static uint32_t old_ticks = 0xffffffff;

void IRAM stepTimerStart() {
    timer_ll_set_reload_value(&TIMERG0, TIMER_0, 0ULL);
    timer_ll_trigger_soft_reload(&TIMERG0, TIMER_0);
    timer_ll_set_alarm_value(&TIMERG0, TIMER_0, 10ULL);  // Interrupt very soon to start the stepping
    old_ticks = 10ULL;
    timer_ll_enable_alarm(&TIMERG0, TIMER_0, true);
    timer_ll_enable_counter(&TIMERG0, TIMER_0, true);
}

void IRAM stepTimerSetTicks(uint32_t ticks) {
    if (ticks != old_ticks) {
        timer_ll_set_alarm_value(&TIMERG0, TIMER_0, (uint64_t)ticks);
        old_ticks = ticks;
    }
}

void IRAM stepTimerStop() {
    timer_ll_enable_counter(&TIMERG0, TIMER_0, false);
    timer_ll_enable_alarm(&TIMERG0, TIMER_0, false);
}

uint32_t stepTimerInit(bool (*callback)(void)) {
#    if CONFIG_IDF_TARGET_ESP32P4
    // Unlike older chips, P4's timer groups are not clocked by default --
    // both the APB/bus clock (needed just to access the registers below)
    // and the timer's own functional clock (needed for the counter to
    // actually run) have to be explicitly gated on via the HP_SYS_CLKRST
    // block, and a clock source selected, before any of this peripheral's
    // registers do anything. Without this, every register write below
    // still appears to succeed, but the counter never increments and the
    // alarm interrupt never fires -- the step timer ISR just never runs,
    // silently. GPTIMER_CLK_SRC_PLL_F80M is 80MHz, matching the fTimers
    // constant above, so STEPPING_FREQUENCY's divider math is unaffected.
    PERIPH_RCC_ACQUIRE_ATOMIC(PERIPH_TIMG0_MODULE, timg0_rc) {
        timer_ll_enable_bus_clock(0, true);
    }
    PERIPH_RCC_ATOMIC() {
        timer_ll_set_clock_source(0, TIMER_0, GPTIMER_CLK_SRC_PLL_F80M);
    }
    PERIPH_RCC_ATOMIC() {
        timer_ll_enable_clock(0, TIMER_0, true);
    }
#    endif

    timer_ll_enable_intr(&TIMERG0, TIMER_LL_EVENT_ALARM(TIMER_0), false);
    timer_ll_enable_counter(&TIMERG0, TIMER_0, false);
    timer_ll_set_reload_value(&TIMERG0, TIMER_0, 0ULL);
    timer_ll_trigger_soft_reload(&TIMERG0, TIMER_0);

    timer_ll_set_clock_prescale(&TIMERG0, TIMER_0, fTimers / STEPPING_FREQUENCY);
    timer_ll_set_count_direction(&TIMERG0, TIMER_0, gptimer_count_direction_t::GPTIMER_COUNT_UP);
    timer_ll_enable_intr(&TIMERG0, TIMER_LL_EVENT_ALARM(TIMER_0), false);
    timer_ll_clear_intr_status(&TIMERG0, TIMER_LL_EVENT_ALARM(TIMER_0));
    timer_ll_enable_alarm(&TIMERG0, TIMER_0, false);
    timer_ll_enable_auto_reload(&TIMERG0, TIMER_0, true);
    timer_ll_enable_counter(&TIMERG0, TIMER_0, false);
    timer_ll_set_reload_value(&TIMERG0, TIMER_0, 0);
    timer_ll_trigger_soft_reload(&TIMERG0, TIMER_0);

    timer_isr_callback = callback;

#    if ESP_IDF_VERSION_MAJOR >= 6
    esp_intr_alloc_intrstatus(soc_timg_gptimer_signals[0][0].irq_id,
#    else
    esp_intr_alloc_intrstatus(timer_group_periph_signals.groups[0].timer_irq_id[0],
#    endif
                              ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LEVEL3,
                              (uint32_t)timer_ll_get_intr_status_reg(&TIMERG0),
                              TIMER_LL_EVENT_ALARM(TIMER_0),
                              timer_isr,
                              NULL,
                              NULL);

    timer_ll_enable_intr(&TIMERG0, TIMER_LL_EVENT_ALARM(TIMER_0), true);
    return STEPPING_FREQUENCY;
}

#endif
