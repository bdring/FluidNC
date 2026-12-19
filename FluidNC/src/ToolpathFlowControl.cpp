// Copyright (c) 2026 Mitch Bradley
// Use of this source code is governed by a GPLv3 license that can be found in the LICENSE file.

#include "ToolpathFlowControl.h"
#include "ToolpathExpression.h"

#include <cctype>
#include <cmath>
#include <map>

namespace {
    const std::map<std::string, ToolpathFlowControl::Op>& flowCommands() {
        using Op = ToolpathFlowControl::Op;
        static const std::map<std::string, Op> table = {
            { "IF", Op::If },       { "ELSEIF", Op::ElseIf },     { "ELSE", Op::Else },   { "ENDIF", Op::EndIf },
            { "DO", Op::Do },       { "CONTINUE", Op::Continue }, { "BREAK", Op::Break }, { "WHILE", Op::While },
            { "ENDWHILE", Op::EndWhile }, { "REPEAT", Op::Repeat },     { "ENDREPEAT", Op::EndRepeat },
            { "RETURN", Op::Return }, { "ALARM", Op::RaiseAlarm },  { "ERROR", Op::RaiseError },
        };
        return table;
    }
}

void ToolpathFlowControl::reset() {
    _stack.clear();
}

bool ToolpathFlowControl::isSkipping() const {
    return !_stack.empty() && top().skip;
}

void ToolpathFlowControl::trim(size_t depth) {
    if (_stack.size() > depth) {
        _stack.resize(depth);
    }
}

void ToolpathFlowControl::push(double oLabel, Op op, bool skip) {
    Frame f;
    f.oLabel    = oLabel;
    f.operation = op;
    f.skip      = skip;
    _stack.push_back(f);
}

bool ToolpathFlowControl::pop() {
    if (_stack.empty()) {
        return false;
    }
    _stack.pop_back();
    return true;
}

ToolpathFlowControl::Op ToolpathFlowControl::readFlowCommand(const std::string& line, size_t& pos) {
    size_t start = pos;
    while (pos < line.size() && std::isupper((unsigned char)line[pos])) {
        pos++;
    }
    std::string key = line.substr(start, pos - start);
    auto&       cmds = flowCommands();
    auto        it   = cmds.find(key);
    return it == cmds.end() ? Op::NoOp : it->second;  // NoOp doubles as "not found" -- checked via a separate bool below.
}

size_t ToolpathFlowControl::dispatch(double oLabel, const std::string& line, size_t pos, size_t lineIndex,
                                      ToolpathParamEngine& params) {
    bool skipping = isSkipping();
    Op   lastOp   = _stack.empty() ? Op::NoOp : top().operation;

    Op operation = readFlowCommand(line, pos);
    if (operation == Op::NoOp) {
        // Not a recognized keyword -- Op::NoOp only ever means "not
        // found" here, since it's not a real table entry (matches
        // read_flow_command() returning null).
        reset();
        return lineIndex + 1;
    }

    bool ok = true;

    switch (operation) {
        case Op::If: {
            if (!skipping) {
                double value = params.evaluateExpression(line, pos);
                if (std::isnan(value)) {
                    ok = false;
                    break;
                }
                push(oLabel, operation, value == 0);
                top().handled = value != 0;
            }
            break;
        }

        case Op::ElseIf: {
            if (lastOp == Op::If || lastOp == Op::ElseIf) {
                if (oLabel == top().oLabel) {
                    top().skip = top().handled;
                    if (!top().handled) {
                        double value = params.evaluateExpression(line, pos);
                        if (std::isnan(value)) {
                            ok = false;
                            break;
                        }
                        top().skip = value == 0;
                        if (!top().skip) {
                            top().operation = operation;
                            top().handled    = true;
                        }
                    }
                }
            } else if (!skipping) {
                ok = false;
            }
            break;
        }

        case Op::Else: {
            if (lastOp == Op::If || lastOp == Op::ElseIf) {
                if (oLabel == top().oLabel) {
                    top().skip = top().handled;
                    if (!top().skip) {
                        top().operation = operation;
                    }
                }
            } else if (!skipping) {
                ok = false;
            }
            break;
        }

        case Op::EndIf: {
            if (lastOp == Op::If || lastOp == Op::ElseIf || lastOp == Op::Else) {
                if (oLabel == top().oLabel) {
                    pop();
                }
            } else if (!skipping) {
                ok = false;
            }
            break;
        }

        case Op::Do: {
            if (!skipping) {
                push(oLabel, operation, false);
                top().bodyStart = lineIndex + 1;
            }
            break;
        }

        case Op::While: {
            if (!_stack.empty() && top().brk) {
                if (lastOp == Op::Do && oLabel == top().oLabel) {
                    pop();
                }
            } else if (!skipping) {
                size_t exprStart = pos;
                double value      = params.evaluateExpression(line, pos);
                if (std::isnan(value)) {
                    ok = false;
                    break;
                }
                if (lastOp == Op::Do) {
                    // Tail of a DO ... WHILE [cond] (bottom-tested loop)
                    if (oLabel == top().oLabel) {
                        if (value != 0) {
                            return top().bodyStart;
                        }
                        pop();
                    }
                } else {
                    // Head of a plain WHILE [cond] ... ENDWHILE (top-tested loop)
                    push(oLabel, operation, value == 0);
                    top().expr = line.substr(exprStart);
                    if (value != 0) {
                        top().bodyStart = lineIndex + 1;
                    }
                }
            }
            break;
        }

        case Op::EndWhile: {
            if (lastOp == Op::While) {
                if (!skipping && oLabel == top().oLabel) {
                    if (!top().skip) {
                        size_t p     = 0;
                        double value = params.evaluateExpression(top().expr, p);
                        if (std::isnan(value)) {
                            ok = false;
                            break;
                        }
                        top().skip = value == 0;
                        if (!top().skip) {
                            return top().bodyStart;
                        }
                    }
                    if (top().skip) {
                        pop();
                    }
                } else if (skipping && oLabel == top().oLabel) {
                    pop();
                }
            } else if (!skipping) {
                ok = false;
            }
            break;
        }

        case Op::Repeat: {
            if (!skipping) {
                double value = params.evaluateExpression(line, pos);
                if (std::isnan(value)) {
                    ok = false;
                    break;
                }
                push(oLabel, operation, value == 0);
                if (value != 0) {
                    top().bodyStart = lineIndex + 1;
                    top().repeats    = (int)value;
                }
            }
            break;
        }

        case Op::EndRepeat: {
            if (lastOp == Op::Repeat) {
                if (oLabel == top().oLabel) {
                    if (top().repeats && --top().repeats) {
                        return top().bodyStart;
                    }
                    pop();
                }
            } else if (!skipping) {
                ok = false;
            }
            break;
        }

        case Op::Break: {
            if (!skipping) {
                while (!_stack.empty() && oLabel != top().oLabel) {
                    pop();
                }
                Op topOp = _stack.empty() ? Op::NoOp : top().operation;
                if (topOp == Op::Do || topOp == Op::While || topOp == Op::Repeat) {
                    if (oLabel == top().oLabel) {
                        top().repeats = 0;
                        top().brk = top().skip = top().handled = true;
                    }
                } else {
                    ok = false;
                }
            }
            break;
        }

        case Op::Continue: {
            if (!skipping) {
                while (!_stack.empty() && oLabel != top().oLabel) {
                    pop();
                }
                if (!_stack.empty() && oLabel == top().oLabel) {
                    switch (top().operation) {
                        case Op::Repeat:
                            if (top().repeats && --top().repeats) {
                                return top().bodyStart;
                            }
                            pop();
                            break;
                        case Op::Do:
                            return top().bodyStart;
                        case Op::While: {
                            size_t p     = 0;
                            double value = params.evaluateExpression(top().expr, p);
                            if (std::isnan(value)) {
                                ok = false;
                                break;
                            }
                            top().skip = value == 0;
                            if (!top().skip) {
                                return top().bodyStart;
                            }
                            pop();
                            break;
                        }
                        default:
                            ok = false;
                    }
                } else {
                    ok = false;
                }
            }
            break;
        }

        case Op::RaiseAlarm:
        case Op::RaiseError: {
            if (!skipping) {
                double value = params.evaluateExpression(line, pos);
                if (std::isnan(value)) {
                    ok = false;
                    break;
                }
                // No console/log target in this preview -- matches the JS
                // original's console.warn(), which is purely informational.
            }
            break;
        }

        case Op::Return:
            // Not implemented -- matches FlowControl.cpp's #if 0'd RETURN handling.
            break;

        default:
            ok = false;
    }

    if (!ok) {
        reset();
    }

    return lineIndex + 1;
}
