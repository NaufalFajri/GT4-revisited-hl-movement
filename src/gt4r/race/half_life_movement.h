#pragma once

#include "gt4r/race/simulation.h"

namespace gt4r::sim {
class RoadGround;
}

namespace gt4r::race {

struct HalfLifeInput {
    float forward = 0, side = 0;
    float look_x = 0, look_y = 0;
    bool jump = false, jump_pressed = false, crouch = false, sprint = false;
};

struct HalfLifeMotion {
    Vec3 position;
    Vec3 velocity;
    float heading = 0;
    int surface = 0;
    bool grounded = false;
    bool footstep = false;
    bool landed = false;
};

class HalfLifeMovement {
public:
    void reset(const CarState& car, const sim::RoadGround& ground);
    void set_noclip(bool on);
    bool noclip() const { return noclip_; }
    HalfLifeMotion step(const HalfLifeInput& input, const sim::RoadGround& ground, float dt);
    Vec3 view_direction() const;
    float view_height() const;

private:
    Vec3 position_, velocity_;
    float heading_ = 0, pitch_ = 0, step_distance_ = 0, jump_buffer_seconds_ = 0;
    int surface_ = 0;
    bool grounded_ = false, crouched_ = false, noclip_ = false, initialized_ = false;
};

} // namespace gt4r::race
