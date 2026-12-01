#include "gt4r/race/half_life_movement.h"

#include "gt4r/sim/ground.h"

#include <algorithm>
#include <cmath>

namespace gt4r::race {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kLookSensitivity = 0.0025f;
constexpr float kNormalSpeed = 361.9f / 100.0f;
constexpr float kSprintSpeed = 609.6f / 100.0f;
constexpr float kCrouchSpeed = kNormalSpeed / 3.0f;
constexpr float kJumpBoostInputSpeed = 857.25f / 100.0f;
constexpr float kStandingViewHeight = 65.0f / 39.37f;
constexpr float kCrouchedViewHeight = 28.0f / 39.37f;
constexpr float kGroundAcceleration = 10.0f;
constexpr float kAirAcceleration = 10.0f;
constexpr float kAirWishSpeedCap = 57.15f / 100.0f;
constexpr float kGroundFriction = 4.0f;
constexpr float kGroundBrakingDeceleration = 190.5f / 100.0f;
constexpr float kGravity = 1143.0f / 100.0f;
constexpr float kJumpSpeed = 304.8f / 100.0f;
constexpr float kMaxVelocity = 6667.5f / 100.0f;
constexpr float kNoclipSpeed = 320.0f * 5.0f / 100.0f;
constexpr float kNoclipAcceleration = 5.0f;
constexpr float kPlayerRadius = 0.35f;
constexpr float kStepLength = 1.7f;
constexpr float kBackwardBoostAngle = 0.6981f;
constexpr float kJumpBufferSeconds = 0.2f;

float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float length(const Vec3& v) { return std::sqrt(dot(v, v)); }
Vec3 scale(const Vec3& v, float s) { return {v.x * s, v.y * s, v.z * s}; }
Vec3 add(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }

} // namespace

void HalfLifeMovement::reset(const CarState& car, const sim::RoadGround& ground) {
    position_ = car.position;
    velocity_ = car.velocity;
    heading_ = std::atan2(car.forward.x, car.forward.z);
    pitch_ = step_distance_ = jump_buffer_seconds_ = 0;
    surface_ = 0;
    grounded_ = crouched_ = noclip_ = false;
    sim::GroundHit hit;
    if (ground.cast_down({position_.x, position_.y + 100.0f, position_.z}, hit) && std::fabs(position_.y - hit.point.y) < 1.0f) {
        position_.y = hit.point.y;
        if (velocity_.y < 0) velocity_.y = 0;
        grounded_ = true;
        surface_ = sim::surface_index(hit.material, hit.flags);
    }
    initialized_ = true;
}

void HalfLifeMovement::set_noclip(bool on) {
    noclip_ = on;
    jump_buffer_seconds_ = 0;
    if (on) grounded_ = false;
}

HalfLifeMotion HalfLifeMovement::step(const HalfLifeInput& input, const sim::RoadGround& ground, float dt) {
    if (!initialized_) return {};
    crouched_ = input.crouch;
    heading_ = std::remainder(heading_ + input.look_x * kLookSensitivity, 2.0f * kPi);
    pitch_ = std::clamp(pitch_ - input.look_y * kLookSensitivity, -1.35f, 1.35f);
    if (input.jump_pressed) jump_buffer_seconds_ = kJumpBufferSeconds;
    else jump_buffer_seconds_ = std::max(0.0f, jump_buffer_seconds_ - dt);

    const float forward_x = std::sin(heading_), forward_z = std::cos(heading_);
    const float facing_x = forward_x, facing_z = forward_z;
    const float right_x = -forward_z, right_z = forward_x;
    float wish_x = forward_x * input.forward + right_x * input.side;
    float wish_z = forward_z * input.forward + right_z * input.side;
    const float wish_length = std::hypot(wish_x, wish_z);
    const float move_scale = wish_length > 1.0f ? 1.0f / wish_length : 1.0f;
    wish_x *= move_scale, wish_z *= move_scale;
    const float max_speed = crouched_ ? kCrouchSpeed : input.sprint ? kSprintSpeed : kNormalSpeed;
    const float wish_speed = max_speed * std::min(wish_length, 1.0f);

    if (noclip_) {
        const float sin_pitch = std::sin(pitch_), cos_pitch = std::cos(pitch_);
        const Vec3 forward{forward_x * cos_pitch, sin_pitch, forward_z * cos_pitch};
        const Vec3 right{-forward_z, 0, forward_x};
        const Vec3 up{-forward_x * sin_pitch, cos_pitch, -forward_z * sin_pitch};
        Vec3 wish = add(scale(forward, input.forward), scale(right, input.side));
        wish = add(wish, scale(up, float(input.jump) - float(input.crouch)));
        const float magnitude = length(wish);
        const float noclip_speed = kNoclipSpeed * (input.sprint ? 2.0f : 1.0f);
        const float noclip_wish_speed = std::min(magnitude * noclip_speed, noclip_speed);
        if (magnitude > 0 && noclip_wish_speed > 0) {
            const Vec3 wish_direction = scale(wish, 1.0f / magnitude);
            const float add_speed = noclip_wish_speed - dot(velocity_, wish_direction);
            if (add_speed > 0) {
                const float acceleration = std::min(add_speed, kNoclipAcceleration * noclip_wish_speed * dt);
                velocity_ = add(velocity_, scale(wish_direction, acceleration));
            }
        }
        const float speed = length(velocity_);
        if (speed < 1.0f) {
            velocity_ = {};
        } else {
            const float control = std::max(speed, noclip_speed * 0.25f);
            const float new_speed = std::max(0.0f, speed - control * kGroundFriction * dt);
            velocity_ = scale(velocity_, new_speed / speed);
        }
        velocity_.x = std::clamp(velocity_.x, -kMaxVelocity, kMaxVelocity);
        velocity_.y = std::clamp(velocity_.y, -kMaxVelocity, kMaxVelocity);
        velocity_.z = std::clamp(velocity_.z, -kMaxVelocity, kMaxVelocity);
        position_ = add(position_, scale(velocity_, dt));
        grounded_ = false;
        step_distance_ = 0;
        return {position_, velocity_, heading_, surface_, false, false, false};
    }

    if (grounded_) {
        const float horizontal_speed = std::hypot(velocity_.x, velocity_.z);
        if (horizontal_speed > 0) {
            const float braking = std::max(horizontal_speed, kGroundBrakingDeceleration);
            const float drop = braking * kGroundFriction * dt;
            const float reduced = std::max(0.0f, horizontal_speed - drop) / horizontal_speed;
            velocity_.x *= reduced, velocity_.z *= reduced;
        }
    } else {
        velocity_.y -= kGravity * dt * 0.5f;
    }

    if (wish_speed > 0) {
        const float current = velocity_.x * wish_x + velocity_.z * wish_z;
        const float allowed_speed = grounded_ ? wish_speed : std::min(wish_speed, kAirWishSpeedCap);
        const float add_speed = allowed_speed - current;
        if (add_speed > 0) {
            const float acceleration = std::min(add_speed, (grounded_ ? kGroundAcceleration : kAirAcceleration) * wish_speed * dt);
            velocity_.x += wish_x * acceleration, velocity_.z += wish_z * acceleration;
        }
    }
    if ((input.jump || jump_buffer_seconds_ > 0) && grounded_) {
        velocity_.y = kJumpSpeed;
        const float boost_percent = input.sprint || crouched_ ? 0.1f : 0.5f;
        const float forward_input = (wish_x * facing_x + wish_z * facing_z) * kJumpBoostInputSpeed;
        const float input_magnitude = std::hypot(wish_x, wish_z) * kJumpBoostInputSpeed;
        float speed_addition = std::fabs(forward_input * boost_percent);
        const float current_speed = std::hypot(velocity_.x, velocity_.z);
        const float target_speed = max_speed * (1.0f + boost_percent);
        const float boosted_speed = speed_addition + current_speed;
        if (boosted_speed > target_speed) speed_addition -= boosted_speed - target_speed;
        if (forward_input < -input_magnitude * std::sin(kBackwardBoostAngle)) speed_addition *= -1.0f;

        const float boosted_x = velocity_.x + facing_x * speed_addition;
        const float boosted_z = velocity_.z + facing_z * speed_addition;
        if (std::hypot(boosted_x, boosted_z) > current_speed) {
            velocity_.x = boosted_x;
            velocity_.z = boosted_z;
        }
        grounded_ = false;
        jump_buffer_seconds_ = 0;
    }

    velocity_.x = std::clamp(velocity_.x, -kMaxVelocity, kMaxVelocity);
    velocity_.y = std::clamp(velocity_.y, -kMaxVelocity, kMaxVelocity);
    velocity_.z = std::clamp(velocity_.z, -kMaxVelocity, kMaxVelocity);
    Vec3 next = add(position_, scale(velocity_, dt));
    if (!grounded_) velocity_.y -= kGravity * dt * 0.5f;
    sim::GroundHit hit;
    const bool has_ground = ground.cast_down({next.x, next.y + 100.0f, next.z}, hit);
    bool landed = false;
    if (has_ground && next.y <= hit.point.y && velocity_.y <= 0) {
        landed = !grounded_;
        next.y = hit.point.y;
        velocity_.y = 0;
        grounded_ = true;
        surface_ = sim::surface_index(hit.material, hit.flags);
    } else {
        grounded_ = false;
    }

    sim::RoadGround::WallHit wall;
    if (ground.nearest_wall(next, kPlayerRadius, wall) && wall.distance < kPlayerRadius) {
        const float push = kPlayerRadius - wall.distance;
        next.x += wall.normal.x * push, next.z += wall.normal.z * push;
        const float inward = velocity_.x * wall.normal.x + velocity_.z * wall.normal.z;
        if (inward < 0) velocity_.x -= wall.normal.x * inward, velocity_.z -= wall.normal.z * inward;
    }

    const float horizontal_step = std::hypot(next.x - position_.x, next.z - position_.z);
    if (grounded_ && std::hypot(velocity_.x, velocity_.z) > 1.0f) {
        step_distance_ += horizontal_step;
    } else {
        step_distance_ = 0;
    }
    const bool footstep = grounded_ && step_distance_ >= kStepLength;
    if (footstep) step_distance_ = std::fmod(step_distance_, kStepLength);
    position_ = next;
    return {position_, velocity_, heading_, surface_, grounded_, footstep, landed};
}

Vec3 HalfLifeMovement::view_direction() const {
    const float horizontal = std::cos(pitch_);
    return {std::sin(heading_) * horizontal, std::sin(pitch_), std::cos(heading_) * horizontal};
}

float HalfLifeMovement::view_height() const { return crouched_ ? kCrouchedViewHeight : kStandingViewHeight; }

} // namespace gt4r::race
