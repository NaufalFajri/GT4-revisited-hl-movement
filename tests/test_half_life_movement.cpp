#include "test_framework.h"

#include "gt4r/race/half_life_movement.h"
#include "gt4r/sim/ground.h"

#include <cmath>
#include <utility>

using namespace gt4r;

namespace {

course::Runway flat_road(u8 material) {
    course::Runway road;
    road.min = {-20, 0, -20}, road.max = {20, 0, 120};
    road.vertices = {{{-20, 0, -20}}, {{20, 0, -20}}, {{20, 0, 120}}, {{-20, 0, 120}}};
    road.triangles = {{{0, 2, 1}, material, 0, 0}, {{0, 3, 2}, material, 0, 0}};
    course::Runway::Cluster cluster;
    cluster.triangles = {0, 1};
    road.clusters.push_back(std::move(cluster));
    return road;
}

race::CarState character_start() {
    race::CarState car;
    car.position = {0, 0, 0};
    car.forward = {0, 0, 1};
    car.up = {0, 1, 0};
    car.right = {1, 0, 0};
    return car;
}

} // namespace

TEST(half_life_movement_walk_jump_and_surface) {
    const course::Runway road = flat_road(3);
    const sim::RoadGround ground(road);
    race::HalfLifeMovement movement;
    movement.reset(character_start(), ground);
    race::HalfLifeInput input;
    input.forward = 1;
    bool stepped = false;
    race::HalfLifeMotion state;
    for (int i = 0; i < 60; ++i) {
        state = movement.step(input, ground, 1.0f / 60.0f);
        stepped = stepped || state.footstep;
    }
    CHECK(state.position.z > 3.0f);
    CHECK(state.grounded && state.surface == 3 && stepped);

    input = {};
    input.jump = true;
    state = movement.step(input, ground, 1.0f / 60.0f);
    CHECK(!state.grounded && state.velocity.y > 0 && state.position.y > 0);
    input.jump = false;
    bool landed = false;
    for (int i = 0; i < 90; ++i) {
        state = movement.step(input, ground, 1.0f / 60.0f);
        landed = landed || state.landed;
    }
    CHECK(state.grounded && std::fabs(state.position.y) < 1e-4f);
    CHECK(landed);
}

TEST(half_life_movement_uses_pb_ground_braking) {
    const course::Runway road = flat_road(3);
    const sim::RoadGround ground(road);
    race::CarState car = character_start();
    car.velocity = {1.0f, 0, 0};
    race::HalfLifeMovement movement;
    movement.reset(car, ground);

    const race::HalfLifeMotion state = movement.step({}, ground, 1.0f / 60.0f);
    CHECK(std::fabs(state.velocity.x - 0.873f) < 0.001f);
}

TEST(half_life_movement_strafe_directions) {
    const course::Runway road = flat_road(3);
    const sim::RoadGround ground(road);
    race::HalfLifeInput input;
    race::HalfLifeMovement left;
    left.reset(character_start(), ground);
    input.side = -1;
    CHECK(left.step(input, ground, 1.0f / 60.0f).position.x > 0);

    race::HalfLifeMovement right;
    right.reset(character_start(), ground);
    input.side = 1;
    CHECK(right.step(input, ground, 1.0f / 60.0f).position.x < 0);
}

TEST(half_life_movement_crouch_lowers_view_and_speed) {
    const course::Runway road = flat_road(3);
    const sim::RoadGround ground(road);
    race::HalfLifeMovement standing;
    race::HalfLifeMovement crouching;
    standing.reset(character_start(), ground);
    crouching.reset(character_start(), ground);

    race::HalfLifeInput input;
    input.forward = 1;
    race::HalfLifeMotion standing_state, crouching_state;
    for (int i = 0; i < 60; ++i) {
        input.crouch = false;
        standing_state = standing.step(input, ground, 1.0f / 60.0f);
        input.crouch = true;
        crouching_state = crouching.step(input, ground, 1.0f / 60.0f);
    }

    CHECK(crouching.view_height() < standing.view_height());
    CHECK(crouching_state.position.z < standing_state.position.z);
}

TEST(half_life_movement_sprint_increases_ground_speed) {
    const course::Runway road = flat_road(3);
    const sim::RoadGround ground(road);
    race::HalfLifeMovement running;
    race::HalfLifeMovement sprinting;
    running.reset(character_start(), ground);
    sprinting.reset(character_start(), ground);

    race::HalfLifeInput input;
    input.forward = 1;
    race::HalfLifeMotion running_state, sprinting_state;
    for (int i = 0; i < 60; ++i) {
        running_state = running.step(input, ground, 1.0f / 60.0f);
        input.sprint = true;
        sprinting_state = sprinting.step(input, ground, 1.0f / 60.0f);
    }

    CHECK(sprinting_state.position.z > running_state.position.z);
}

TEST(half_life_movement_backward_jump_exploits_speed_cap) {
    const course::Runway road = flat_road(3);
    const sim::RoadGround ground(road);
    race::CarState car = character_start();
    car.velocity = {0, 0, 6.1f};
    race::HalfLifeMovement movement;
    movement.reset(car, ground);

    race::HalfLifeInput input;
    input.forward = 0;
    input.jump = true;
    input.crouch = true;
    input.look_x = 3.14159265358979323846f / 0.0025f;
    const race::HalfLifeMotion state = movement.step(input, ground, 1.0f / 60.0f);
    CHECK(!state.grounded);
    CHECK(std::hypot(state.velocity.x, state.velocity.z) > 6.1f);
}

TEST(half_life_movement_buffers_wheel_jump_until_landing) {
    const course::Runway road = flat_road(3);
    const sim::RoadGround ground(road);
    race::HalfLifeMovement movement;
    movement.reset(character_start(), ground);

    race::HalfLifeInput input;
    input.jump_pressed = true;
    race::HalfLifeMotion state = movement.step(input, ground, 1.0f / 60.0f);
    CHECK(!state.grounded);

    bool was_grounded = false, sent_buffered_jump = false;
    int takeoffs = 1;
    for (int i = 0; i < 50; ++i) {
        input.jump_pressed = !sent_buffered_jump && !state.grounded && state.velocity.y < 0 && state.position.y < 0.08f;
        sent_buffered_jump = sent_buffered_jump || input.jump_pressed;
        state = movement.step(input, ground, 1.0f / 60.0f);
        if (was_grounded && !state.grounded) ++takeoffs;
        was_grounded = state.grounded;
    }

    CHECK(takeoffs >= 2);
}

TEST(half_life_movement_holds_jump_for_bunnyhop) {
    const course::Runway road = flat_road(3);
    const sim::RoadGround ground(road);
    race::HalfLifeMovement movement;
    movement.reset(character_start(), ground);

    race::HalfLifeInput input;
    input.forward = 1;
    input.sprint = true;
    input.jump = true;
    bool was_grounded = true;
    int takeoffs = 0;
    for (int i = 0; i < 120; ++i) {
        const race::HalfLifeMotion state = movement.step(input, ground, 1.0f / 60.0f);
        if (was_grounded && !state.grounded) ++takeoffs;
        was_grounded = state.grounded;
    }

    CHECK(takeoffs >= 2);
}

TEST(half_life_movement_noclip_ignores_gravity_and_ground) {
    const course::Runway road = flat_road(3);
    const sim::RoadGround ground(road);
    race::HalfLifeMovement movement;
    movement.reset(character_start(), ground);
    movement.set_noclip(true);

    race::HalfLifeInput input;
    input.forward = 1;
    input.jump = true;
    race::HalfLifeMotion state;
    for (int i = 0; i < 30; ++i) state = movement.step(input, ground, 1.0f / 60.0f);
    CHECK(movement.noclip());
    CHECK(state.position.y > 1.0f && state.position.z > 1.0f);
    CHECK(!state.grounded && !state.landed && !state.footstep);

    input = {};
    const float vertical_speed = movement.step(input, ground, 1.0f / 60.0f).velocity.y;
    CHECK(vertical_speed > 0);
    movement.set_noclip(false);
    state = movement.step(input, ground, 1.0f / 60.0f);
    CHECK(!movement.noclip() && state.velocity.y < vertical_speed);
}
