#include "wolfvk/player_controller.h"
#include "wolfvk/game_world.h"
#include "wolfvk/world.h"

#include <math.h>
#include <stdlib.h>

/*
 * Movement follows PollKeyboardMove (WL_PLAY.C) and ControlMovement, Thrust,
 * ClipMove and TryMove (WL_AGENT.C). Speeds are in the original global units,
 * where one tile is 65536 units and one game tic is 1/70 second.
 */
#define WOLF_PLAYER_GLOBAL_UNITS_PER_TILE 65536.0f
#define WOLF_PLAYER_TICS_PER_SECOND 70.0f
#define WOLF_PLAYER_BASE_MOVE 35
#define WOLF_PLAYER_RUN_MOVE 70
#define WOLF_PLAYER_MOVE_SCALE 150
#define WOLF_PLAYER_BACK_MOVE_SCALE 100
/* PLAYERSIZE (MINDIST, 0x5800): half the side of the player's square footprint. */
#define WOLF_PLAYER_SIZE_TILES (22528.0f / 65536.0f)
/* MINACTORDIST (0x10000): the player is kept a tile away from live enemies on each axis. */
#define WOLF_PLAYER_MIN_ACTOR_DISTANCE_TILES 1.0f

/* Mouse-look is a WolfVK addition; the original turned only, with no pitch. */
#define WOLF_PLAYER_MOUSE_SENSITIVITY 0.0025f
#define WOLF_PLAYER_MAX_PITCH 1.48352986f
#define WOLF_PLAYER_MAX_FRAME_TIME 0.10f
#define WOLF_PLAYER_TWO_PI 6.28318531f

static float map_coordinate(float world_coordinate, uint16_t map_extent)
{
    return world_coordinate / WOLF_WORLD_TILE_SIZE + (float)map_extent * 0.5f;
}

/*
 * TryMove: the player's square footprint may not touch a solid tile, and its
 * centre may not come within MINACTORDIST of a live enemy on both axes. As in
 * the original, enemies are looked up by the tile they occupy or are stepping
 * into, one tile beyond the footprint.
 */
static bool player_position_is_clear(
    const WolfWorldState *world,
    const WolfActor *actors,
    uint32_t actor_count,
    float world_x,
    float world_z)
{
    const float map_x = map_coordinate(world_x, world->level.width);
    const float map_y = map_coordinate(world_z, world->level.height);
    int low_x;
    int low_y;
    int high_x;
    int high_y;

    if (!isfinite(map_x) || !isfinite(map_y) ||
        map_x - WOLF_PLAYER_SIZE_TILES < 0.0f ||
        map_y - WOLF_PLAYER_SIZE_TILES < 0.0f ||
        map_x + WOLF_PLAYER_SIZE_TILES >= (float)world->level.width ||
        map_y + WOLF_PLAYER_SIZE_TILES >= (float)world->level.height) {
        return false;
    }

    low_x = (int)floorf(map_x - WOLF_PLAYER_SIZE_TILES);
    low_y = (int)floorf(map_y - WOLF_PLAYER_SIZE_TILES);
    high_x = (int)floorf(map_x + WOLF_PLAYER_SIZE_TILES);
    high_y = (int)floorf(map_y + WOLF_PLAYER_SIZE_TILES);
    for (int y = low_y; y <= high_y; ++y) {
        for (int x = low_x; x <= high_x; ++x) {
            if (wolf_world_state_tile_blocks_player(world, x, y)) {
                return false;
            }
        }
    }

    for (uint32_t index = 0u; index < actor_count; ++index) {
        const WolfActor *actor = &actors[index];
        float delta_x;
        float delta_y;

        if (!actor->active || !actor->shootable ||
            (int)actor->tile_x < low_x - 1 || (int)actor->tile_x > high_x + 1 ||
            (int)actor->tile_y < low_y - 1 || (int)actor->tile_y > high_y + 1) {
            continue;
        }
        delta_x = map_x - map_coordinate(actor->position_x, world->level.width);
        delta_y = map_y - map_coordinate(actor->position_z, world->level.height);
        if (fabsf(delta_x) <= WOLF_PLAYER_MIN_ACTOR_DISTANCE_TILES &&
            fabsf(delta_y) <= WOLF_PLAYER_MIN_ACTOR_DISTANCE_TILES) {
            return false;
        }
    }
    return true;
}

/*
 * ClipMove: take the whole move if it is clear, otherwise only its X part,
 * otherwise only its Z part, otherwise stay put. The original does not creep
 * up to the wall, so a blocked step leaves the player where they were.
 */
static void clip_move(
    WolfCamera *camera,
    const WolfWorldState *world,
    const WolfActor *actors,
    uint32_t actor_count,
    float move_x,
    float move_z)
{
    const float base_x = camera->position[0];
    const float base_z = camera->position[2];

    if (player_position_is_clear(
            world, actors, actor_count, base_x + move_x, base_z + move_z)) {
        camera->position[0] = base_x + move_x;
        camera->position[2] = base_z + move_z;
    } else if (player_position_is_clear(
            world, actors, actor_count, base_x + move_x, base_z)) {
        camera->position[0] = base_x + move_x;
    } else if (player_position_is_clear(
            world, actors, actor_count, base_x, base_z + move_z)) {
        camera->position[2] = base_z + move_z;
    }
}

/* Thrust: move along a direction by a distance given in global units. */
static void thrust(
    WolfCamera *camera,
    const WolfWorldState *world,
    const WolfActor *actors,
    uint32_t actor_count,
    float direction_x,
    float direction_z,
    float global_units)
{
    const float distance =
        global_units / WOLF_PLAYER_GLOBAL_UNITS_PER_TILE * WOLF_WORLD_TILE_SIZE;

    if (global_units > 0.0f) {
        clip_move(camera, world, actors, actor_count,
            direction_x * distance, direction_z * distance);
    }
}

/* Apply mouse look and the original keyboard walk, run and strafe movement. */
bool wolf_player_update_with_actors(
    WolfCamera *camera,
    const WolfInput *input,
    const WolfWorldState *world,
    const WolfActor *actors,
    uint32_t actor_count,
    float delta_seconds,
    int32_t *thrust_per_tic)
{
    float mouse_x = 0.0f;
    float mouse_y = 0.0f;
    int move_amount;
    int control_forward = 0;
    int control_side = 0;
    int32_t strafe_speed;
    int32_t forward_speed;
    int32_t backward_speed;
    float forward_x;
    float forward_z;
    float right_x;
    float right_z;

    if (thrust_per_tic != NULL) {
        *thrust_per_tic = 0;
    }
    if (camera == NULL || input == NULL || world == NULL ||
        (actor_count > 0u && actors == NULL) ||
        world->level.width == 0u || world->level.height == 0u ||
        world->level.width > WOLF_LEVEL_PLANE_WIDTH ||
        world->level.height > WOLF_LEVEL_PLANE_HEIGHT ||
        !isfinite(delta_seconds) || delta_seconds < 0.0f ||
        !isfinite(camera->position[0]) || !isfinite(camera->position[1]) ||
        !isfinite(camera->position[2]) || !isfinite(camera->yaw_radians) ||
        !isfinite(camera->pitch_radians)) {
        return false;
    }

    wolf_input_mouse_delta(input, &mouse_x, &mouse_y);
    if (!isfinite(mouse_x) || !isfinite(mouse_y)) {
        return false;
    }

    camera->yaw_radians += mouse_x * WOLF_PLAYER_MOUSE_SENSITIVITY;
    if (!isfinite(camera->yaw_radians)) {
        return false;
    }
    camera->yaw_radians = remainderf(camera->yaw_radians, WOLF_PLAYER_TWO_PI);
    camera->pitch_radians -= mouse_y * WOLF_PLAYER_MOUSE_SENSITIVITY;
    if (camera->pitch_radians > WOLF_PLAYER_MAX_PITCH) {
        camera->pitch_radians = WOLF_PLAYER_MAX_PITCH;
    } else if (camera->pitch_radians < -WOLF_PLAYER_MAX_PITCH) {
        camera->pitch_radians = -WOLF_PLAYER_MAX_PITCH;
    }

    /* PollKeyboardMove: the run button doubles the per-tic control amount. */
    move_amount = wolf_input_key_down(input, SDL_SCANCODE_LSHIFT) ||
        wolf_input_key_down(input, SDL_SCANCODE_RSHIFT)
        ? WOLF_PLAYER_RUN_MOVE
        : WOLF_PLAYER_BASE_MOVE;
    if (wolf_input_key_down(input, SDL_SCANCODE_W)) {
        control_forward += move_amount;
    }
    if (wolf_input_key_down(input, SDL_SCANCODE_S)) {
        control_forward -= move_amount;
    }
    if (wolf_input_key_down(input, SDL_SCANCODE_D)) {
        control_side += move_amount;
    }
    if (wolf_input_key_down(input, SDL_SCANCODE_A)) {
        control_side -= move_amount;
    }

    /*
     * ControlMovement: strafing and forward movement are separate thrusts,
     * so a diagonal is faster than either; reversing uses the slower
     * BACKMOVESCALE. Their sum is thrustspeed, which T_Shoot compares with
     * RUNSPEED.
     */
    strafe_speed = (int32_t)abs(control_side) * WOLF_PLAYER_MOVE_SCALE;
    forward_speed = control_forward > 0 ? control_forward * WOLF_PLAYER_MOVE_SCALE : 0;
    backward_speed = control_forward < 0 ? -control_forward * WOLF_PLAYER_BACK_MOVE_SCALE : 0;
    if (thrust_per_tic != NULL) {
        *thrust_per_tic = strafe_speed + forward_speed + backward_speed;
    }

    if (delta_seconds > WOLF_PLAYER_MAX_FRAME_TIME) {
        delta_seconds = WOLF_PLAYER_MAX_FRAME_TIME;
    }
    if (delta_seconds <= 0.0f || (strafe_speed == 0 && forward_speed == 0 && backward_speed == 0)) {
        return true;
    }

    /* Yaw zero faces negative Z; right is the forward direction turned clockwise. */
    forward_x = sinf(camera->yaw_radians);
    forward_z = -cosf(camera->yaw_radians);
    right_x = cosf(camera->yaw_radians);
    right_z = sinf(camera->yaw_radians);

    /*
     * Apply the frame's movement as whole-tic-sized thrusts so collision
     * behaves as it does at the original 70 Hz tic, whatever the frame rate.
     */
    {
        const float frame_tics = delta_seconds * WOLF_PLAYER_TICS_PER_SECOND;
        const int step_count = (int)ceilf(frame_tics);
        const float tics_per_step = frame_tics / (float)step_count;
        const float side_sign = control_side < 0 ? -1.0f : 1.0f;

        for (int step = 0; step < step_count; ++step) {
            thrust(camera, world, actors, actor_count,
                right_x * side_sign, right_z * side_sign,
                (float)strafe_speed * tics_per_step);
            thrust(camera, world, actors, actor_count,
                forward_x, forward_z, (float)forward_speed * tics_per_step);
            thrust(camera, world, actors, actor_count,
                -forward_x, -forward_z, (float)backward_speed * tics_per_step);
        }
    }

    return true;
}

/* Move with no enemies to collide with, for callers without an actor collection. */
bool wolf_player_update(
    WolfCamera *camera,
    const WolfInput *input,
    const WolfWorldState *world,
    float delta_seconds)
{
    return wolf_player_update_with_actors(
        camera, input, world, NULL, 0u, delta_seconds, NULL);
}
