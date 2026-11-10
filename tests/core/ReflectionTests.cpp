#include <phi/core/Reflection.hpp>

#include <gtest/gtest.h>

using namespace phi;
using namespace phi::reflect;

namespace {

enum class LightMobility : u8 { Static = 0, Stationary = 1, Movable = 2 };

struct InnerSettings {
    f32 roughness = 0.5f;
    bool enabled = true;
};

struct SampleLight {
    std::string label = "KeyLight";
    Vec3 color{1.0f, 0.9f, 0.8f};
    f32 intensity = 2.5f;
    i32 shadowCascades = 4;
    LightMobility mobility = LightMobility::Movable;
    Quat orientation{1.0f, 0.0f, 0.0f, 0.0f};
    InnerSettings inner;
    u32 runtimeCache = 999;  // transient
};

void registerSampleTypes(TypeRegistry& reg) {
    reg.registerType<InnerSettings>("InnerSettings")
        .property("roughness", &InnerSettings::roughness)
        .range(0.0, 1.0)
        .property("enabled", &InnerSettings::enabled);

    reg.registerType<SampleLight>("SampleLight")
        .property("label", &SampleLight::label)
        .category("General")
        .property("color", &SampleLight::color)
        .category("Light")
        .color()
        .property("intensity", &SampleLight::intensity)
        .category("Light")
        .range(0.0, 100.0)
        .tooltip("Light radiance multiplier")
        .property("shadowCascades", &SampleLight::shadowCascades)
        .range(1.0, 8.0)
        .property("mobility", &SampleLight::mobility)
        .enumValue("Static", LightMobility::Static)
        .enumValue("Stationary", LightMobility::Stationary)
        .enumValue("Movable", LightMobility::Movable)
        .property("orientation", &SampleLight::orientation)
        .property("inner", &SampleLight::inner)
        .property("runtimeCache", &SampleLight::runtimeCache)
        .transient()
        .readOnly();
}

}  // namespace

TEST(Reflection, RegistersMetadataAndQueriesByTypeAndName) {
    TypeRegistry registry;
    registerSampleTypes(registry);

    const TypeInfo* byType = registry.find<SampleLight>();
    const TypeInfo* byName = registry.findByName("SampleLight");
    ASSERT_NE(byType, nullptr);
    EXPECT_EQ(byType, byName);
    EXPECT_EQ(byType->id, typeId<SampleLight>());

    const PropertyInfo* color = byType->findProperty("color");
    ASSERT_NE(color, nullptr);
    EXPECT_EQ(color->kind, PropertyKind::Vec3);
    EXPECT_TRUE(color->isColor());
    EXPECT_EQ(color->category, "Light");

    const PropertyInfo* intensity = byType->findProperty("intensity");
    ASSERT_NE(intensity, nullptr);
    EXPECT_TRUE(intensity->hasRange);
    EXPECT_DOUBLE_EQ(intensity->minValue, 0.0);
    EXPECT_DOUBLE_EQ(intensity->maxValue, 100.0);
    EXPECT_EQ(intensity->tooltip, "Light radiance multiplier");

    const PropertyInfo* cache = byType->findProperty("runtimeCache");
    ASSERT_NE(cache, nullptr);
    EXPECT_TRUE(cache->isTransient());
    EXPECT_TRUE(cache->isReadOnly());
}

TEST(Reflection, RoundTripsNestedStructsEnumsAndClampsRangesThroughJson) {
    TypeRegistry registry;
    registerSampleTypes(registry);

    SampleLight src;
    src.label = "Sun";
    src.color = Vec3(0.9f, 0.7f, 0.5f);
    src.intensity = 12.5f;
    src.shadowCascades = 6;
    src.mobility = LightMobility::Stationary;
    src.orientation = glm::angleAxis(glm::radians(90.0f), Vec3(0.0f, 1.0f, 0.0f));
    src.inner.roughness = 0.25f;
    src.inner.enabled = false;
    src.runtimeCache = 42;

    const auto encoded = toJson(registry, src);
    ASSERT_TRUE(encoded.has_value()) << encoded.error().message;
    // Transient properties are omitted.
    EXPECT_EQ(encoded->find("runtimeCache"), nullptr);
    // Enums serialize by name.
    EXPECT_EQ((*encoded)["mobility"].asString(), "Stationary");

    const std::string text = json::write(*encoded);
    const auto reparsed = json::parse(text);
    ASSERT_TRUE(reparsed.has_value());

    SampleLight dst;
    dst.runtimeCache = 777;
    const auto decoded = fromJson(registry, dst, *reparsed);
    ASSERT_TRUE(decoded.has_value()) << decoded.error().message;
    EXPECT_EQ(dst.label, "Sun");
    EXPECT_EQ(dst.color, Vec3(0.9f, 0.7f, 0.5f));
    EXPECT_FLOAT_EQ(dst.intensity, 12.5f);
    EXPECT_EQ(dst.shadowCascades, 6);
    EXPECT_EQ(dst.mobility, LightMobility::Stationary);
    EXPECT_NEAR(glm::angle(dst.orientation), glm::radians(90.0f), 1e-4f);
    EXPECT_FLOAT_EQ(dst.inner.roughness, 0.25f);
    EXPECT_FALSE(dst.inner.enabled);
    EXPECT_EQ(dst.runtimeCache, 777u);  // untouched because transient

    // Range clamping and malformed input rejection.
    const auto outOfRange = json::parse(R"({"intensity": 500.0, "shadowCascades": -3})");
    ASSERT_TRUE(outOfRange.has_value());
    ASSERT_TRUE(fromJson(registry, dst, *outOfRange).has_value());
    EXPECT_FLOAT_EQ(dst.intensity, 100.0f);
    EXPECT_EQ(dst.shadowCascades, 1);

    const auto badEnum = json::parse(R"({"mobility": "Flying"})");
    ASSERT_TRUE(badEnum.has_value());
    EXPECT_FALSE(fromJson(registry, dst, *badEnum).has_value());

    const auto zeroQuat = json::parse(R"({"orientation": [0, 0, 0, 0]})");
    ASSERT_TRUE(zeroQuat.has_value());
    EXPECT_FALSE(fromJson(registry, dst, *zeroQuat).has_value());
}
