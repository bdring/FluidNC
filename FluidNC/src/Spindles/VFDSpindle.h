// Copyright (c) 2020 -	Bart Dring
// Copyright (c) 2020 -	Stefan de Bruijn
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#pragma once

#include "Spindles/Spindle.h"

#include "Uart.h"

namespace Spindles {
    extern Uart _uart;

    namespace VFD {
        // VFDProtocol resides in a separate class because it doesn't need to be in IRAM. This contains all the
        // VFD specific code, which is called from a separate task.
        class VFDProtocol;
    }

    // VFD base class. Called by the stepper engine. Normally you don't want to touch this.
    class VFDSpindle : public Spindle {
    private:
        friend class Spindles::VFD::VFDProtocol;

        VFD::VFDProtocol* detail_ = nullptr;

        int32_t  _current_dev_speed = -1;
        uint32_t _last_speed        = 0;

        // For waiting until the VFD reports the commanded speed
        uint32_t _target_dev_speed = 0;
        uint32_t _last_report_ms   = 0;
        uint32_t _last_change_ms   = 0;

        bool at_target_speed() const;

        void set_mode(SpindleState mode, bool critical);

    protected:
        // The constructor sets these
        int32_t  _uart_num  = -1;
        Uart*    _uart      = nullptr;
        uint8_t  _modbus_id = 1;
        uint32_t _poll_ms   = 250;
        uint32_t _retries   = 5;

        void setSpeed(uint32_t dev_speed);

        volatile bool _syncing;

    public:
        uint8_t _debug = 1;

        VFDSpindle(const char* name, VFD::VFDProtocol* detail) : Spindle(name), detail_(detail) {}
        VFDSpindle(const VFDSpindle&)            = delete;
        VFDSpindle(VFDSpindle&&)                 = delete;
        VFDSpindle& operator=(const VFDSpindle&) = delete;
        VFDSpindle& operator=(VFDSpindle&&)      = delete;

        void init() override;
        void config_message() override;
        void setState(SpindleState state, SpindleSpeed speed) override;
        WaitStatus poll_wait() override;
        void setSpeedfromISR(uint32_t dev_speed) override;
        IsrSpeedFn isr_speed_fn() override;

        uint32_t     _sync_dev_speed;
        SpindleSpeed _slop;

        // Configuration handlers:
        void validate() override;
        void afterParse() override;
        void group(Configuration::HandlerBase& handler) override;

        virtual ~VFDSpindle() {}
    };
}
