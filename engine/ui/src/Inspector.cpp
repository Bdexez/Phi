#include <phi/ui/Inspector.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <string>

namespace phi::ui {

bool inspectObject(Context& ui, const reflect::TypeRegistry& registry,
                   const reflect::TypeInfo& type, void* instance) {
    bool changed = false;
    std::string lastCategory;

    for (const reflect::PropertyInfo& prop : type.properties) {
        if (!prop.category.empty() && prop.category != lastCategory) {
            ui.label(std::format("[{}]", prop.category));
            lastCategory = prop.category;
        }

        void* ptr = prop.mutablePtr(instance);
        const std::string& label = prop.displayName;
        const bool readOnly = prop.isReadOnly();
        const f32 lo = prop.hasRange ? static_cast<f32>(prop.minValue) : (prop.isColor() ? 0.0f : -100.0f);
        const f32 hi = prop.hasRange ? static_cast<f32>(prop.maxValue) : (prop.isColor() ? 1.0f : 100.0f);

        switch (prop.kind) {
            case reflect::PropertyKind::Bool: {
                bool& val = *static_cast<bool*>(ptr);
                if (readOnly) {
                    ui.label(std::format("{}: {}", label, val ? "true" : "false"));
                } else {
                    changed |= ui.checkbox(label, val);
                }
                break;
            }
            case reflect::PropertyKind::Float32: {
                f32& val = *static_cast<f32*>(ptr);
                if (readOnly) {
                    ui.label(std::format("{}: {:.3f}", label, val));
                } else {
                    changed |= ui.slider(label, val, lo, hi);
                }
                break;
            }
            case reflect::PropertyKind::Float64: {
                f64& val = *static_cast<f64*>(ptr);
                if (readOnly) {
                    ui.label(std::format("{}: {:.3f}", label, val));
                } else {
                    f32 tmp = static_cast<f32>(val);
                    if (ui.slider(label, tmp, lo, hi)) {
                        val = static_cast<f64>(tmp);
                        changed = true;
                    }
                }
                break;
            }
            case reflect::PropertyKind::Int32: {
                i32& val = *static_cast<i32*>(ptr);
                if (readOnly) {
                    ui.label(std::format("{}: {}", label, val));
                } else {
                    f32 tmp = static_cast<f32>(val);
                    if (ui.slider(label, tmp, lo, hi)) {
                        const i32 next = static_cast<i32>(std::lround(tmp));
                        if (next != val) {
                            val = next;
                            changed = true;
                        }
                    }
                }
                break;
            }
            case reflect::PropertyKind::UInt32: {
                u32& val = *static_cast<u32*>(ptr);
                if (readOnly) {
                    ui.label(std::format("{}: {}", label, val));
                } else {
                    f32 tmp = static_cast<f32>(val);
                    const f32 uLo = std::max(lo, 0.0f);
                    if (ui.slider(label, tmp, uLo, std::max(hi, uLo + 1.0f))) {
                        const u32 next = static_cast<u32>(std::max(0L, std::lround(tmp)));
                        if (next != val) {
                            val = next;
                            changed = true;
                        }
                    }
                }
                break;
            }
            case reflect::PropertyKind::Vec2: {
                Vec2& v = *static_cast<Vec2*>(ptr);
                if (readOnly) {
                    ui.label(std::format("{}: {:.2f}, {:.2f}", label, v.x, v.y));
                } else {
                    changed |= ui.slider(std::format("{}.x", label), v.x, lo, hi);
                    changed |= ui.slider(std::format("{}.y", label), v.y, lo, hi);
                }
                break;
            }
            case reflect::PropertyKind::Vec3: {
                Vec3& v = *static_cast<Vec3*>(ptr);
                if (readOnly) {
                    ui.label(std::format("{}: {:.2f}, {:.2f}, {:.2f}", label, v.x, v.y, v.z));
                } else {
                    const char* axes = prop.isColor() ? "rgb" : "xyz";
                    changed |= ui.slider(std::format("{}.{}", label, axes[0]), v.x, lo, hi);
                    changed |= ui.slider(std::format("{}.{}", label, axes[1]), v.y, lo, hi);
                    changed |= ui.slider(std::format("{}.{}", label, axes[2]), v.z, lo, hi);
                }
                break;
            }
            case reflect::PropertyKind::Vec4: {
                Vec4& v = *static_cast<Vec4*>(ptr);
                if (readOnly) {
                    ui.label(std::format("{}: {:.2f}, {:.2f}, {:.2f}, {:.2f}", label, v.x, v.y, v.z, v.w));
                } else {
                    const char* axes = prop.isColor() ? "rgba" : "xyzw";
                    changed |= ui.slider(std::format("{}.{}", label, axes[0]), v.x, lo, hi);
                    changed |= ui.slider(std::format("{}.{}", label, axes[1]), v.y, lo, hi);
                    changed |= ui.slider(std::format("{}.{}", label, axes[2]), v.z, lo, hi);
                    changed |= ui.slider(std::format("{}.{}", label, axes[3]), v.w, lo, hi);
                }
                break;
            }
            case reflect::PropertyKind::Quat: {
                const Quat& q = *static_cast<const Quat*>(ptr);
                const Vec3 deg = glm::degrees(glm::eulerAngles(q));
                ui.label(std::format("{}: {:.1f}, {:.1f}, {:.1f}", label, deg.x, deg.y, deg.z));
                break;
            }
            case reflect::PropertyKind::String: {
                const std::string& s = *static_cast<const std::string*>(ptr);
                ui.label(std::format("{}: {}", label, s));
                break;
            }
            case reflect::PropertyKind::Enum: {
                const i64 cur = prop.getEnum(instance);
                const std::string_view curName = prop.enumName(cur);
                const std::string text =
                    curName.empty() ? std::format("{}: {}", label, cur) : std::format("{}: {}", label, curName);
                if (readOnly || prop.enumEntries.empty()) {
                    ui.label(text);
                } else if (ui.button(text)) {
                    usize nextIdx = 0;
                    for (usize i = 0; i < prop.enumEntries.size(); ++i) {
                        if (prop.enumEntries[i].value == cur) {
                            nextIdx = (i + 1) % prop.enumEntries.size();
                            break;
                        }
                    }
                    prop.setEnum(instance, prop.enumEntries[nextIdx].value);
                    changed = true;
                }
                break;
            }
            case reflect::PropertyKind::Struct: {
                if (const reflect::TypeInfo* nested = registry.find(prop.valueTypeId)) {
                    ui.label(std::format("-- {} --", label));
                    changed |= inspectObject(ui, registry, *nested, ptr);
                }
                break;
            }
        }
    }
    return changed;
}

}  // namespace phi::ui
