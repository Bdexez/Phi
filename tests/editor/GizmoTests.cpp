#include <phi/editor/Gizmo.hpp>
#include <phi/render/Renderer.hpp>

#include <gtest/gtest.h>

#include <numbers>

using namespace phi;

namespace {

/// A camera at (0, 2, 10) looking at the origin, on a 640 x 360 image.
render::CameraData view() {
    const Mat4 eye = glm::inverse(glm::lookAt(Vec3(0.0f, 2.0f, 10.0f), Vec3(0.0f), Vec3(0.0f, 1.0f, 0.0f)));
    return render::makeCameraData(eye, render::Camera{}, 640.0f / 360.0f);
}

constexpr Extent2D kExtent{640, 360};

}  // namespace

TEST(Gizmo, ProjectsPointsWhereMouseRaysFindThemAgain) {
    const render::CameraData camera = view();
    const auto center = editor::projectToScreen(camera.viewProjection, Vec3(0.0f), kExtent);
    ASSERT_TRUE(center.has_value());
    EXPECT_NEAR(center->x, 320.0f, 0.5f);
    EXPECT_NEAR(center->y, 180.0f, 0.5f);  // the camera looks straight at it
    // Up in the world is up on screen: a smaller row.
    const auto above = editor::projectToScreen(camera.viewProjection, Vec3(0.0f, 1.0f, 0.0f), kExtent);
    ASSERT_TRUE(above.has_value());
    EXPECT_LT(above->y, center->y);
    // Behind the camera: nowhere on screen.
    EXPECT_FALSE(editor::projectToScreen(camera.viewProjection, Vec3(0.0f, 2.0f, 20.0f), kExtent).has_value());

    // The ray through that pixel passes through the point.
    const Vec3 point(1.5f, 0.5f, -2.0f);
    const auto pixel = editor::projectToScreen(camera.viewProjection, point, kExtent);
    ASSERT_TRUE(pixel.has_value());
    const render::Ray ray = render::rayThroughPixel(camera.viewProjection, *pixel, kExtent);
    const Vec3 toPoint = point - ray.origin;
    EXPECT_NEAR(glm::length(toPoint - ray.direction * glm::dot(toPoint, ray.direction)), 0.0f, 1e-3f);
}

TEST(Gizmo, MeasuresDragsAlongAndAroundAxes) {
    const render::CameraData camera = view();
    const Vec3 origin(0.0f);
    const Vec3 xAxis(1.0f, 0.0f, 0.0f);
    // The mouse over the point 2 m along X: the drag reads 2.
    const auto pixel = editor::projectToScreen(camera.viewProjection, Vec3(2.0f, 0.0f, 0.0f), kExtent);
    const render::Ray ray = render::rayThroughPixel(camera.viewProjection, *pixel, kExtent);
    const auto along = editor::closestOnAxis(ray, origin, xAxis);
    ASSERT_TRUE(along.has_value());
    EXPECT_NEAR(*along, 2.0f, 1e-3f);
    // Off to the side of the axis, it still reads where it is along it.
    const auto above = editor::projectToScreen(camera.viewProjection, Vec3(-1.0f, 0.4f, 0.0f), kExtent);
    EXPECT_NEAR(*editor::closestOnAxis(render::rayThroughPixel(camera.viewProjection, *above, kExtent), origin, xAxis),
                -1.0f, 0.05f);
    // Looking down the axis: no meaningful drag.
    EXPECT_FALSE(editor::closestOnAxis({Vec3(-5.0f, 0.0f, 0.0f), xAxis}, origin, xAxis).has_value());

    // Around Y, from +X: a quarter turn toward -Z reads +90 degrees.
    const Vec3 yAxis(0.0f, 1.0f, 0.0f);
    const render::Ray down{Vec3(0.0f, 5.0f, -3.0f), Vec3(0.0f, -1.0f, 0.0f)};
    const auto angle = editor::angleAround(down, origin, yAxis, xAxis);
    ASSERT_TRUE(angle.has_value());
    EXPECT_NEAR(*angle, std::numbers::pi_v<f32> / 2.0f, 1e-4f);
    // Agreeing with glm: turning X by that angle about Y lands on the hit.
    const Vec3 turned = glm::angleAxis(*angle, yAxis) * (xAxis * 3.0f);
    EXPECT_NEAR(glm::length(turned - Vec3(0.0f, 0.0f, -3.0f)), 0.0f, 1e-4f);
    // Edge-on to the plane: nothing.
    EXPECT_FALSE(editor::angleAround({Vec3(0.0f, 0.0f, 5.0f), Vec3(0.0f, 0.0f, -1.0f)}, origin, yAxis, xAxis));
}

TEST(Gizmo, SnapsAndMeasuresScreenDistances) {
    EXPECT_FLOAT_EQ(editor::snap(1.26f, 0.25f), 1.25f);
    EXPECT_FLOAT_EQ(editor::snap(-0.4f, 0.5f), -0.5f);
    EXPECT_FLOAT_EQ(editor::snap(0.37f, 0.0f), 0.37f);
    EXPECT_FLOAT_EQ(editor::distanceToSegment(Vec2(5.0f, 3.0f), Vec2(0.0f), Vec2(10.0f, 0.0f)), 3.0f);
    EXPECT_FLOAT_EQ(editor::distanceToSegment(Vec2(13.0f, 4.0f), Vec2(0.0f), Vec2(10.0f, 0.0f)), 5.0f);
    const Vec3 axis = glm::normalize(Vec3(0.3f, 1.0f, -0.2f));
    EXPECT_NEAR(glm::dot(editor::perpendicular(axis), axis), 0.0f, 1e-6f);
    EXPECT_NEAR(glm::length(editor::perpendicular(axis)), 1.0f, 1e-6f);
}
