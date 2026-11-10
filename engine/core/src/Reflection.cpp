#include <phi/core/Reflection.hpp>

#include <algorithm>
#include <cmath>

namespace phi::reflect {

namespace {

f64 clampIfRanged(const PropertyInfo& prop, f64 v) {
    if (!std::isfinite(v)) {
        return prop.hasRange ? prop.minValue : 0.0;
    }
    return prop.hasRange ? std::clamp(v, prop.minValue, prop.maxValue) : v;
}

template <int N, class VecT>
json::Value vecToJson(const VecT& v) {
    json::Array arr;
    arr.reserve(N);
    for (int i = 0; i < N; ++i) {
        arr.emplace_back(static_cast<f64>(v[i]));
    }
    return json::Value(std::move(arr));
}

template <int N, class VecT>
Result<> jsonToVec(const json::Value& val, VecT& out, std::string_view name) {
    if (!val.isArray() || val.size() != static_cast<usize>(N)) {
        return fail("property '{}' expects an array of {} numbers", name, N);
    }
    for (int i = 0; i < N; ++i) {
        if (!val[static_cast<usize>(i)].isNumber()) {
            return fail("property '{}' element {} must be a number", name, i);
        }
        const f64 n = val[static_cast<usize>(i)].asNumber();
        if (!std::isfinite(n)) {
            return fail("property '{}' element {} is not finite", name, i);
        }
        out[i] = static_cast<f32>(n);
    }
    return {};
}

}  // namespace

std::string_view PropertyInfo::enumName(i64 value) const {
    for (const EnumEntry& entry : enumEntries) {
        if (entry.value == value) {
            return entry.name;
        }
    }
    return {};
}

const EnumEntry* PropertyInfo::findEnum(std::string_view entryName) const {
    for (const EnumEntry& entry : enumEntries) {
        if (entry.name == entryName) {
            return &entry;
        }
    }
    return nullptr;
}

const PropertyInfo* TypeInfo::findProperty(std::string_view propName) const {
    for (const PropertyInfo& prop : properties) {
        if (prop.name == propName) {
            return &prop;
        }
    }
    return nullptr;
}

const TypeInfo* TypeRegistry::find(TypeId id) const {
    const auto it = types_.find(id);
    return it != types_.end() ? it->second.get() : nullptr;
}

const TypeInfo* TypeRegistry::findByName(std::string_view name) const {
    const auto it = byName_.find(std::string(name));
    return it != byName_.end() ? find(it->second) : nullptr;
}

json::Value toJson(const TypeRegistry& registry, const TypeInfo& type, const void* instance) {
    json::Object object;
    object.reserve(type.properties.size());
    for (const PropertyInfo& prop : type.properties) {
        if (prop.isTransient()) {
            continue;
        }
        const void* ptr = prop.constPtr(instance);
        switch (prop.kind) {
            case PropertyKind::Bool:
                object.emplace_back(prop.name, json::Value(*static_cast<const bool*>(ptr)));
                break;
            case PropertyKind::Int32:
                object.emplace_back(prop.name, json::Value(static_cast<f64>(*static_cast<const i32*>(ptr))));
                break;
            case PropertyKind::UInt32:
                object.emplace_back(prop.name, json::Value(static_cast<f64>(*static_cast<const u32*>(ptr))));
                break;
            case PropertyKind::Float32:
                object.emplace_back(prop.name, json::Value(static_cast<f64>(*static_cast<const f32*>(ptr))));
                break;
            case PropertyKind::Float64:
                object.emplace_back(prop.name, json::Value(*static_cast<const f64*>(ptr)));
                break;
            case PropertyKind::Vec2:
                object.emplace_back(prop.name, vecToJson<2>(*static_cast<const Vec2*>(ptr)));
                break;
            case PropertyKind::Vec3:
                object.emplace_back(prop.name, vecToJson<3>(*static_cast<const Vec3*>(ptr)));
                break;
            case PropertyKind::Vec4:
                object.emplace_back(prop.name, vecToJson<4>(*static_cast<const Vec4*>(ptr)));
                break;
            case PropertyKind::Quat: {
                const Quat& q = *static_cast<const Quat*>(ptr);
                object.emplace_back(prop.name,
                                    json::Value(json::Array{static_cast<f64>(q.w), static_cast<f64>(q.x),
                                                            static_cast<f64>(q.y), static_cast<f64>(q.z)}));
                break;
            }
            case PropertyKind::String:
                object.emplace_back(prop.name, json::Value(*static_cast<const std::string*>(ptr)));
                break;
            case PropertyKind::Enum: {
                const i64 val = prop.getEnum(instance);
                const std::string_view label = prop.enumName(val);
                if (!label.empty()) {
                    object.emplace_back(prop.name, json::Value(std::string(label)));
                } else {
                    object.emplace_back(prop.name, json::Value(static_cast<f64>(val)));
                }
                break;
            }
            case PropertyKind::Struct: {
                if (const TypeInfo* nested = registry.find(prop.valueTypeId)) {
                    object.emplace_back(prop.name, toJson(registry, *nested, ptr));
                }
                break;
            }
        }
    }
    return json::Value(std::move(object));
}

Result<> fromJson(const TypeRegistry& registry, const TypeInfo& type, void* instance,
                  const json::Value& value) {
    if (!value.isObject()) {
        return fail("expected a JSON object for reflected type '{}'", type.name);
    }
    for (const PropertyInfo& prop : type.properties) {
        if (prop.isTransient()) {
            continue;
        }
        const json::Value* field = value.find(prop.name);
        if (field == nullptr || field->isNull()) {
            continue;
        }
        void* ptr = prop.mutablePtr(instance);
        switch (prop.kind) {
            case PropertyKind::Bool:
                if (!field->isBool()) {
                    return fail("property '{}' expects a boolean", prop.name);
                }
                *static_cast<bool*>(ptr) = field->asBool();
                break;
            case PropertyKind::Int32:
                if (!field->isNumber()) {
                    return fail("property '{}' expects a number", prop.name);
                }
                *static_cast<i32*>(ptr) = static_cast<i32>(std::llround(clampIfRanged(prop, field->asNumber())));
                break;
            case PropertyKind::UInt32:
                if (!field->isNumber()) {
                    return fail("property '{}' expects a number", prop.name);
                }
                *static_cast<u32*>(ptr) =
                    static_cast<u32>(std::max<i64>(0, std::llround(clampIfRanged(prop, field->asNumber()))));
                break;
            case PropertyKind::Float32:
                if (!field->isNumber()) {
                    return fail("property '{}' expects a number", prop.name);
                }
                *static_cast<f32*>(ptr) = static_cast<f32>(clampIfRanged(prop, field->asNumber()));
                break;
            case PropertyKind::Float64:
                if (!field->isNumber()) {
                    return fail("property '{}' expects a number", prop.name);
                }
                *static_cast<f64*>(ptr) = clampIfRanged(prop, field->asNumber());
                break;
            case PropertyKind::Vec2:
                if (auto res = jsonToVec<2>(*field, *static_cast<Vec2*>(ptr), prop.name); !res) {
                    return res;
                }
                break;
            case PropertyKind::Vec3:
                if (auto res = jsonToVec<3>(*field, *static_cast<Vec3*>(ptr), prop.name); !res) {
                    return res;
                }
                break;
            case PropertyKind::Vec4:
                if (auto res = jsonToVec<4>(*field, *static_cast<Vec4*>(ptr), prop.name); !res) {
                    return res;
                }
                break;
            case PropertyKind::Quat: {
                if (!field->isArray() || field->size() != 4) {
                    return fail("property '{}' expects a 4-element quaternion [w, x, y, z]", prop.name);
                }
                Quat q{1.0f, 0.0f, 0.0f, 0.0f};
                for (usize i = 0; i < 4; ++i) {
                    if (!(*field)[i].isNumber() || !std::isfinite((*field)[i].asNumber())) {
                        return fail("property '{}' quaternion component {} must be finite", prop.name, i);
                    }
                }
                q.w = static_cast<f32>((*field)[0].asNumber());
                q.x = static_cast<f32>((*field)[1].asNumber());
                q.y = static_cast<f32>((*field)[2].asNumber());
                q.z = static_cast<f32>((*field)[3].asNumber());
                const f32 len = glm::length(q);
                if (len <= 1e-6f) {
                    return fail("property '{}' has a zero-length quaternion", prop.name);
                }
                *static_cast<Quat*>(ptr) = q / len;
                break;
            }
            case PropertyKind::String:
                if (!field->isString()) {
                    return fail("property '{}' expects a string", prop.name);
                }
                *static_cast<std::string*>(ptr) = std::string(field->asString());
                break;
            case PropertyKind::Enum:
                if (field->isString()) {
                    const EnumEntry* entry = prop.findEnum(field->asString());
                    if (entry == nullptr) {
                        return fail("property '{}': unknown enum value '{}'", prop.name, field->asString());
                    }
                    prop.setEnum(instance, entry->value);
                } else if (field->isNumber()) {
                    prop.setEnum(instance, static_cast<i64>(std::llround(field->asNumber())));
                } else {
                    return fail("property '{}' expects an enum name or integer", prop.name);
                }
                break;
            case PropertyKind::Struct:
                if (const TypeInfo* nested = registry.find(prop.valueTypeId)) {
                    if (auto res = fromJson(registry, *nested, ptr, *field); !res) {
                        return res;
                    }
                }
                break;
        }
    }
    return {};
}

}  // namespace phi::reflect
