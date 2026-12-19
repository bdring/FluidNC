// Copyright (c) 2024 - Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#pragma once

#include <stddef.h>
#include <string>

#include <cstdint>
// TODO - make ngc_param_id_t an enum, give names to numbered parameters where
// possible
typedef uint32_t ngc_param_id_t;

bool assign_param(const char* line, size_t& pos);
bool read_number(const char* line, size_t& pos, float& value /*, bool in_expression = false*/);
bool read_number(const std::string_view sv, float& value /*, bool in_expression = false*/);
// True if value is within 0.0001 of a whole multiple of unit (LinuxCNC tolerance)
bool near_multiple(float value, double unit);
bool perform_assignments();
bool named_param_exists(std::string& name);
bool set_named_param(const char* name, float value);
bool set_numbered_param(ngc_param_id_t, float value);

// Forward declarations
class Channel;

// List global parameters
void list_global_params(Channel& out);

// Forward declaration for list_named_parameters
#include <map>
extern std::map<std::string, float> global_named_params;
