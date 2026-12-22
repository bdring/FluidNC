#include "Cartesian.h"

#include "Machine/MachineConfig.h"
#include "Machine/Axes.h"  // ambiguousLimit()
#include "Limit.h"
#include <math.h>

namespace Kinematics {
    void Cartesian::init() {
        log_info("Kinematic system: " << name());
        init_position();
    }

    // Initialize the machine position
    void Cartesian::init_position() {
        auto  n_axis = Axes::_numberAxis;
        float min_mpos[MAX_N_AXIS];
        float max_mpos[MAX_N_AXIS];

        for (axis_t axis = X_AXIS; axis < n_axis; axis++) {
            set_steps(axis, 0);  // Set to zeros
            min_mpos[axis] = limitsMinPosition(axis);
            max_mpos[axis] = limitsMaxPosition(axis);
        }
        transform_cartesian_to_motors(_min_motor_pos, min_mpos);
        transform_cartesian_to_motors(_max_motor_pos, max_mpos);
    }

    // Check that the arc does not exceed the soft limits using a fast
    // algorithm that requires no transcendental functions.
    // caxes[] depends on the plane selection via G17, G18, and G19.  caxes[0] is the first
    // circle plane axis, caxes[1] is the second circle plane axis, and caxes[2] is the
    // orthogonal plane.  So for G17 mode, caxes[] is { 0, 1, 2} for { X, Y, Z}.  G18 is {2, 0, 1} i.e. {Z, X, Y}, and G19 is {1, 2, 0} i.e. {Y, Z, X}
    bool Cartesian::invalid_arc(float*            target,
                                plan_line_data_t* pl_data,
                                float*            position,
                                float             center[3],
                                float             radius,
                                axis_t            caxes[3],
                                float             angular_travel) {
        pl_data->limits_checked = true;

        auto axes = config->_axes;
        // Handle the orthogonal axis first to get it out of the way.
        auto the_axis = caxes[2];
        if (axes->_axis[the_axis]->_softLimits) {
            float amin = std::min(position[the_axis], target[the_axis]);
            if (amin < limitsMinPosition(the_axis)) {
                limit_error(the_axis, amin, target, pl_data);
                return true;
            }
            float amax = std::max(position[the_axis], target[the_axis]);
            if (amax > limitsMaxPosition(the_axis)) {
                limit_error(the_axis, amax, target, pl_data);
                return true;
            }
        }

        bool limited[2] = { axes->_axis[caxes[0]]->_softLimits, axes->_axis[caxes[1]]->_softLimits };

        // If neither axis of the circular plane has limits enabled, skip the computation
        if (!(limited[0] || limited[1])) {
            return false;
        }

        // Axis crossings - plus and minus caxes[0] and caxes[1]
        bool p[2] = { false, false };
        bool m[2] = { false, false };

        // angular_travel is the signed total angle that mc_arc() will sweep: negative
        // for clockwise, and including any extra turns from the P word.  Taking it
        // from mc_arc() rather than recomputing it here guarantees that the limit
        // check and the motion agree on whether an arc goes all the way around.
        if (fabsf(angular_travel) >= 2 * float(M_PI)) {
            // The arc does at least a full circle around the center before arriving at
            // the target position, so we need to check all axis crossings.
            p[0] = p[1] = m[0] = m[1] = true;
        } else {
            // The arc does less than a full circle before arriving at the target position,
            // so the axis crossings are determined by the arc direction and the start and end points.

            // The origin for this calculation's coordinate system is at the center of the arc.
            // The 0 and 1 entries are for the circle plane
            // and the 2 entry is the orthogonal (linear) direction

            float s[2], e[2];  // Start and end of arc in the circle plane, relative to center

            // Depending on the arc direction, set the arc start and end points relative
            // to the arc center.  Afterwards, end is always counterclockwise relative to
            // start, thus simplifying the following decision tree.
            if (angular_travel < 0) {  // Clockwise
                s[0] = target[caxes[0]] - center[0];
                s[1] = target[caxes[1]] - center[1];
                e[0] = position[caxes[0]] - center[0];
                e[1] = position[caxes[1]] - center[1];
            } else {
                s[0] = position[caxes[0]] - center[0];
                s[1] = position[caxes[1]] - center[1];
                e[0] = target[caxes[0]] - center[0];
                e[1] = target[caxes[1]] - center[1];
            }

            // When start and end are in the same quadrant, the arc either moves less
            // than a quarter turn or wraps almost a full circle.  The endpoints cannot
            // tell those apart reliably: near the edge of a quadrant one coordinate
            // barely changes (issue 1978), and an arc that is almost exactly a full
            // circle can round either way.  mc_arc() has already decided, so use its
            // angle; anything over half a turn within one quadrant is a wraparound.
            bool wraps = fabsf(angular_travel) > float(M_PI);

            // The following decision tree determines whether the arc crosses
            // the horizontal and vertical axes of the circular plane in the
            // positive and negative half planes.  There are ways to express
            // it in fewer lines of code by converting to alternate
            // representations like angles, but this way is computationally
            // efficient since it avoids any use of transcendental functions.
            // Every path through this decision tree is either 4 or 5 simple
            // comparisons.
            if (e[1] >= 0) {                     // End in upper half plane
                if (e[0] > 0) {                  // End in quadrant 0 - X+ Y+
                    if (s[1] >= 0) {             // Start in upper half plane
                        if (s[0] > 0) {          // Start in quadrant 0 - X+ Y+
                            if (wraps) {  // wraparound
                                p[0] = p[1] = m[0] = m[1] = true;
                            }
                        } else {  // Start in quadrant 1 - X- Y+
                            m[0] = m[1] = p[0] = true;
                        }
                    } else {             // Start in lower half plane
                        if (s[0] > 0) {  // Start in quadrant 3 - X+ Y-
                            p[0] = true;
                        } else {  // Start in quadrant 2 - X- Y-
                            m[1] = p[0] = true;
                        }
                    }
                } else {                 // End in quadrant 1 - X- Y+
                    if (s[1] >= 0) {     // Start in upper half plane
                        if (s[0] > 0) {  // Start in quadrant 0 - X+ Y+
                            p[1] = true;
                        } else {                 // Start in quadrant 1 - X- Y+
                            if (wraps) {  // wraparound
                                p[0] = p[1] = m[0] = m[1] = true;
                            }
                        }
                    } else {             // Start in lower half plane
                        if (s[0] > 0) {  // Start in quadrant 3 - X+ Y-
                            p[0] = p[1] = true;
                        } else {  // Start in quadrant 2 - X- Y-
                            m[1] = p[0] = p[1] = true;
                        }
                    }
                }
            } else {                     // e[1] < 0 - end in lower half plane
                if (e[0] > 0) {          // End in quadrant 3 - X+ Y+
                    if (s[1] >= 0) {     // Start in upper half plane
                        if (s[0] > 0) {  // Start in quadrant 0 - X+ Y+
                            p[1] = m[0] = m[1] = true;
                        } else {  // Start in quadrant 1 - X- Y+
                            m[0] = m[1] = true;
                        }
                    } else {                     // Start in lower half plane
                        if (s[0] > 0) {          // Start in quadrant 3 - X+ Y-
                            if (wraps) {  // wraparound
                                p[0] = p[1] = m[0] = m[1] = true;
                            }
                        } else {  // Start in quadrant 2 - X- Y-
                            m[1] = true;
                        }
                    }
                } else {                 // End in quadrant 2 - X- Y+
                    if (s[1] >= 0) {     // Start in upper half plane
                        if (s[0] > 0) {  // Start in quadrant 0 - X+ Y+
                            p[1] = m[0] = true;
                        } else {  // Start in quadrant 1 - X- Y+
                            m[0] = true;
                        }
                    } else {             // Start in lower half plane
                        if (s[0] > 0) {  // Start in quadrant 3 - X+ Y-
                            p[0] = p[1] = m[0] = true;
                        } else {                 // Start in quadrant 2 - X- Y-
                            if (wraps) {  // wraparound
                                p[0] = p[1] = m[0] = m[1] = true;
                            }
                        }
                    }
                }
            }
        }

        // Now check limits based on arc endpoints and axis crossings
        for (size_t a = 0; a < 2; ++a) {
            the_axis = caxes[a];
            if (limited[a]) {
                // If we crossed the axis in the positive half plane, the
                // maximum extent along that axis is at center + radius.
                // Otherwise it is the maximum coordinate of the start and
                // end positions.  Similarly for the negative half plane
                // and the minimum extent.
                float amin = m[a] ? center[a] - radius : std::min(target[the_axis], position[the_axis]);
                if (amin < limitsMinPosition(the_axis)) {
                    limit_error(the_axis, amin, target, pl_data);
                    return true;
                }
                float amax = p[a] ? center[a] + radius : std::max(target[the_axis], position[the_axis]);
                if (amax > limitsMaxPosition(the_axis)) {
                    limit_error(the_axis, amax, target, pl_data);
                    return true;
                }
            }
        }
        return false;
    }

    void Cartesian::constrain_jog(float* target, plan_line_data_t* pl_data, float* position) {
        auto axes   = config->_axes;
        auto n_axis = Axes::_numberAxis;

        float*    current_position = get_mpos();
        MotorMask lim_pin_state    = limits_get_state();

        for (axis_t axis = X_AXIS; axis < n_axis; axis++) {
            auto axisSetting = axes->_axis[axis];
            // If the axis is moving from the current location and soft limits are on.
            if (axisSetting->_softLimits && target[axis] != current_position[axis]) {
                // When outside the axis range, only small nudges to clear switches are allowed
                bool move_positive = target[axis] > current_position[axis];
                if ((!move_positive && (current_position[axis] < limitsMinPosition(axis))) ||
                    (move_positive && (current_position[axis] > limitsMaxPosition(axis)))) {
                    // only allow a nudge if a switch is active
                    if (bitnum_is_false(lim_pin_state, Machine::Axes::motor_bit(axis, 0)) &&
                        bitnum_is_false(lim_pin_state, Machine::Axes::motor_bit(axis, 1))) {
                        target[axis] = current_position[axis];  // cancel the move on this axis
                        log_debug("Soft limit violation on " << Machine::Axes::axisName(axis));
                        continue;
                    }
                    float jog_dist = target[axis] - current_position[axis];

                    MotorMask axisMotors = Machine::Axes::axes_to_motors(1 << axis);
                    bool      posLimited = bits_are_true(Machine::Axes::posLimitMask, axisMotors);
                    bool      negLimited = bits_are_true(Machine::Axes::negLimitMask, axisMotors);

                    // if jog is positive and only the positive switch is active, then kill the move
                    // if jog is negative and only the negative switch is active, then kill the move
                    if (posLimited != negLimited) {  // XOR, because ambiguous (both) is OK
                        if ((negLimited && (jog_dist < 0)) || (posLimited && (jog_dist > 0))) {
                            target[axis] = current_position[axis];  // cancel the move on this axis
                            log_debug("Jog into active switch blocked on " << Machine::Axes::axisName(axis));
                            continue;
                        }
                    }

                    auto nudge_max = axisSetting->_motors[0]->_pulloff;
                    if (abs(jog_dist) > nudge_max) {
                        target[axis] = (jog_dist >= 0) ? current_position[axis] + nudge_max : current_position[axis] - nudge_max;
                        log_debug("Jog amount limited when outside soft limits");
                    }
                    continue;
                }

                if (target[axis] < limitsMinPosition(axis)) {
                    target[axis] = limitsMinPosition(axis);
                } else if (target[axis] > limitsMaxPosition(axis)) {
                    target[axis] = limitsMaxPosition(axis);
                } else {
                    continue;
                }
                log_debug("Jog constrained to axis range");
            }
        }
        pl_data->limits_checked = true;
    }

    bool Cartesian::invalid_line(float* cartesian, plan_line_data_t* pl_data) {
        auto axes   = config->_axes;
        auto n_axis = Axes::_numberAxis;

        for (axis_t axis = X_AXIS; axis < n_axis; axis++) {
            float coordinate = cartesian[axis];
            if (axes->_axis[axis]->_softLimits && (coordinate < limitsMinPosition(axis) || coordinate > limitsMaxPosition(axis))) {
                limit_error(axis, coordinate, cartesian, pl_data);
                return true;
            }
        }
        return false;
    }

    bool Cartesian::cartesian_to_motors(float* target, plan_line_data_t* pl_data, float* position) {
        // Motor space is cartesian space, so we do no transform.
        return mc_move_motors(target, pl_data);
    }

    void Cartesian::motors_to_cartesian(float* cartesian, float* motors, axis_t n_axis) {
        // Motor space is cartesian space, so we do no transform.
        copyAxes(cartesian, motors);
    }

    bool Cartesian::transform_cartesian_to_motors(float* motors, float* cartesian) {
        // Motor space is cartesian space, so we do no transform.
        copyAxes(motors, cartesian);
        return true;
    }

    bool Cartesian::canHome(AxisMask axisMask) {
        if (ambiguousLimit()) {
            log_error("Ambiguous limit switch touching. Manually clear all switches");
            return false;
        }
        return true;
    }

    bool Cartesian::limitReached(AxisMask& axisMask, MotorMask& motorMask, MotorMask limited) {
        // For Cartesian, the limit switches are associated with individual motors, since
        // an axis can have dual motors each with its own limit switch.  We clear the motors in
        // the mask whose limits have been reached.
        clear_bits(motorMask, limited);

        auto oldAxisMask = axisMask;

        // Set axisMask according to the motors that are still running.
        axisMask = Machine::Axes::motors_to_axes(motorMask);

        // Return true when an axis drops out of the mask, causing replan
        // on any remaining axes.
        return axisMask != oldAxisMask;
    }

    void Cartesian::releaseMotors(AxisMask axisMask, MotorMask motors) {
        auto axes   = config->_axes;
        auto n_axis = axes->_numberAxis;
        for (axis_t axis = X_AXIS; axis < n_axis; axis++) {
            if (bitnum_is_true(axisMask, axis)) {
                if (bitnum_is_true(motors, Machine::Axes::motor_bit(axis, 0))) {
                    Stepping::unlimit(axis, MOTOR0);
                }
                if (bitnum_is_true(motors, Machine::Axes::motor_bit(axis, 1))) {
                    Stepping::unlimit(axis, MOTOR1);
                }
            }
        }
    }

    void Cartesian::axesVector(
        AxisMask axisMask, MotorMask motors, Machine::Homing::Phase phase, float* target, float& rate, uint32_t& settle_ms) {
        copyAxes(target, get_mpos());

        log_debug("Starting from " << target[0] << "," << target[1] << "," << target[2]);

        float maxSeekTime = 0.0;
        float ratesq      = 0.0;

        settle_ms = 0;

        //        log_debug("Cartesian homing " << int(axes) << " motors " << int(motors));

        auto axes   = config->_axes;
        auto n_axis = axes->_numberAxis;

        float rates[MAX_N_AXIS]    = { 0 };
        float distance[MAX_N_AXIS] = { 0 };

        bool seeking  = phase == Machine::Homing::Phase::FastApproach;
        bool approach = seeking || phase == Machine::Homing::Phase::SlowApproach;

        for (axis_t axis = X_AXIS; axis < n_axis; axis++) {
            if (bitnum_is_true(axisMask, axis)) {
                if (!axes->_axis[axis]->can_home()) {
                    log_error("An axis in this homing cycle has no limit switches so it cannot be homed");
                    Homing::fail(ExecAlarm::HomingFailApproach);
                    return;
                }
            }
        }

        AxisMask activeAxes = 0;
        // Find the axis that will take the longest
        for (axis_t axis = X_AXIS; axis < n_axis; axis++) {
            if (bitnum_is_false(axisMask, axis)) {
                continue;
            }
            if (bitnum_is_false(motors, Machine::Axes::motor_bit(axis, 0)) && bitnum_is_false(motors, Machine::Axes::motor_bit(axis, 1))) {
                log_error("No motor for axis " << axes->axisName(axis) << " can be homed");
                Homing::fail(ExecAlarm::HomingFailApproach);
                return;
            }

            // Record active axes for the next phase
            set_bitnum(activeAxes, axis);

            auto axisConfig = axes->_axis[axis];
            auto homing     = axisConfig->_homing;
            if (!homing) {
                continue;
            }

            settle_ms = std::max(settle_ms, homing->_settle_ms);

            float axis_rate = 1;
            float travel    = 0;
            switch (phase) {
                case Machine::Homing::Phase::FastApproach:
                    axis_rate = homing->_seekRate;
                    travel    = axisConfig->_maxTravel;
                    break;
                case Machine::Homing::Phase::PrePulloff:
                case Machine::Homing::Phase::SlowApproach:
                case Machine::Homing::Phase::Pulloff0:
                case Machine::Homing::Phase::Pulloff1:
                    axis_rate = homing->_feedRate;
                    travel    = axisConfig->commonPulloff();
                    break;
                case Machine::Homing::Phase::Pulloff2:
                    axis_rate = homing->_feedRate;
                    travel    = axisConfig->extraPulloff();
                    if (travel < 0) {
                        // Motor0's pulloff is greater than motor1's, so we block motor1
                        Stepping::block(axis, 1);
                        travel = -travel;
                    } else if (travel > 0) {
                        // Motor1's pulloff is greater than motor0's, so we block motor0
                        Stepping::block(axis, 0);
                    }
                    // All motors will be unblocked later by set_homing_mode()
                    break;
                default:  // None, CycleDone.
                    break;
            }

            // Set target direction based on various factors
            switch (phase) {
                case Machine::Homing::Phase::PrePulloff: {
                    // For PrePulloff, the motion depends on which switches are active.
                    MotorMask axisMotors = Machine::Axes::axes_to_motors(1 << axis);
                    bool      posLimited = bits_are_true(Machine::Axes::posLimitMask, axisMotors);
                    bool      negLimited = bits_are_true(Machine::Axes::negLimitMask, axisMotors);
                    if (posLimited && negLimited) {
                        log_error("Both positive and negative limit switches are active for axis " << axes->axisName(axis));
                        // xxx need to abort somehow
                        return;
                    }
                    if (posLimited) {
                        distance[axis] = -travel;
                    } else if (negLimited) {
                        distance[axis] = travel;
                    } else {
                        distance[axis] = 0;
                    }
                } break;

                case Machine::Homing::Phase::FastApproach:
                case Machine::Homing::Phase::SlowApproach:
                    distance[axis] = homing->_positiveDirection ? travel : -travel;
                    break;

                case Machine::Homing::Phase::Pulloff0:
                case Machine::Homing::Phase::Pulloff1:
                case Machine::Homing::Phase::Pulloff2:
                    distance[axis] = homing->_positiveDirection ? -travel : travel;
                    break;

                default:  // None, CycleDone.
                    break;
            }

            // Accumulate the squares of the homing rates for later use
            // in computing the aggregate feed rate.
            ratesq += (axis_rate * axis_rate);

            rates[axis] = axis_rate;

            auto seekTime = travel / axis_rate;
            if (seekTime > maxSeekTime) {
                maxSeekTime = seekTime;
            }
        }

        // When approaching add a fudge factor (scaler) to ensure that the limit is reached -
        // but no fudge factor when pulling off.
        // For fast approach, scale the distance array according to the axis that will
        // take the longest time to reach its max range at its seek rate, preserving
        // the speeds of the axes.

        for (axis_t axis = X_AXIS; axis < n_axis; axis++) {
            if (bitnum_is_true(activeAxes, axis)) {
                if (phase == Machine::Homing::Phase::FastApproach) {
                    // For fast approach the vector direction is determined by the rates
                    float absDistance = maxSeekTime * rates[axis];
                    distance[axis]    = distance[axis] >= 0 ? absDistance : -absDistance;
                }

                auto paxis  = axes->_axis[axis];
                auto homing = paxis->_homing;
                if (homing) {
                    auto scaler = approach ? (seeking ? homing->_seek_scaler : homing->_feed_scaler) : 1.0;
                    distance[axis] *= scaler;
                    target[axis] += distance[axis];
                }
            }
        }

        rate = sqrtf(ratesq);  // Magnitude of homing rate vector
        log_debug("Planned move to " << target[0] << "," << target[1] << "," << target[2] << " @ " << rate);
    }

    void Cartesian::homing_move(AxisMask axisMask, MotorMask motors, Machine::Homing::Phase phase, uint32_t& settle_ms) {
        releaseMotors(axisMask, motors);
        float rate;
        float target[MAX_N_AXIS];
        axesVector(axisMask, motors, phase, target, rate, settle_ms);

        plan_line_data_t plan_data      = {};
        plan_data.spindle_speed         = 0;
        plan_data.motion                = {};
        plan_data.motion.systemMotion   = 1;
        plan_data.motion.noFeedOverride = 1;
        plan_data.spindle               = SpindleState::Disable;
        plan_data.coolant               = {};
        plan_data.line_number           = 0;
        plan_data.is_jog                = false;
        plan_data.feed_rate             = rate;  // Magnitude of homing rate vector

        cartesian_to_motors(target, &plan_data, get_mpos());

        protocol_send_event(&cycleStartEvent);
    }

    void Cartesian::set_homed_mpos(float* mpos) {
        auto  n_axis = Axes::_numberAxis;
        float motor_pos[MAX_N_AXIS];

        transform_cartesian_to_motors(motor_pos, mpos);
        for (axis_t axis = X_AXIS; axis < n_axis; axis++) {
            set_steps(axis, motor_pos_to_steps(motor_pos[axis], axis));
        }
    }

    bool Cartesian::kinematics_homing(AxisMask& axisMask) {
        return false;  // kinematics does not do the homing for catesian systems
    }

    void Cartesian::rearmLimits(AxisMask axisMask, MotorMask motorMask) {
        // Iterate through all motors in the motorMask and rearm their switches
        for (int i = 0; i < MAX_N_AXIS; ++i) {
            axis_t axis = static_cast<axis_t>(i);
            if (!(axisMask & (1 << axis))) {
                continue;  // Skip axes not in the mask
            }
            Machine::Axis* a = Machine::Axes::_axis[axis];
            if (!a) {
                continue;
            }
            // Check motor 0 (bits 0-15)
            if ((motorMask & (1UL << axis)) && a->_motors[0]) {
                a->_motors[0]->rearmSwitches();
            }
            // Check motor 1 (bits 16-31)
            if ((motorMask & (1UL << (axis + 16))) && a->_motors[1]) {
                a->_motors[1]->rearmSwitches();
            }
        }
    }

    // Configuration registration
    namespace {
        KinematicsFactory::InstanceBuilder<Cartesian> registration("Cartesian");
    }
}
