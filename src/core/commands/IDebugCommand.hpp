/// @file IDebugCommand.hpp
/// @brief Command pattern interface for dispatching MPI debugger control actions decoupled from backend protocol specifics.

#pragma once

namespace gridlock::core::commands {

/// @brief Abstract base interface for executable debugger actions invoked from UI toolbars, menus, and keyboard shortcuts.
class IDebugCommand {
public:
    /// @brief Virtual destructor for polymorphic command ownership.
    virtual ~IDebugCommand() = default;

    /// @brief Executes the encapsulated debugging operation against the active backend.
    virtual void execute() = 0;
};

} // namespace gridlock::core::commands
