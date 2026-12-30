#include <gtest/gtest.h>

#include "KinematicsHarness.h"

#include "Configuration/HandlerBase.h"
#include "Limit.h"
#include "Protocol.h"
#include "Stepping.h"

#include <cstring>
#include <set>

namespace KinematicsHarness {
    std::vector<Move> moves;
    bool              accept_moves = true;
}

// ---- Stubs ----------------------------------------------------------------

bool mc_move_motors(float* target, plan_line_data_t* pl_data) {
    KinematicsHarness::Move move {};
    std::copy(target, target + KinematicsHarness::n_axis, move.motors.begin());
    move.feed_rate = pl_data->feed_rate;
    KinematicsHarness::moves.push_back(move);
    return KinematicsHarness::accept_moves;
}

system_t                sys;
Machine::MachineConfig* config;
axis_t                  Machine::Axes::_numberAxis = X_AXIS;
Machine::Axis*          Machine::Axes::_axis[MAX_N_AXIS];
AxisMask                Machine::Axes::homingMask = 0;

float limitsMinPosition(axis_t) {
    return -1000;
}
float limitsMaxPosition(axis_t) {
    return 1000;
}
void limit_error(float*, plan_line_data_t*) {}
void limit_error(axis_t, float, float*, plan_line_data_t*) {}
bool ambiguousLimit() {
    return false;
}

// Homing and limit handling is linked but not exercised by these tests
void   Machine::Axes::set_disable(bool, bool) {}
void   Machine::Motor::limitOtherAxis(axis_t) {}
void   Machine::Stepping::unlimit(axis_t, uint8_t) {}
void   set_steps(axis_t, steps_t) {}
void   set_motor_pos(size_t, float) {}
void   set_motor_pos(float*, size_t) {}
float* get_motor_pos() {
    static float position[MAX_N_AXIS];
    return position;
}
steps_t motor_pos_to_steps(float, size_t) {
    return 0;
}
MotorMask Machine::Axes::posLimitMask = 0;
MotorMask Machine::Axes::negLimitMask = 0;
bool      Machine::Axis::can_home() {
    return false;
}
float Machine::Axis::commonPulloff() {
    return 0;
}
float Machine::Axis::extraPulloff() {
    return 0;
}
void   Machine::Motor::rearmSwitches() {}
void   Machine::Homing::fail(ExecAlarm) {}
void   Machine::Stepping::block(axis_t, uint8_t) {}
float* get_mpos() {
    return get_motor_pos();
}
MotorMask limits_get_state() {
    return 0;
}
void       vTaskDelay(const TickType_t) {}
TickType_t xTaskGetTickCount() {
    return 0;
}
void protocol_exec_rt_system() {}
void protocol_execute_realtime() {}
void protocol_disable_steppers() {}
void protocol_send_event(const Event*, void*) {}

const NoArgEvent cycleStartEvent { nullptr };

// ---- Harness --------------------------------------------------------------

namespace {
    // Zeroed storage standing in for config objects whose constructors would pull
    // in most of the firmware.  Kinematics only reads and writes plain members.
    template <typename T>
    T* fake() {
        alignas(T) static unsigned char storage[sizeof(T)];
        std::memset(storage, 0, sizeof(T));
        return reinterpret_cast<T*>(storage);
    }
    template <typename T, int N>
    T* fake_element(int i) {
        alignas(T) static unsigned char storage[N][sizeof(T)];
        std::memset(storage[i], 0, sizeof(T));
        return reinterpret_cast<T*>(storage[i]);
    }

    class SettingsHandler : public Configuration::HandlerBase {
        const KinematicsHarness::Settings& _settings;

        template <typename T>
        void apply(const char* name, T& value) {
            auto it = _settings.find(name);
            if (it != _settings.end()) {
                value = T(it->second);
                used.insert(name);
            }
        }

    protected:
        void enterSection(const char*, Configuration::Configurable*) override {}
        bool matchesUninitialized(const char*) override { return false; }

    public:
        std::set<std::string> used;

        explicit SettingsHandler(const KinematicsHarness::Settings& settings) : _settings(settings) {}

        void item(const char* name, bool& value) override { apply(name, value); }
        void item(const char* name, int32_t& value, const int32_t, const int32_t) override { apply(name, value); }
        void item(const char* name, uint32_t& value, const uint32_t, uint32_t const) override { apply(name, value); }
        void item(const char* name, float& value, const float, const float) override { apply(name, value); }
        void item(const char* name, axis_t& value) override { apply(name, value); }

        // Kinematics have no settings of these types so far
        void item(const char*, Macro&) override {}
        void item(const char*, std::vector<Configuration::speed_entry_t>&) override {}
        void item(const char*, std::vector<float>&) override {}
        void item(const char*, UartData&, UartParity&, UartStop&) override {}
        void item(const char*, EventPin&) override {}
        void item(const char*, InputPin&) override {}
        void item(const char*, Pin&) override {}
        void item(const char*, IPAddress&) override {}
        void item(const char*, step_engine*&) override {}
        void item(const char*, uint32_t&, const EnumItem*) override {}
        void item(const char*, std::string&, const int, const int) override {}

        Configuration::HandlerType handlerType() override { return Configuration::HandlerType::Runtime; }
    };
}

namespace KinematicsHarness {
    void reset() {
        moves.clear();
        accept_moves = true;

        config        = fake<Machine::MachineConfig>();
        config->_axes = fake<Machine::Axes>();

        Machine::Axes::_numberAxis = axis_t(n_axis);
        for (int i = 0; i < n_axis; i++) {
            auto axis                       = fake_element<Machine::Axis, n_axis>(i);
            axis->_motors[0]                = fake_element<Machine::Motor, n_axis>(i);
            Machine::Axes::_axis[axis_t(i)] = axis;
        }
    }

    void configure(::Kinematics::KinematicSystem& system, const Settings& settings) {
        SettingsHandler handler(settings);
        system.group(handler);
        for (auto const& [key, value] : settings) {
            EXPECT_TRUE(handler.used.count(key)) << system.name() << " has no setting named " << key;
        }
    }
}
