#pragma once

#include "engine.h"

// Movement against the voxel world on the CPU: the player on foot and the
// drill vehicle. Bodies are upright boxes in metres; the voxels come from the
// engine's Nearby readback (a frame or two old, which only shows as a frame's
// delay before new holes can be walked into).

struct Body {
    float pos[3] = {};   // metres, middle of the underside
    float vel[3] = {};   // metres per second
    float halfWidth = 0.3f;
    float height = 1.8f;
    float stepUp = 0.45f;  // ledges this high are climbed without jumping
    bool onGround = false;
    float water = 0.0f;    // share of the body in water, 0..1
    bool inLava = false;
};

// Solid for movement: rock, basalt, magma, sources. Air, water and lava are not.
bool solidMaterial(uint8_t cell);

// Moves the body by its velocity over dt, sliding along walls, climbing
// steps and landing on floors. False (and no move) if the voxels around the
// body are not known yet.
bool moveBody(Body& body, const Nearby& world, float voxelSize, float dt);

// How far (metres, at most maxDistance) from a point toward a direction
// before rock or lava, for keeping a following camera out of walls.
float clearDistance(const Nearby& world, float voxelSize, const float from[3], const float dir[3], float maxDistance);

struct PlayerInput {
    float forward = 0.0f, strafe = 0.0f;  // -1..1
    bool jump = false, sprint = false, down = false;
    float yaw = 0.0f;                      // view direction, radians
};
void updatePlayer(Body& body, const PlayerInput& in, const Nearby& world, float voxelSize, float dt);

// The drill vehicle: tracks, a hull and a drill head on the nose that cuts a
// tunnel a little bigger than the hull while the drill runs.
struct Vehicle {
    Body body;
    float yaw = 0.0f;         // radians, 0 faces +z
    float drillPitch = 0.0f;  // radians, positive aims up
    float drillSpin = 0.0f;
    float speed = 0.0f;       // metres per second along yaw
    bool drilling = false;
    float drillTimer = 0.0f;
    Vehicle() {
        body.halfWidth = 0.75f;
        body.height = 1.6f;
        body.stepUp = 0.65f;
    }
};
struct VehicleInput {
    float throttle = 0.0f;  // -1..1
    float steer = 0.0f;     // -1..1, positive turns right
    bool drill = false;
    float pitchRate = 0.0f;  // radians per second for the drill's aim
};
// Drives the vehicle and, while drilling, queues a bite of rock ahead of it
// (one per flow tick, 30 a second). Returns true on a frame that bit.
bool updateVehicle(Vehicle& v, const VehicleInput& in, Engine& engine, float voxelSize, float dt);
// Where the drill bites (metres).
void drillPoint(const Vehicle& v, float out[3]);
