// Shared support for testing kinematic systems natively.  The real kinematics
// sources are compiled into the test build; KinematicsHarness.cpp stubs the rest
// of FluidNC that they call.
//
// To test a new system, add its .cpp to build_src_filter in platformio.ini and
// add an entry to the list in KinematicsConformanceTest.cpp.
#pragma once

#include "Kinematics/Kinematics.h"
#include "Machine/MachineConfig.h"

#include <algorithm>
#include <array>
#include <map>
#include <string>
#include <vector>

namespace KinematicsHarness {
    // All tests run with XYZ plus one axis that kinematics should pass through
    constexpr int n_axis = 4;

    using Pose = std::array<float, MAX_N_AXIS>;

    struct Move {
        Pose  motors;
        float feed_rate;
    };

    extern std::vector<Move> moves;         // every mc_move_motors() call
    extern bool              accept_moves;  // false acts like a cancelled jog

    // Fresh machine state: a fake config with n_axis axes and no recorded moves
    void reset();

    // Config file settings, by key.  Fails the test on a key the system lacks.
    using Settings = std::map<std::string, float>;
    void configure(::Kinematics::KinematicSystem& system, const Settings& settings);
}
