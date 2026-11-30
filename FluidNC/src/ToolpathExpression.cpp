// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#include "ToolpathExpression.h"

#include <cctype>
#include <cmath>

namespace {
    constexpr double kDegRad = 180.0 / M_PI;
    constexpr double kRadDeg = M_PI / 180.0;
    constexpr double kToleranceEqual = 0.00001;

    // Matches expression.js's NGCBinaryOp -- exact values matter (Binary2's
    // value is reused as execute_binary()'s partition threshold).
    enum BinOp : int {
        BinNoOp        = 0,
        DividedBy      = 1,
        Modulo         = 2,
        Power          = 3,
        Times          = 4,
        Binary2        = 4,
        And2           = 5,
        ExclusiveOR    = 6,
        Minus          = 7,
        NotExclusiveOR = 8,
        Plus           = 9,
        RightBracket   = 10,
        LT             = 11,
        EQ             = 12,
        NE             = 13,
        LE             = 14,
        GE             = 15,
        GT             = 16,
        BinInvalid     = -1,
    };

    enum UnOp : int {
        ABS    = 1,
        ACOS   = 2,
        ASIN   = 3,
        ATAN   = 4,
        COS    = 5,
        EXP    = 6,
        FIX    = 7,
        FUP    = 8,
        LN     = 9,
        Round  = 10,
        SIN    = 11,
        SQRT   = 12,
        TAN    = 13,
        Exists = 14,
        UnInvalid = -1,
    };

    char charAt(const std::string& line, size_t pos) {
        return pos < line.size() ? line[pos] : '\0';
    }

    // slice(pos, pos+n) == literal, matching JS's `s.line.slice(s.pos, s.pos+n) === "..."`.
    bool matchesAt(const std::string& line, size_t pos, const char* literal) {
        size_t n = std::string(literal).size();
        return line.compare(pos, n, literal) == 0;
    }

    double executeBinary1(double lhs, int operation, double rhs) {
        switch (operation) {
            case DividedBy:
                if (rhs == 0.0) {
                    return NAN;
                }
                return lhs / rhs;
            case Modulo: {
                double r = std::fmod(lhs, rhs);
                if (r < 0.0) {
                    r += std::fabs(rhs);
                }
                return r;
            }
            case Power:
                if (lhs < 0.0 && std::floor(rhs) != rhs) {
                    return NAN;
                }
                return std::pow(lhs, rhs);
            case Times:
                return lhs * rhs;
            default:
                return NAN;
        }
    }

    double executeBinary2(double lhs, int operation, double rhs) {
        switch (operation) {
            case And2:
                return (lhs == 0.0 || rhs == 0.0) ? 0.0 : 1.0;
            case ExclusiveOR:
                return ((lhs == 0.0 && rhs != 0.0) || (lhs != 0.0 && rhs == 0.0)) ? 1.0 : 0.0;
            case Minus:
                return lhs - rhs;
            case NotExclusiveOR:
                return (lhs != 0.0 || rhs != 0.0) ? 1.0 : 0.0;
            case Plus:
                return lhs + rhs;
            case LT:
                return (lhs < rhs) ? 1.0 : 0.0;
            case EQ:
                return (std::fabs(lhs - rhs) < kToleranceEqual) ? 1.0 : 0.0;
            case NE:
                return (std::fabs(lhs - rhs) >= kToleranceEqual) ? 1.0 : 0.0;
            case LE:
                return (lhs <= rhs) ? 1.0 : 0.0;
            case GE:
                return (lhs >= rhs) ? 1.0 : 0.0;
            case GT:
                return (lhs > rhs) ? 1.0 : 0.0;
            default:
                return NAN;
        }
    }

    double executeBinary(double lhs, int operation, double rhs) {
        if (operation <= Binary2) {
            return executeBinary1(lhs, operation, rhs);
        }
        return executeBinary2(lhs, operation, rhs);
    }

    double executeUnary(double operand, int operation) {
        switch (operation) {
            case ABS:
                return operand < 0.0 ? -operand : operand;
            case ACOS:
                if (operand < -1.0 || operand > 1.0) {
                    return NAN;
                }
                return std::acos(operand) * kDegRad;
            case ASIN:
                if (operand < -1.0 || operand > 1.0) {
                    return NAN;
                }
                return std::asin(operand) * kDegRad;
            case COS:
                return std::cos(operand * kRadDeg);
            case EXP:
                return std::exp(operand);
            case FIX:
                return std::floor(operand);
            case FUP:
                return std::ceil(operand);
            case LN:
                if (operand <= 0.0) {
                    return NAN;
                }
                return std::log(operand);
            case Round:
                return std::round(operand);
            case SIN:
                return std::sin(operand * kRadDeg);
            case SQRT:
                if (operand < 0.0) {
                    return NAN;
                }
                return std::sqrt(operand);
            case TAN:
                return std::tan(operand * kRadDeg);
            case Exists:
                return 0.0;  // Not implemented, matches expression.js.
            default:
                return NAN;
        }
    }

    int precedence(int op) {
        switch (op) {
            case RightBracket:
                return 1;
            case And2:
            case ExclusiveOR:
            case NotExclusiveOR:
                return 2;
            case LT:
            case EQ:
            case NE:
            case LE:
            case GE:
            case GT:
                return 3;
            case Minus:
            case Plus:
                return 4;
            case BinNoOp:
            case DividedBy:
            case Modulo:
            case Times:
                return 5;
            case Power:
                return 6;
            default:
                return 0;
        }
    }

    int readOperation(const std::string& line, size_t& pos) {
        char c = charAt(line, pos);
        pos++;
        switch (c) {
            case '+':
                return Plus;
            case '-':
                return Minus;
            case '/':
                return DividedBy;
            case '*':
                if (charAt(line, pos) == '*') {
                    pos++;
                    return Power;
                }
                return Times;
            case ']':
                return RightBracket;
            case 'A':
                if (matchesAt(line, pos, "ND")) {
                    pos += 2;
                    return And2;
                }
                return BinInvalid;
            case 'M':
                if (matchesAt(line, pos, "OD")) {
                    pos += 2;
                    return Modulo;
                }
                return BinInvalid;
            case 'O':
                if (charAt(line, pos) == 'R') {
                    pos++;
                    return NotExclusiveOR;
                }
                return BinInvalid;
            case 'X':
                if (matchesAt(line, pos, "OR")) {
                    pos += 2;
                    return ExclusiveOR;
                }
                return BinInvalid;
            case 'E':
                if (charAt(line, pos) == 'Q') {
                    pos++;
                    return EQ;
                }
                return BinInvalid;
            case 'N':
                if (charAt(line, pos) == 'E') {
                    pos++;
                    return NE;
                }
                return BinInvalid;
            case 'G':
                if (charAt(line, pos) == 'E') {
                    pos++;
                    return GE;
                }
                if (charAt(line, pos) == 'T') {
                    pos++;
                    return GT;
                }
                return BinInvalid;
            case 'L':
                if (charAt(line, pos) == 'E') {
                    pos++;
                    return LE;
                }
                if (charAt(line, pos) == 'T') {
                    pos++;
                    return LT;
                }
                return BinInvalid;
            default:
                return BinInvalid;
        }
    }

    int readOperationUnary(const std::string& line, size_t& pos) {
        char c = charAt(line, pos);
        pos++;
        switch (c) {
            case 'A':
                if (matchesAt(line, pos, "BS")) {
                    pos += 2;
                    return ABS;
                }
                if (matchesAt(line, pos, "COS")) {
                    pos += 3;
                    return ACOS;
                }
                if (matchesAt(line, pos, "SIN")) {
                    pos += 3;
                    return ASIN;
                }
                if (matchesAt(line, pos, "TAN")) {
                    pos += 3;
                    return ATAN;
                }
                return UnInvalid;
            case 'C':
                if (matchesAt(line, pos, "OS")) {
                    pos += 2;
                    return COS;
                }
                return UnInvalid;
            case 'E':
                if (matchesAt(line, pos, "XP")) {
                    pos += 2;
                    return EXP;
                }
                if (matchesAt(line, pos, "XISTS")) {
                    pos += 5;
                    return Exists;
                }
                return UnInvalid;
            case 'F':
                if (matchesAt(line, pos, "IX")) {
                    pos += 2;
                    return FIX;
                }
                if (matchesAt(line, pos, "UP")) {
                    pos += 2;
                    return FUP;
                }
                return UnInvalid;
            case 'L':
                if (charAt(line, pos) == 'N') {
                    pos++;
                    return LN;
                }
                return UnInvalid;
            case 'R':
                if (matchesAt(line, pos, "OUND")) {
                    pos += 4;
                    return Round;
                }
                return UnInvalid;
            case 'S':
                if (matchesAt(line, pos, "IN")) {
                    pos += 2;
                    return SIN;
                }
                if (matchesAt(line, pos, "QRT")) {
                    pos += 3;
                    return SQRT;
                }
                return UnInvalid;
            case 'T':
                if (matchesAt(line, pos, "AN")) {
                    pos += 2;
                    return TAN;
                }
                return UnInvalid;
            default:
                return UnInvalid;
        }
    }
}  // namespace

double ToolpathParamEngine::readFloat(const std::string& line, size_t& pos) const {
    // Matches parameters.js's read_float(): [+-]?[\d\.]* -- note this
    // accepts a bare sign or a bare/multi-dot run with no digits too
    // (Number("") === 0, Number(".") === NaN in JS); replicated exactly
    // via strtod-style parsing below rather than tightened, since callers
    // rely on its exact permissiveness (e.g. a lone "-" before a `#`
    // reference is handled by readNumber(), not here).
    size_t start = pos;
    if (charAt(line, pos) == '+' || charAt(line, pos) == '-') {
        pos++;
    }
    while (std::isdigit((unsigned char)charAt(line, pos)) || charAt(line, pos) == '.') {
        pos++;
    }
    std::string tok = line.substr(start, pos - start);
    if (tok.empty() || tok == "+" || tok == "-" || tok == "." || tok == "+." || tok == "-.") {
        return 0.0;  // Number("") === 0; a lone sign or dot also has no digits.
    }
    try {
        return std::stod(tok);
    } catch (...) {
        return NAN;
    }
}

bool ToolpathParamEngine::isNumberedParamId(int id) {
    return (id >= 1 && id <= 5000) || (id >= 5061 && id <= 5070);
}

double ToolpathParamEngine::getSystemParam(const std::string& upperName) const {
    // upperName is already upper-cased by getParamRef(); JS lower-cases
    // for its own table lookup, so compare against upper-case keys here
    // instead of round-tripping the case.
    if (upperName == "_ABS_X") {
        return _position.x + _position.g92x;
    }
    if (upperName == "_ABS_Y") {
        return _position.y + _position.g92y;
    }
    if (upperName == "_ABS_Z") {
        return _position.z + _position.g92z;
    }
    if (upperName == "_X") {
        return _position.x;
    }
    if (upperName == "_Y") {
        return _position.y;
    }
    if (upperName == "_Z") {
        return _position.z;
    }
    if (upperName == "_INCREMENTAL") {
        return _incremental ? 1.0 : 0.0;
    }
    if (upperName == "_ABSOLUTE") {
        return _incremental ? 0.0 : 1.0;
    }
    if (upperName == "_IMPERIAL") {
        return _imperial ? 1.0 : 0.0;
    }
    if (upperName == "_METRIC") {
        return _imperial ? 0.0 : 1.0;
    }
    return NAN;
}

double ToolpathParamEngine::getNumberedParam(int id) const {
    if (!isNumberedParamId(id)) {
        return NAN;
    }
    auto it = _numberedParams.find(id);
    return it == _numberedParams.end() ? NAN : it->second;
}

bool ToolpathParamEngine::setNumberedParam(int id, double value) {
    if (!isNumberedParamId(id)) {
        return false;
    }
    _numberedParams[id] = value;
    return true;
}

double ToolpathParamEngine::getParam(const ParamRef& ref) {
    if (!ref.name.empty()) {
        if (ref.name[0] == '/') {
            return NAN;  // Config items aren't modeled (get_config_item() always NaN in the JS too).
        }
        if (ref.name[0] == '_') {
            double sys = getSystemParam(ref.name);
            if (!std::isnan(sys)) {
                return sys;
            }
            auto it = _namedParams.find(ref.name);
            return it == _namedParams.end() ? NAN : it->second;
        }
        auto& scope = _jobParamStack.back();
        auto  it    = scope.find(ref.name);
        return it == scope.end() ? NAN : it->second;
    }
    return getNumberedParam((int)ref.id);
}

void ToolpathParamEngine::setParam(const ParamRef& ref, double value) {
    if (!ref.name.empty()) {
        if (ref.name[0] == '/') {
            return;  // set_config_item() is a no-op in the JS too.
        }
        if (ref.name[0] == '_') {
            _namedParams[ref.name] = value;
        } else {
            _jobParamStack.back()[ref.name] = value;
        }
        return;
    }
    setNumberedParam((int)ref.id, value);
}

bool ToolpathParamEngine::getParamRef(const std::string& line, size_t& pos, ParamRef& ref) {
    char c = charAt(line, pos);
    switch (c) {
        case '#': {
            pos++;
            ParamRef next;
            if (!getParamRef(line, pos, next)) {
                return false;
            }
            ref.id = getParam(next);
            return !std::isnan(ref.id);
        }
        case '<': {
            pos++;
            char cc;
            while ((cc = charAt(line, pos)) != '\0' && cc != '>') {
                pos++;
                if (!std::isspace((unsigned char)cc)) {
                    ref.name += (char)std::toupper((unsigned char)cc);
                }
            }
            if (cc == '\0') {
                return false;
            }
            pos++;  // consume '>'
            return true;
        }
        case '[':
            ref.id = evaluateExpression(line, pos);
            return !std::isnan(ref.id);
        default:
            ref.id = readFloat(line, pos);
            return !std::isnan(ref.id);
    }
}

double ToolpathParamEngine::readUnary(const std::string& line, size_t& pos) {
    int operation = readOperationUnary(line, pos);
    if (operation == UnInvalid) {
        return NAN;
    }
    if (charAt(line, pos) != '[') {
        return NAN;
    }
    if (operation == Exists) {
        pos++;
        std::string arg;
        char        c;
        while ((c = charAt(line, pos)) != '\0' && c != ']') {
            pos++;
            arg += c;
        }
        if (c == '\0') {
            return NAN;
        }
        pos++;
        // named_param_exists() -- not implemented (matches expression.js's
        // NGCUnaryOp.Exists comment); always false.
        (void)arg;
        return 0.0;
    }
    double value = evaluateExpression(line, pos);
    if (std::isnan(value)) {
        return NAN;
    }
    if (operation == ATAN) {
        if (charAt(line, pos) != '/') {
            return NAN;
        }
        pos++;
        if (charAt(line, pos) != '[') {
            return NAN;
        }
        double argument2 = evaluateExpression(line, pos);
        if (std::isnan(argument2)) {
            return NAN;
        }
        return std::atan2(value, argument2) * kDegRad;
    }
    return executeUnary(value, operation);
}

namespace {
    // Matches FluidNC's real Expression.cpp's MAX_STACK -- this is the
    // same shunting-yard algorithm (same grammar, same operator set), so
    // the same bound applies.
    constexpr int kMaxStack = 7;
}

double ToolpathParamEngine::evaluateExpression(const std::string& line, size_t& pos) {
    double values[kMaxStack];
    int    operators[kMaxStack];
    int    stackIndex = 1;

    if (charAt(line, pos) != '[') {
        return NAN;
    }
    pos++;

    values[0] = readNumber(line, pos, true);
    if (std::isnan(values[0])) {
        return NAN;
    }
    operators[0] = readOperation(line, pos);
    if (operators[0] == BinInvalid) {
        return NAN;
    }

    while (operators[0] != RightBracket) {
        if (stackIndex >= kMaxStack) {
            return NAN;  // expression nested too deeply
        }
        values[stackIndex] = readNumber(line, pos, true);
        if (std::isnan(values[stackIndex])) {
            return NAN;
        }
        operators[stackIndex] = readOperation(line, pos);
        if (operators[stackIndex] == BinInvalid) {
            return NAN;
        }

        if (precedence(operators[stackIndex]) > precedence(operators[stackIndex - 1])) {
            stackIndex++;
        } else {
            while (precedence(operators[stackIndex]) <= precedence(operators[stackIndex - 1])) {
                values[stackIndex - 1] = executeBinary(values[stackIndex - 1], operators[stackIndex - 1], values[stackIndex]);
                if (std::isnan(values[stackIndex - 1])) {
                    return NAN;
                }
                operators[stackIndex - 1] = operators[stackIndex];
                if (stackIndex > 1 && precedence(operators[stackIndex - 1]) <= precedence(operators[stackIndex - 2])) {
                    stackIndex--;
                } else {
                    break;
                }
            }
        }
    }

    return values[0];
}

double ToolpathParamEngine::readNumber(const std::string& line, size_t& pos, bool inExpression) {
    char c = charAt(line, pos);
    if (c == '#') {
        pos++;
        ParamRef ref;
        if (!getParamRef(line, pos, ref)) {
            return NAN;
        }
        return getParam(ref);
    }
    if (c == '[') {
        return evaluateExpression(line, pos);
    }
    if (inExpression) {
        if (std::isalpha((unsigned char)c)) {
            return readUnary(line, pos);
        }
        if (c == '-') {
            pos++;
            double v = readNumber(line, pos, inExpression);
            return std::isnan(v) ? NAN : -v;
        }
        if (c == '+') {
            pos++;
            return readNumber(line, pos, inExpression);
        }
    }
    return readFloat(line, pos);
}

bool ToolpathParamEngine::assignParam(const std::string& line, size_t& pos) {
    ParamRef ref;
    if (!getParamRef(line, pos, ref)) {
        return false;
    }
    if (charAt(line, pos) != '=') {
        return true;  // Bare reference used as a value elsewhere on the line -- not an error.
    }
    pos++;
    double value = readNumber(line, pos, false);
    if (std::isnan(value)) {
        return false;
    }
    _pendingAssignments.emplace_back(ref, value);
    return true;
}

void ToolpathParamEngine::performAssignments() {
    for (auto& [ref, value] : _pendingAssignments) {
        setParam(ref, value);
    }
    _pendingAssignments.clear();
}

void ToolpathParamEngine::setCurrentPosition(double x, double y, double z, double g92x, double g92y, double g92z) {
    _position = { x, y, z, g92x, g92y, g92z };
}

void ToolpathParamEngine::setCurrentModes(bool incremental, bool imperial) {
    _incremental = incremental;
    _imperial    = imperial;
}

void ToolpathParamEngine::pushJobScope() {
    _jobParamStack.emplace_back();
}

void ToolpathParamEngine::popJobScope() {
    if (_jobParamStack.size() > 1) {
        _jobParamStack.pop_back();
    }
}

void ToolpathParamEngine::reset() {
    _namedParams.clear();
    _numberedParams.clear();
    _pendingAssignments.clear();
    _jobParamStack.clear();
    _jobParamStack.emplace_back();
    _position = Position {};
}
