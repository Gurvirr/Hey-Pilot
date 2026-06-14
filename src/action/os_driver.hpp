#pragma once

#include "action/action.hpp"

namespace pilot::action {

// Executes resolved actions natively via Win32. Stateless.
class OsDriver {
public:
    // Performs the action. Returns true on success.
    bool execute(const Action& action);
};

}  // namespace pilot::action
