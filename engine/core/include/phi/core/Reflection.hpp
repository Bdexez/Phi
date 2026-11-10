#pragma once

#include <phi/core/Flags.hpp>
#include <phi/core/Json.hpp>
#include <phi/core/Math.hpp>
#include <phi/core/Result.hpp>
#include <phi/core/TypeId.hpp>
#include <phi/core/Types.hpp>

#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace phi::reflect {

/// Kind of a reflected property, used by serializers, inspectors, and tools.
enum class PropertyKind : u8 {
    Bool,
    Int32,
    UInt32,
    Float32,
    Float64,
    Vec2,
    Vec3,
    Vec4,
    Quat,
    String,
    Enum,
    Struct,
};

enum class PropertyFlags : u32 {
    None = 0,
    ReadOnly = 1 << 0,   ///< Shown in inspectors, not editable by users.
    Color = 1 << 1,      ///< Vec3/Vec4 represents an RGB/RGBA color.
    Transient = 1 << 2,  ///< Omitted from serialized output.
};
PHI_ENUM_FLAGS(PropertyFlags)

struct EnumEntry {
    std::string name;
    i64 value = 0;
};

/// Metadata and type-erased accessors for one field of a reflected type (UE5 FProperty-inspired).
struct PropertyInfo {
    std::string name;
    std::string displayName;
    std::string category;
    std::string tooltip;
    PropertyKind kind = PropertyKind::Struct;
    TypeId valueTypeId = 0;
    f64 minValue = -std::numeric_limits<f64>::infinity();
    f64 maxValue = std::numeric_limits<f64>::infinity();
    bool hasRange = false;
    PropertyFlags flags = PropertyFlags::None;
    std::vector<EnumEntry> enumEntries;

    std::function<void*(void*)> mutablePtr;
    std::function<const void*(const void*)> constPtr;
    std::function<i64(const void*)> getEnum;
    std::function<void(void*, i64)> setEnum;

    [[nodiscard]] bool isReadOnly() const { return hasFlag(flags, PropertyFlags::ReadOnly); }
    [[nodiscard]] bool isColor() const { return hasFlag(flags, PropertyFlags::Color); }
    [[nodiscard]] bool isTransient() const { return hasFlag(flags, PropertyFlags::Transient); }
    [[nodiscard]] std::string_view enumName(i64 value) const;
    [[nodiscard]] const EnumEntry* findEnum(std::string_view entryName) const;
};

/// Runtime metadata describing a reflected struct or component (UE5 UStruct-inspired).
struct TypeInfo {
    TypeId id = 0;
    std::string name;
    usize size = 0;
    std::vector<PropertyInfo> properties;

    [[nodiscard]] const PropertyInfo* findProperty(std::string_view propName) const;
};

namespace detail {

template <class M>
constexpr PropertyKind deduceKind() {
    using T = std::remove_cvref_t<M>;
    if constexpr (std::is_same_v<T, bool>) {
        return PropertyKind::Bool;
    } else if constexpr (std::is_same_v<T, i32>) {
        return PropertyKind::Int32;
    } else if constexpr (std::is_same_v<T, u32>) {
        return PropertyKind::UInt32;
    } else if constexpr (std::is_same_v<T, f32>) {
        return PropertyKind::Float32;
    } else if constexpr (std::is_same_v<T, f64>) {
        return PropertyKind::Float64;
    } else if constexpr (std::is_same_v<T, Vec2>) {
        return PropertyKind::Vec2;
    } else if constexpr (std::is_same_v<T, Vec3>) {
        return PropertyKind::Vec3;
    } else if constexpr (std::is_same_v<T, Vec4>) {
        return PropertyKind::Vec4;
    } else if constexpr (std::is_same_v<T, Quat>) {
        return PropertyKind::Quat;
    } else if constexpr (std::is_same_v<T, std::string>) {
        return PropertyKind::String;
    } else if constexpr (std::is_enum_v<T>) {
        return PropertyKind::Enum;
    } else {
        return PropertyKind::Struct;
    }
}

}  // namespace detail

class TypeRegistry;

/// Fluent builder for registering properties and metadata on a reflected type.
template <class T>
class TypeBuilder {
public:
    explicit TypeBuilder(TypeInfo& info) : info_(&info) {}

    template <class M>
    TypeBuilder& property(std::string name, M T::* member) {
        PropertyInfo prop;
        prop.name = name;
        prop.displayName = std::move(name);
        prop.kind = detail::deduceKind<M>();
        prop.valueTypeId = typeId<std::remove_cvref_t<M>>();
        prop.mutablePtr = [member](void* obj) -> void* {
            return &(static_cast<T*>(obj)->*member);
        };
        prop.constPtr = [member](const void* obj) -> const void* {
            return &(static_cast<const T*>(obj)->*member);
        };
        if constexpr (std::is_enum_v<std::remove_cvref_t<M>>) {
            using EnumT = std::remove_cvref_t<M>;
            prop.getEnum = [member](const void* obj) -> i64 {
                return static_cast<i64>(static_cast<const T*>(obj)->*member);
            };
            prop.setEnum = [member](void* obj, i64 value) {
                static_cast<T*>(obj)->*member = static_cast<EnumT>(value);
            };
        }
        info_->properties.push_back(std::move(prop));
        return *this;
    }

    /// Sets a custom human-readable label for the last added property.
    TypeBuilder& displayName(std::string label) {
        if (!info_->properties.empty()) {
            info_->properties.back().displayName = std::move(label);
        }
        return *this;
    }

    /// Groups the last added property under a category (e.g., "Light", "Physics").
    TypeBuilder& category(std::string cat) {
        if (!info_->properties.empty()) {
            info_->properties.back().category = std::move(cat);
        }
        return *this;
    }

    TypeBuilder& tooltip(std::string text) {
        if (!info_->properties.empty()) {
            info_->properties.back().tooltip = std::move(text);
        }
        return *this;
    }

    /// Clamping / UI slider range for the last added numeric property.
    TypeBuilder& range(f64 minVal, f64 maxVal) {
        if (!info_->properties.empty()) {
            info_->properties.back().minValue = minVal;
            info_->properties.back().maxValue = maxVal;
            info_->properties.back().hasRange = true;
        }
        return *this;
    }

    TypeBuilder& readOnly() {
        if (!info_->properties.empty()) {
            info_->properties.back().flags |= PropertyFlags::ReadOnly;
        }
        return *this;
    }

    TypeBuilder& color() {
        if (!info_->properties.empty()) {
            info_->properties.back().flags |= PropertyFlags::Color;
        }
        return *this;
    }

    TypeBuilder& transient() {
        if (!info_->properties.empty()) {
            info_->properties.back().flags |= PropertyFlags::Transient;
        }
        return *this;
    }

    /// Declares named values for the last added enum property.
    template <class EnumT>
    TypeBuilder& enumValue(std::string name, EnumT value) {
        if (!info_->properties.empty()) {
            info_->properties.back().enumEntries.push_back({std::move(name), static_cast<i64>(value)});
        }
        return *this;
    }

private:
    TypeInfo* info_;
};

/// Registry of reflected types, keyed by cross-plugin stable TypeId and by name.
class TypeRegistry {
public:
    template <class T>
    TypeBuilder<T> registerType(std::string name = std::string(typeName<T>())) {
        const TypeId id = typeId<T>();
        auto& slot = types_[id];
        if (!slot) {
            slot = std::make_unique<TypeInfo>();
        }
        slot->id = id;
        slot->name = name;
        slot->size = sizeof(T);
        slot->properties.clear();
        byName_[std::move(name)] = id;
        return TypeBuilder<T>(*slot);
    }

    template <class T>
    [[nodiscard]] const TypeInfo* find() const {
        return find(typeId<T>());
    }

    [[nodiscard]] const TypeInfo* find(TypeId id) const;
    [[nodiscard]] const TypeInfo* findByName(std::string_view name) const;
    [[nodiscard]] usize size() const { return types_.size(); }

private:
    std::unordered_map<TypeId, std::unique_ptr<TypeInfo>> types_;
    std::unordered_map<std::string, TypeId> byName_;
};

/// Serializes a reflected object to a JSON object (skipping Transient properties).
[[nodiscard]] json::Value toJson(const TypeRegistry& registry, const TypeInfo& type,
                                 const void* instance);

/// Populates a reflected object from a JSON object (respecting numeric ranges and
/// enum names/integers; unknown keys are ignored).
[[nodiscard]] Result<> fromJson(const TypeRegistry& registry, const TypeInfo& type, void* instance,
                                const json::Value& value);

template <class T>
[[nodiscard]] Result<json::Value> toJson(const TypeRegistry& registry, const T& instance) {
    const TypeInfo* info = registry.find<T>();
    if (info == nullptr) {
        return fail("type '{}' is not registered in TypeRegistry", typeName<T>());
    }
    return toJson(registry, *info, &instance);
}

template <class T>
[[nodiscard]] Result<> fromJson(const TypeRegistry& registry, T& instance, const json::Value& value) {
    const TypeInfo* info = registry.find<T>();
    if (info == nullptr) {
        return fail("type '{}' is not registered in TypeRegistry", typeName<T>());
    }
    return fromJson(registry, *info, &instance, value);
}

}  // namespace phi::reflect
