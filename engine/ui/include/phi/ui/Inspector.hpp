#pragma once

#include <phi/core/Reflection.hpp>
#include <phi/ui/Ui.hpp>

namespace phi::ui {

/// Renders editable immediate-mode UI widgets for every reflected property of
/// `instance` inside the currently open panel (UE5 Details Panel).
/// Returns true if any property changed this frame.
bool inspectObject(Context& ui, const reflect::TypeRegistry& registry,
                   const reflect::TypeInfo& type, void* instance);

/// Typed convenience wrapper around inspectObject(). Returns false if T is not
/// registered in `registry`.
template <class T>
bool inspect(Context& ui, const reflect::TypeRegistry& registry, T& instance) {
    const reflect::TypeInfo* info = registry.find<T>();
    if (info == nullptr) {
        return false;
    }
    return inspectObject(ui, registry, *info, &instance);
}

}  // namespace phi::ui
