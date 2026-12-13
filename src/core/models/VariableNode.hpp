// Hierarchical AST node representing a local, composite, or synthetic variable
// row in `VariableTreeModel`.
//
// Stores symbol metadata (`name`, `type`, `value`), GDB/MI variable object
// handles (`varobjName`), LLDB-DAP structured child references
// (`variablesReference`), plugin type visualizer overrides, and optional target
// virtual memory bounds for array or pointer inspection.

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include <QString>

namespace gridlock {

// Tree node backing a single row in the Variables dock `QTreeView`.
//
// Nodes are heap-owned through `std::unique_ptr` inside their parent's
// `children` vector and are non-copyable/non-movable so `QModelIndex` internal
// pointers remain address-stable until rows are explicitly removed or reset.
struct VariableNode {
    // Display identifier of the variable, struct field, or synthetic group.
    QString name;
    // C/C++ or assembly type signature reported by GDB/MI, LLDB-DAP, or
    // `AssemblyVariableProvider`.
    QString type;
    // Formatted scalar, register, or aggregate summary string shown in column 1.
    QString value;
    // Original debugger value preserved before any plugin type visualizer
    // override.
    QString rawValue;
    // Internal GDB/MI variable object identifier (for example `"var_1_data"`).
    QString varobjName;
    // Number of child fields reported by the backend debugger or visualizer.
    int numChildren = 0;
    // Original backend child count preserved across visualizer toggles.
    int rawNumChildren = 0;
    // True once child nodes have been lazily fetched and populated.
    bool childrenLoaded = false;
    // True when a plugin type visualizer currently owns `value` and synthetic
    // `children`.
    bool hasVisualizerOverride = false;
    // Positive LLDB-DAP `variablesReference` handle for structured expansion.
    int variablesReference = 0;
    // Owned child `VariableNode` instances for structs, classes, arrays, or
    // synthetic groups.
    std::vector<std::unique_ptr<VariableNode>> children;
    // Non-owning pointer to the enclosing parent node (null for the root).
    VariableNode* parent = nullptr;
    // Resolved target virtual base address for pointer or array bounds checks.
    uintptr_t memoryBaseAddress = 0;
    // Known allocation byte capacity associated with `memoryBaseAddress`.
    size_t memoryAllocatedBytes = 0;
    // Optional explicit watch expression override (for example `"$rax"`,
    // `"*(uint64_t*)0x404000"`, or `"*(uint64_t*)($rsp + 8)"`).
    QString watchExpression;
    // True when this node belongs to a synthetic inspection group such as
    // `[Registers & ELF Symbols]`.
    bool isSynthetic = false;

    // Constructs a node with optional display metadata (`n`, `t`, `v`), GDB/MI
    // `vName`, expected `nChildren`, LLDB-DAP `varRef`, and enclosing parent `p`.
    explicit VariableNode(const QString& n = "", const QString& t = "", const QString& v = "",
                          const QString& vName = "", int nChildren = 0, int varRef = 0,
                          VariableNode* p = nullptr)
        : name(n),
          type(t),
          value(v),
          varobjName(vName),
          numChildren(nChildren),
          variablesReference(varRef),
          parent(p) {}

    VariableNode(const VariableNode&) = delete;
    VariableNode& operator=(const VariableNode&) = delete;
    VariableNode(VariableNode&&) = delete;
    VariableNode& operator=(VariableNode&&) = delete;
};

} // namespace gridlock
