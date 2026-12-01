#include "wolfvk/enemy_ai.h"

#include "wolfvk/actor_animation.h"
#include "wolfvk/actor_movement.h"
#include "wolfvk/world.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define WOLF_ENEMY_BASE_PATROL_SPEED WOLF_ACTOR_PATROL_SPEED_WORLD_PER_TIC
#define WOLF_ENEMY_ACTOR_RADIUS 0.20f
/*
 * Original view geometry (CalcProjection in WL_MAIN.C, TransformActor in
 * WL_DRAW.C). The eye sits FOCALLENGTH (0x5700) behind the player's centre,
 * sprites are pulled ACTORSIZE (0x4000) towards the viewer, and nothing
 * nearer than MINDIST (0x5800) is drawn. The half view spans
 * (VIEWGLOBAL / 2) / (FOCALLENGTH + MINDIST) = 0x8000 / 0xAF00 of lateral
 * offset per unit of depth.
 */
#define WOLF_VIEW_FOCAL_LENGTH_TILES (22272.0f / 65536.0f)
#define WOLF_VIEW_ACTOR_SIZE_TILES (16384.0f / 65536.0f)
#define WOLF_VIEW_MIN_DISTANCE_TILES (22528.0f / 65536.0f)
#define WOLF_VIEW_HALF_WIDTH_SLOPE (32768.0f / 44800.0f)
/* A sprite is one tile wide, so it is on screen until its centre is half a tile past the edge. */
#define WOLF_VIEW_SPRITE_HALF_WIDTH_TILES 0.5f
/* GunAttack/KnifeAttack: a target must be within shootdelta = viewwidth / 10 of the centre column. */
#define WOLF_VIEW_SHOT_SLOPE (WOLF_VIEW_HALF_WIDTH_SLOPE / 5.0f)
/* KnifeAttack misses when the closest target's transx exceeds 0x18000. */
#define WOLF_ENEMY_KNIFE_RANGE_TILES 1.5f
#define WOLF_ENEMY_SIGHT_CLOSE_TILES 1.5f
/* T_Chase point-blank test: ob->distance < 0x4000, a quarter tile. */
#define WOLF_ENEMY_POINT_BLANK_STEP_TILES 0.25f
#define WOLF_ENEMY_MAX_TRACE_STEPS 8192u
#define WOLF_LEVEL_STATIC_MACHINEGUN_MARKER 50u

typedef struct WolfEnemyProfile {
    uint16_t chase_first;
    uint16_t chase_last;
    uint16_t shoot_first;
    uint16_t shoot_last;
    uint16_t pain_first;
    uint16_t death_first;
    uint16_t death_last;
    uint16_t dead_state;
    uint16_t shot_action_states[4];
    uint8_t shot_action_count;
    float chase_speed_multiplier;
    bool improved_accuracy;
    int32_t score_value;
} WolfEnemyProfile;

/* Family profiles preserve the original state ranges, shot frames and chase speeds. */
static bool enemy_profile_for_family(
    WolfActorFamily family,
    WolfEnemyProfile *profile)
{
    static const WolfEnemyProfile profiles[WOLF_ACTOR_FAMILY_COUNT] = {
        {
            7u, 12u, 13u, 15u, 16u, 18u, 20u, 21u,
            {14u, 0u, 0u, 0u}, 1u, 3.0f, false, 100
        },
        {
            7u, 12u, 13u, 15u, 16u, 18u, 21u, 22u,
            {14u, 0u, 0u, 0u}, 1u, 5.0f, false, 400
        },
        {
            7u, 12u, 13u, 21u, 22u, 24u, 26u, 27u,
            {14u, 16u, 18u, 20u}, 4u, 4.0f, true, 500
        },
        {
            WOLF_MUTANT_STATE_CHASE_FIRST, WOLF_MUTANT_STATE_CHASE_LAST,
            WOLF_MUTANT_STATE_SHOOT_FIRST, WOLF_MUTANT_STATE_SHOOT_LAST,
            WOLF_MUTANT_STATE_PAIN_FIRST, WOLF_MUTANT_STATE_DIE_FIRST,
            WOLF_MUTANT_STATE_DIE_LAST, WOLF_MUTANT_STATE_DEAD,
            {WOLF_MUTANT_STATE_SHOOT_ACTION_1, WOLF_MUTANT_STATE_SHOOT_ACTION_2, 0u, 0u},
            2u, 3.0f, false, 700
        }
    };

    if (profile == NULL || family < WOLF_ACTOR_GUARD || family >= WOLF_ACTOR_FAMILY_COUNT) {
        return false;
    }
    *profile = profiles[(size_t)family];
    return true;
}

static bool enemy_state_is_shooting(
    const WolfEnemyProfile *profile,
    uint16_t state_id)
{
    return state_id >= profile->shoot_first && state_id <= profile->shoot_last;
}

static bool enemy_state_is_action(
    const WolfEnemyProfile *profile,
    uint16_t state_id)
{
    for (uint8_t index = 0u; index < profile->shot_action_count; ++index) {
        if (profile->shot_action_states[index] == state_id) {
            return true;
        }
    }
    return false;
}

static bool enemy_state_is_pain_or_dead(
    const WolfEnemyProfile *profile,
    uint16_t state_id)
{
    return state_id >= profile->pain_first && state_id <= profile->dead_state;
}

static uint8_t actor_random_byte(WolfActor *actor)
{
    uint32_t value = actor->ai_random_state;

    if (value == 0u) {
        value = 0x9e3779b9u ^ (actor->id + 1u) * 0x85ebca6bu;
    }
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    actor->ai_random_state = value;
    return (uint8_t)(value >> 24);
}

/*
 * WL_STATE.C SightPlayer uses a distinct random reaction window per class:
 * guards 1..64 tics, officers 2 tics, and SS/mutants 1..43 tics.
 */
static uint16_t enemy_reaction_delay(WolfActor *actor)
{
    uint8_t random_value;

    if (actor->family == WOLF_ACTOR_OFFICER) {
        return 2u;
    }

    random_value = actor_random_byte(actor);
    if (actor->family == WOLF_ACTOR_GUARD) {
        return (uint16_t)(1u + random_value / 4u);
    }
    return (uint16_t)(1u + random_value / 6u);
}

static float map_x(const WolfWorldState *world, float world_x)
{
    return world_x / WOLF_WORLD_TILE_SIZE + (float)world->level.width * 0.5f;
}

static float map_y(const WolfWorldState *world, float world_z)
{
    return world_z / WOLF_WORLD_TILE_SIZE + (float)world->level.height * 0.5f;
}

static bool door_allows_line(
    const WolfWorldState *world,
    uint16_t tile_x,
    uint16_t tile_y,
    float map_position_x,
    float map_position_y)
{
    for (uint16_t index = 0u; index < world->door_count; ++index) {
        const WolfDoor *door = &world->doors[index];
        float intercept;

        if (door->tile_x != tile_x || door->tile_y != tile_y) {
            continue;
        }
        if (door->action == WOLF_DOOR_OPEN) {
            return true;
        }

        /*
         * CheckLine compares the ray's fractional intercept against the
         * sliding panel position. A vertical door slides along Y; a
         * horizontal door slides along X. This preserves partial apertures.
         */
        intercept = door->vertical
            ? map_position_y - floorf(map_position_y)
            : map_position_x - floorf(map_position_x);
        return intercept <= (float)door->position / (float)WOLF_WORLD_DOOR_OPEN_POSITION;
    }
    return false;
}

/* Trace the segment through the decoded wall plane; closed/part-open doors occlude it. */
static bool has_line_of_sight(
    const WolfWorldState *world,
    float from_x,
    float from_z,
    float to_x,
    float to_z)
{
    float start_x;
    float start_y;
    float end_x;
    float end_y;
    float delta_x;
    float delta_y;
    float max_delta;
    uint32_t steps;

    if (world == NULL || !isfinite(from_x) || !isfinite(from_z) ||
        !isfinite(to_x) || !isfinite(to_z)) {
        return false;
    }
    start_x = map_x(world, from_x);
    start_y = map_y(world, from_z);
    end_x = map_x(world, to_x);
    end_y = map_y(world, to_z);
    delta_x = end_x - start_x;
    delta_y = end_y - start_y;
    max_delta = fmaxf(fabsf(delta_x), fabsf(delta_y));
    steps = (uint32_t)ceilf(max_delta * 16.0f);
    if (steps > WOLF_ENEMY_MAX_TRACE_STEPS) {
        return false;
    }

    for (uint32_t step = 1u; step < steps; ++step) {
        float fraction = (float)step / (float)steps;
        int tile_x = (int)floorf(start_x + delta_x * fraction);
        int tile_y = (int)floorf(start_y + delta_y * fraction);
        uint16_t wall_tile;

        if (tile_x < 0 || tile_y < 0 ||
            tile_x >= world->level.width || tile_y >= world->level.height) {
            return false;
        }
        wall_tile = world->level.wall_tiles[
            (size_t)tile_y * WOLF_LEVEL_PLANE_WIDTH + (size_t)tile_x];
        if (wall_tile == 0u) {
            continue;
        }
        if (wolf_level_is_door_tile(wall_tile) &&
            door_allows_line(
                world, (uint16_t)tile_x, (uint16_t)tile_y,
                start_x + delta_x * fraction, start_y + delta_y * fraction)) {
            continue;
        }
        return false;
    }
    return true;
}

static bool actor_can_see_player(
    const WolfActor *actor,
    const WolfWorldState *world,
    float player_x,
    float player_z)
{
    float delta_x = player_x - actor->position_x;
    float delta_z = player_z - actor->position_z;

    /* CheckSight does not trace a line into an area that is not joined to the player's. */
    if (!wolf_world_state_tile_area_joined_to_player(world, actor->tile_x, actor->tile_y)) {
        return false;
    }

    /* CheckSight's close-range shortcut is an axis-aligned 1.5-tile box. */
    if (fabsf(delta_x) < WOLF_ENEMY_SIGHT_CLOSE_TILES * WOLF_WORLD_TILE_SIZE &&
        fabsf(delta_z) < WOLF_ENEMY_SIGHT_CLOSE_TILES * WOLF_WORLD_TILE_SIZE) {
        return true;
    }

    /* The original only applies a facing-hemisphere test to the four cardinal directions. */
    switch (actor->movement_direction) {
    case WOLF_ACTOR_DIRECTION_NORTH:
        if (delta_z > 0.0f) return false;
        break;
    case WOLF_ACTOR_DIRECTION_EAST:
        if (delta_x < 0.0f) return false;
        break;
    case WOLF_ACTOR_DIRECTION_SOUTH:
        if (delta_z < 0.0f) return false;
        break;
    case WOLF_ACTOR_DIRECTION_WEST:
        if (delta_x > 0.0f) return false;
        break;
    default:
        break;
    }
    return has_line_of_sight(
        world, actor->position_x, actor->position_z, player_x, player_z);
}

/* An actor's position in the original view space, measured in tiles. */
typedef struct WolfViewPosition {
    /* transx: depth in front of the eye, less the ACTORSIZE fudge. */
    float depth_tiles;
    /* transy: offset to the side of the view centre line. */
    float lateral_tiles;
} WolfViewPosition;

/* TransformActor: place the actor in the view that the original renderer drew it with. */
static WolfViewPosition transform_actor_to_view(
    const WolfActor *actor,
    float player_x,
    float player_z,
    float player_yaw)
{
    float forward_x = sinf(player_yaw);
    float forward_z = -cosf(player_yaw);
    float eye_x = player_x - forward_x * WOLF_VIEW_FOCAL_LENGTH_TILES * WOLF_WORLD_TILE_SIZE;
    float eye_z = player_z - forward_z * WOLF_VIEW_FOCAL_LENGTH_TILES * WOLF_WORLD_TILE_SIZE;
    float relative_x = (actor->position_x - eye_x) / WOLF_WORLD_TILE_SIZE;
    float relative_z = (actor->position_z - eye_z) / WOLF_WORLD_TILE_SIZE;
    WolfViewPosition view;

    view.depth_tiles = relative_x * forward_x + relative_z * forward_z -
        WOLF_VIEW_ACTOR_SIZE_TILES;
    /* The right-hand vector is the forward vector turned a quarter clockwise. */
    view.lateral_tiles = relative_x * -forward_z + relative_z * forward_x;
    return view;
}

/*
 * Whether the original renderer would draw any part of the actor's sprite:
 * it must be beyond the minimum draw distance and overlap the view width.
 */
static bool view_position_is_on_screen(WolfViewPosition view)
{
    return view.depth_tiles >= WOLF_VIEW_MIN_DISTANCE_TILES &&
        fabsf(view.lateral_tiles) - WOLF_VIEW_SPRITE_HALF_WIDTH_TILES <
            view.depth_tiles * WOLF_VIEW_HALF_WIDTH_SLOPE;
}

/*
 * The original ob->distance: how far the actor still has to travel to the
 * centre of the tile it is stepping into (tile_x/tile_y is that reserved
 * destination). Diagonal steps advance both axes equally, so the larger
 * axis remainder matches the original counter.
 */
static float remaining_step_distance_tiles(
    const WolfActor *actor,
    const WolfWorldState *world)
{
    float remaining_x = fabsf(
        map_x(world, actor->position_x) - ((float)actor->tile_x + 0.5f));
    float remaining_y = fabsf(
        map_y(world, actor->position_z) - ((float)actor->tile_y + 0.5f));

    return fmaxf(remaining_x, remaining_y);
}

static int chebyshev_tile_distance(
    const WolfActor *actor,
    const WolfWorldState *world,
    float player_x,
    float player_z)
{
    int player_tile_x = (int)floorf(map_x(world, player_x));
    int player_tile_y = (int)floorf(map_y(world, player_z));
    int dx = abs((int)actor->tile_x - player_tile_x);
    int dy = abs((int)actor->tile_y - player_tile_y);

    return dx > dy ? dx : dy;
}

static void face_player(
    WolfActor *actor,
    float player_x,
    float player_z)
{
    float dx = player_x - actor->position_x;
    float dz = player_z - actor->position_z;

    if (fabsf(dx) + fabsf(dz) > 0.0001f) {
        actor->yaw_radians = atan2f(dx, -dz);
    }
}

static void first_sighting(
    WolfActor *actor,
    float player_x,
    float player_z,
    WolfEnemyAIEvents *events)
{
    WolfEnemyProfile profile;

    if (!enemy_profile_for_family(actor->family, &profile)) {
        return;
    }
    actor->attack_mode = true;
    actor->ai_first_attack = true;
    actor->movement_follow_path_arrows = false;
    actor->movement_speed_world_per_tic =
        WOLF_ENEMY_BASE_PATROL_SPEED * profile.chase_speed_multiplier;
    actor->ai_reaction_tics = 0u;
    actor->movement_in_progress = false;
    actor->movement_waiting_for_door = false;
    actor->ai_action_state_id = WOLF_ACTOR_STATE_NONE;
    actor->ai_action_fired = false;
    face_player(actor, player_x, player_z);
    (void)wolf_actor_movement_set_direction(actor, WOLF_ACTOR_DIRECTION_NONE);
    (void)wolf_actor_collection_set_state(actor, profile.chase_first);

    if (events != NULL) {
        switch (actor->family) {
        case WOLF_ACTOR_GUARD:
            ++events->guard_alerts;
            events->alert_source_x = actor->position_x;
            events->alert_source_z = actor->position_z;
            break;
        case WOLF_ACTOR_OFFICER:
            ++events->officer_alerts;
            events->officer_alert_source_x = actor->position_x;
            events->officer_alert_source_z = actor->position_z;
            break;
        case WOLF_ACTOR_SS:
            ++events->ss_alerts;
            events->ss_alert_source_x = actor->position_x;
            events->ss_alert_source_z = actor->position_z;
            break;
        default:
            break;
        }
    }
}

static bool cell_is_door(
    const WolfWorldState *world,
    int tile_x,
    int tile_y)
{
    uint16_t wall_tile;

    if (tile_x < 0 || tile_y < 0 ||
        tile_x >= world->level.width || tile_y >= world->level.height) {
        return false;
    }
    wall_tile = world->level.wall_tiles[
        (size_t)tile_y * WOLF_LEVEL_PLANE_WIDTH + (size_t)tile_x];
    return wolf_level_is_door_tile(wall_tile);
}

static bool tile_is_available_for_chase(
    const WolfActor *actors,
    uint32_t actor_count,
    uint32_t self_index,
    const WolfWorldState *world,
    int tile_x,
    int tile_y,
    float player_x,
    float player_z)
{
    float centre_x;
    float centre_z;
    size_t index;

    if (tile_x < 0 || tile_y < 0 ||
        tile_x >= world->level.width || tile_y >= world->level.height) {
        return false;
    }
    index = (size_t)tile_y * WOLF_LEVEL_PLANE_WIDTH + (size_t)tile_x;
    centre_x = ((float)tile_x + 0.5f - (float)world->level.width * 0.5f) *
        WOLF_WORLD_TILE_SIZE;
    centre_z = ((float)tile_y + 0.5f - (float)world->level.height * 0.5f) *
        WOLF_WORLD_TILE_SIZE;

    /* TryWalk allows a door destination and asks it to open; other walls remain blocked. */
    if (!cell_is_door(world, tile_x, tile_y) &&
        wolf_world_state_position_overlaps_solid(
            world, centre_x, centre_z, WOLF_ENEMY_ACTOR_RADIUS)) {
        return false;
    }
    if (wolf_level_object_marker_blocks_player(world->level.object_tiles[index])) {
        return false;
    }
    if (fabsf(centre_x - player_x) < WOLF_WORLD_TILE_SIZE &&
        fabsf(centre_z - player_z) < WOLF_WORLD_TILE_SIZE) {
        return false;
    }
    for (uint32_t index_actor = 0u; index_actor < actor_count; ++index_actor) {
        if (index_actor != self_index && actors[index_actor].active &&
            actors[index_actor].shootable &&
            actors[index_actor].tile_x == (uint16_t)tile_x &&
            actors[index_actor].tile_y == (uint16_t)tile_y) {
            return false;
        }
    }
    return true;
}

static bool direction_can_be_taken(
    WolfActorDirection direction,
    const WolfActor *actors,
    uint32_t actor_count,
    uint32_t actor_index,
    const WolfWorldState *world,
    float player_x,
    float player_z)
{
    static const int direction_x[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    static const int direction_y[8] = {0, -1, -1, -1, 0, 1, 1, 1};
    int dx;
    int dy;
    int target_x;
    int target_y;

    if (direction < WOLF_ACTOR_DIRECTION_EAST ||
        direction > WOLF_ACTOR_DIRECTION_SOUTH_EAST) {
        return false;
    }
    dx = direction_x[direction];
    dy = direction_y[direction];
    target_x = (int)actors[actor_index].tile_x + dx;
    target_y = (int)actors[actor_index].tile_y + dy;
    if (!tile_is_available_for_chase(
            actors, actor_count, actor_index, world,
            target_x, target_y, player_x, player_z)) {
        return false;
    }

    /* Original TryWalk's CHECKDIAG rejects both side cells, including doors. */
    if (dx != 0 && dy != 0) {
        int side_x = (int)actors[actor_index].tile_x + dx;
        int side_y = (int)actors[actor_index].tile_y + dy;

        if (cell_is_door(world, side_x, (int)actors[actor_index].tile_y) ||
            cell_is_door(world, (int)actors[actor_index].tile_x, side_y) ||
            !tile_is_available_for_chase(
                actors, actor_count, actor_index, world,
                side_x, (int)actors[actor_index].tile_y, player_x, player_z) ||
            !tile_is_available_for_chase(
                actors, actor_count, actor_index, world,
                (int)actors[actor_index].tile_x, side_y, player_x, player_z)) {
            return false;
        }
    }
    return true;
}

static WolfActorDirection opposite_direction(WolfActorDirection direction)
{
    if (direction < WOLF_ACTOR_DIRECTION_EAST ||
        direction > WOLF_ACTOR_DIRECTION_SOUTH_EAST) {
        return WOLF_ACTOR_DIRECTION_NONE;
    }
    return (WolfActorDirection)(((unsigned int)direction + 4u) % 8u);
}

/* Port the original SelectChaseDir preference order, without introducing A* or global pathfinding. */
static WolfActorDirection select_chase_direction(
    WolfActor *actor,
    const WolfActor *actors,
    uint32_t actor_count,
    uint32_t self_index,
    const WolfWorldState *world,
    float player_x,
    float player_z)
{
    WolfActorDirection old_direction = actor->movement_direction;
    WolfActorDirection turnaround = opposite_direction(old_direction);
    int delta_x = (int)floorf(map_x(world, player_x)) - (int)actor->tile_x;
    int delta_y = (int)floorf(map_y(world, player_z)) - (int)actor->tile_y;
    WolfActorDirection preferred_x = delta_x > 0
        ? WOLF_ACTOR_DIRECTION_EAST
        : delta_x < 0 ? WOLF_ACTOR_DIRECTION_WEST : WOLF_ACTOR_DIRECTION_NONE;
    WolfActorDirection preferred_y = delta_y > 0
        ? WOLF_ACTOR_DIRECTION_SOUTH
        : delta_y < 0 ? WOLF_ACTOR_DIRECTION_NORTH : WOLF_ACTOR_DIRECTION_NONE;
    WolfActorDirection candidates[4];
    bool reverse_order;

    if (abs(delta_y) > abs(delta_x)) {
        WolfActorDirection temporary = preferred_x;
        preferred_x = preferred_y;
        preferred_y = temporary;
    }
    if (preferred_x == turnaround) preferred_x = WOLF_ACTOR_DIRECTION_NONE;
    if (preferred_y == turnaround) preferred_y = WOLF_ACTOR_DIRECTION_NONE;

    if (preferred_x != WOLF_ACTOR_DIRECTION_NONE &&
        direction_can_be_taken(
            preferred_x, actors, actor_count, self_index, world, player_x, player_z)) {
        return preferred_x;
    }
    if (preferred_y != WOLF_ACTOR_DIRECTION_NONE &&
        direction_can_be_taken(
            preferred_y, actors, actor_count, self_index, world, player_x, player_z)) {
        return preferred_y;
    }
    if (old_direction != WOLF_ACTOR_DIRECTION_NONE &&
        direction_can_be_taken(
            old_direction, actors, actor_count, self_index, world, player_x, player_z)) {
        return old_direction;
    }

    reverse_order = actor_random_byte(actor) <= 128u;
    if (reverse_order) {
        candidates[0] = WOLF_ACTOR_DIRECTION_WEST;
        candidates[1] = WOLF_ACTOR_DIRECTION_SOUTH;
        candidates[2] = WOLF_ACTOR_DIRECTION_EAST;
        candidates[3] = WOLF_ACTOR_DIRECTION_NORTH;
    } else {
        candidates[0] = WOLF_ACTOR_DIRECTION_NORTH;
        candidates[1] = WOLF_ACTOR_DIRECTION_EAST;
        candidates[2] = WOLF_ACTOR_DIRECTION_SOUTH;
        candidates[3] = WOLF_ACTOR_DIRECTION_WEST;
    }
    for (size_t index = 0u; index < 4u; ++index) {
        if (candidates[index] != turnaround &&
            direction_can_be_taken(
                candidates[index], actors, actor_count, self_index,
                world, player_x, player_z)) {
            return candidates[index];
        }
    }
    if (turnaround != WOLF_ACTOR_DIRECTION_NONE &&
        direction_can_be_taken(
            turnaround, actors, actor_count, self_index, world, player_x, player_z)) {
        return turnaround;
    }
    return WOLF_ACTOR_DIRECTION_NONE;
}

static WolfActorDirection diagonal_direction(
    WolfActorDirection first,
    WolfActorDirection second)
{
    if ((first == WOLF_ACTOR_DIRECTION_EAST && second == WOLF_ACTOR_DIRECTION_NORTH) ||
        (first == WOLF_ACTOR_DIRECTION_NORTH && second == WOLF_ACTOR_DIRECTION_EAST)) {
        return WOLF_ACTOR_DIRECTION_NORTH_EAST;
    }
    if ((first == WOLF_ACTOR_DIRECTION_EAST && second == WOLF_ACTOR_DIRECTION_SOUTH) ||
        (first == WOLF_ACTOR_DIRECTION_SOUTH && second == WOLF_ACTOR_DIRECTION_EAST)) {
        return WOLF_ACTOR_DIRECTION_SOUTH_EAST;
    }
    if ((first == WOLF_ACTOR_DIRECTION_WEST && second == WOLF_ACTOR_DIRECTION_NORTH) ||
        (first == WOLF_ACTOR_DIRECTION_NORTH && second == WOLF_ACTOR_DIRECTION_WEST)) {
        return WOLF_ACTOR_DIRECTION_NORTH_WEST;
    }
    if ((first == WOLF_ACTOR_DIRECTION_WEST && second == WOLF_ACTOR_DIRECTION_SOUTH) ||
        (first == WOLF_ACTOR_DIRECTION_SOUTH && second == WOLF_ACTOR_DIRECTION_WEST)) {
        return WOLF_ACTOR_DIRECTION_SOUTH_WEST;
    }
    return WOLF_ACTOR_DIRECTION_NONE;
}

/* SelectDodgeDir: try the diagonal towards the player, then randomized cardinal alternatives. */
static WolfActorDirection select_dodge_direction(
    WolfActor *actor,
    const WolfActor *actors,
    uint32_t actor_count,
    uint32_t self_index,
    const WolfWorldState *world,
    float player_x,
    float player_z)
{
    int delta_x = (int)floorf(map_x(world, player_x)) - (int)actor->tile_x;
    int delta_y = (int)floorf(map_y(world, player_z)) - (int)actor->tile_y;
    WolfActorDirection horizontal = delta_x > 0
        ? WOLF_ACTOR_DIRECTION_EAST : WOLF_ACTOR_DIRECTION_WEST;
    WolfActorDirection vertical = delta_y > 0
        ? WOLF_ACTOR_DIRECTION_SOUTH : WOLF_ACTOR_DIRECTION_NORTH;
    WolfActorDirection opposite_horizontal = opposite_direction(horizontal);
    WolfActorDirection opposite_vertical = opposite_direction(vertical);
    WolfActorDirection turnaround = actor->ai_first_attack
        ? WOLF_ACTOR_DIRECTION_NONE
        : opposite_direction(actor->movement_direction);
    WolfActorDirection candidates[5];

    if (abs(delta_x) > abs(delta_y)) {
        WolfActorDirection temporary = horizontal;
        horizontal = vertical;
        vertical = temporary;
        temporary = opposite_horizontal;
        opposite_horizontal = opposite_vertical;
        opposite_vertical = temporary;
    }
    if (actor_random_byte(actor) < 128u) {
        WolfActorDirection temporary = horizontal;
        horizontal = vertical;
        vertical = temporary;
        temporary = opposite_horizontal;
        opposite_horizontal = opposite_vertical;
        opposite_vertical = temporary;
    }
    candidates[0] = diagonal_direction(horizontal, vertical);
    candidates[1] = horizontal;
    candidates[2] = vertical;
    candidates[3] = opposite_horizontal;
    candidates[4] = opposite_vertical;
    actor->ai_first_attack = false;

    for (size_t index = 0u; index < 5u; ++index) {
        if (candidates[index] != WOLF_ACTOR_DIRECTION_NONE &&
            candidates[index] != turnaround &&
            direction_can_be_taken(
                candidates[index], actors, actor_count, self_index,
                world, player_x, player_z)) {
            return candidates[index];
        }
    }
    if (turnaround != WOLF_ACTOR_DIRECTION_NONE &&
        direction_can_be_taken(
            turnaround, actors, actor_count, self_index, world, player_x, player_z)) {
        return turnaround;
    }
    return WOLF_ACTOR_DIRECTION_NONE;
}

static int32_t enemy_attack_damage(
    WolfActor *actor,
    int distance,
    bool improved_accuracy,
    bool player_is_running,
    bool player_can_see_enemy)
{
    int hit_chance = 128;
    int damage;

    /* The original SS class reduces effective distance by one third before its hit roll. */
    if (improved_accuracy) {
        distance = distance * 2 / 3;
    }
    if (player_is_running) {
        hit_chance = 160 - distance * (player_can_see_enemy ? 16 : 8);
    } else {
        hit_chance = 256 - distance * (player_can_see_enemy ? 16 : 8);
    }
    if (hit_chance < 0) hit_chance = 0;
    if (hit_chance > 255) hit_chance = 255;
    if ((int)actor_random_byte(actor) >= hit_chance) {
        return 0;
    }

    if (distance < 2) {
        damage = (int)(actor_random_byte(actor) >> 2);
    } else if (distance < 4) {
        damage = (int)(actor_random_byte(actor) >> 3);
    } else {
        damage = (int)(actor_random_byte(actor) >> 4);
    }
    return damage;
}

static void enemy_shoot_player(
    WolfActor *actor,
    const WolfEnemyProfile *profile,
    WolfWorldState *world,
    float player_x,
    float player_z,
    float player_yaw,
    WolfDifficulty difficulty,
    bool player_is_running,
    WolfEnemyAIEvents *events)
{
    /*
     * FL_VISABLE: the actor was drawn on the player's screen. The line of
     * sight is checked below, so being in the view is all that remains.
     */
    bool player_can_see_enemy = view_position_is_on_screen(
        transform_actor_to_view(actor, player_x, player_z, player_yaw));
    int distance = chebyshev_tile_distance(actor, world, player_x, player_z);
    int32_t damage;

    /* T_Shoot: no shot lands from an area cut off from the player, or through a wall. */
    if (!wolf_world_state_tile_area_joined_to_player(world, actor->tile_x, actor->tile_y) ||
        !has_line_of_sight(world, actor->position_x, actor->position_z, player_x, player_z)) {
        return;
    }
    damage = enemy_attack_damage(
        actor, distance, profile->improved_accuracy,
        player_is_running, player_can_see_enemy);
    if (difficulty == WOLF_DIFFICULTY_BABY) {
        damage >>= 2;
    }
    if (damage > 0 && wolf_player_state_take_damage(&world->player, damage) && events != NULL) {
        events->player_killed = true;
        events->killer_position_x = actor->position_x;
        events->killer_position_z = actor->position_z;
    }
    if (events != NULL) {
        switch (actor->family) {
        case WOLF_ACTOR_GUARD:
            ++events->guard_shots;
            events->shot_source_x = actor->position_x;
            events->shot_source_z = actor->position_z;
            break;
        case WOLF_ACTOR_OFFICER:
            ++events->officer_shots;
            events->officer_shot_source_x = actor->position_x;
            events->officer_shot_source_z = actor->position_z;
            break;
        case WOLF_ACTOR_SS:
            ++events->ss_shots;
            events->ss_shot_source_x = actor->position_x;
            events->ss_shot_source_z = actor->position_z;
            break;
        case WOLF_ACTOR_MUTANT:
            ++events->mutant_shots;
            events->mutant_shot_source_x = actor->position_x;
            events->mutant_shot_source_z = actor->position_z;
            break;
        default:
            break;
        }
    }
}



static void choose_enemy_chase_step(
    WolfActor *actor,
    const WolfActor *actors,
    uint32_t actor_count,
    uint32_t actor_index,
    const WolfWorldState *world,
    float player_x,
    float player_z,
    bool dodge)
{
    WolfActorDirection direction;
    WolfEnemyProfile profile;

    if (!enemy_profile_for_family(actor->family, &profile) ||
        actor->movement_in_progress || actor->movement_waiting_for_door ||
        actor->state_id < profile.chase_first || actor->state_id > profile.chase_last) {
        return;
    }
    direction = dodge
        ? select_dodge_direction(
            actor, actors, actor_count, actor_index, world, player_x, player_z)
        : select_chase_direction(
            actor, actors, actor_count, actor_index, world, player_x, player_z);
    (void)wolf_actor_movement_set_direction(actor, direction);
    actor->movement_follow_path_arrows = false;
    actor->movement_speed_world_per_tic = WOLF_ENEMY_BASE_PATROL_SPEED * profile.chase_speed_multiplier;
}

static void drop_enemy_item(
    WolfActor *actor,
    WolfWorldState *world,
    uint16_t item_marker)
{
    /*
     * KillActor in WL_STATE.C recalculates tilex/tiley from the actor's
     * current world position before dropping an item. WolfVK's tile_x/y
     * fields reserve the next destination as soon as movement begins, so
     * they can be one tile ahead of the actor's visible position.
     */
    int centre_x = (int)floorf(map_x(world, actor->position_x));
    int centre_y = (int)floorf(map_y(world, actor->position_z));

    /* DropItem first tries the actor's physical tile, then searches its surrounding 3x3 cells. */
    for (int radius = 0; radius <= 1; ++radius) {
        for (int y = centre_y - radius; y <= centre_y + radius; ++y) {
            for (int x = centre_x - radius; x <= centre_x + radius; ++x) {
                size_t index;
                uint16_t marker;

                if (x < 0 || y < 0 || x >= world->level.width || y >= world->level.height) {
                    continue;
                }
                if (radius == 1 && x != centre_x - 1 && x != centre_x + 1 &&
                    y != centre_y - 1 && y != centre_y + 1) {
                    continue;
                }
                index = (size_t)y * WOLF_LEVEL_PLANE_WIDTH + (size_t)x;
                marker = world->level.object_tiles[index];
                if (world->level.wall_tiles[index] != 0u ||
                    (marker >= WOLF_LEVEL_STATIC_FIRST &&
                     marker <= WOLF_LEVEL_STATIC_EXTRA_CLIP)) {
                    continue;
                }
                world->level.object_tiles[index] = item_marker;
                return;
            }
        }
    }
}

static bool damage_enemy(
    WolfActor *actor,
    WolfWorldState *world,
    int32_t damage,
    float player_x,
    float player_z,
    WolfEnemyAIEvents *events)
{
    WolfEnemyProfile profile;
    uint16_t death_state;
    uint16_t pain_state;
    uint16_t item_marker;

    if (actor == NULL || world == NULL || !actor->active || !actor->shootable ||
        damage <= 0 || !enemy_profile_for_family(actor->family, &profile)) {
        return false;
    }
    if (events != NULL) {
        events->player_made_noise = true;
    }

    if (!actor->attack_mode) {
        damage *= 2;
    }
    actor->health -= damage;
    if (actor->health <= 0) {
        actor->health = 0;
        actor->shootable = false;
        actor->movement_enabled = false;
        actor->movement_direction = WOLF_ACTOR_DIRECTION_NONE;
        actor->movement_in_progress = false;
        actor->movement_waiting_for_door = false;
        if (!actor->ai_score_awarded) {
            wolf_player_state_give_points(&world->player, profile.score_value);
            actor->ai_score_awarded = true;
        }
        death_state = profile.death_first;
        (void)wolf_actor_collection_set_state(actor, death_state);
        item_marker = actor->family == WOLF_ACTOR_SS &&
            world->player.best_weapon < WOLF_WEAPON_MACHINEGUN
            ? WOLF_LEVEL_STATIC_MACHINEGUN_MARKER
            : WOLF_LEVEL_STATIC_EXTRA_CLIP;
        drop_enemy_item(actor, world, item_marker);
        if (events != NULL) {
            switch (actor->family) {
            case WOLF_ACTOR_GUARD:
                ++events->guard_deaths;
                events->guard_death_source_x = actor->position_x;
                events->guard_death_source_z = actor->position_z;
                break;
            case WOLF_ACTOR_OFFICER:
                ++events->officer_deaths;
                events->officer_death_source_x = actor->position_x;
                events->officer_death_source_z = actor->position_z;
                break;
            case WOLF_ACTOR_SS:
                ++events->ss_deaths;
                events->ss_death_source_x = actor->position_x;
                events->ss_death_source_z = actor->position_z;
                break;
            case WOLF_ACTOR_MUTANT:
                ++events->mutant_deaths;
                events->mutant_death_source_x = actor->position_x;
                events->mutant_death_source_z = actor->position_z;
                break;
            default:
                break;
            }
        }
        return true;
    }

    if (!actor->attack_mode) {
        first_sighting(actor, player_x, player_z, events);
    }
    actor->movement_enabled = false;
    actor->movement_direction = WOLF_ACTOR_DIRECTION_NONE;
    actor->movement_in_progress = false;
    pain_state = (actor->health & 1) != 0
        ? profile.pain_first
        : (uint16_t)(profile.pain_first + 1u);
    (void)wolf_actor_collection_set_state(actor, pain_state);
    return true;
}

bool wolf_enemy_ai_player_attack(
    WolfActor *actors,
    uint32_t actor_count,
    WolfWorldState *world,
    float player_world_x,
    float player_world_z,
    float player_yaw_radians,
    WolfWeaponType weapon,
    WolfEnemyAIEvents *events)
{
    float best_depth = INFINITY;
    WolfActor *target = NULL;

    if (events != NULL) {
        memset(events, 0, sizeof(*events));
    }
    if ((actor_count > 0u && actors == NULL) || world == NULL ||
        !isfinite(player_world_x) || !isfinite(player_world_z) ||
        !isfinite(player_yaw_radians) ||
        weapon < WOLF_WEAPON_KNIFE || weapon >= WOLF_WEAPON_COUNT) {
        return false;
    }

    /*
     * GunAttack and KnifeAttack pick the nearest shootable actor that is drawn
     * on screen (FL_VISABLE) and within shootdelta of the centre column. The
     * window is a fixed fraction of the screen, so it widens with distance.
     * Being drawn requires a clear view, which the line trace stands in for.
     */
    for (uint32_t index = 0u; index < actor_count; ++index) {
        WolfActor *actor = &actors[index];
        WolfViewPosition view;

        if (!actor->active || !actor->shootable ||
            !enemy_profile_for_family(actor->family, &(WolfEnemyProfile){0})) {
            continue;
        }
        view = transform_actor_to_view(
            actor, player_world_x, player_world_z, player_yaw_radians);
        if (!view_position_is_on_screen(view) ||
            fabsf(view.lateral_tiles) >= view.depth_tiles * WOLF_VIEW_SHOT_SLOPE ||
            view.depth_tiles >= best_depth) {
            continue;
        }
        if (!has_line_of_sight(
                world, player_world_x, player_world_z,
                actor->position_x, actor->position_z)) {
            continue;
        }
        best_depth = view.depth_tiles;
        target = actor;
    }

    /* The knife only reaches the closest candidate if it is within 0x18000. */
    if (target != NULL && weapon == WOLF_WEAPON_KNIFE &&
        best_depth > WOLF_ENEMY_KNIFE_RANGE_TILES) {
        target = NULL;
    }

    if (target == NULL) {
        return true;
    }

    {
        int distance = chebyshev_tile_distance(
            target, world, player_world_x, player_world_z);
        int32_t damage;

        if (weapon == WOLF_WEAPON_KNIFE) {
            damage = (int32_t)(actor_random_byte(target) >> 4);
        } else if (distance < 2) {
            damage = (int32_t)(actor_random_byte(target) / 4u);
        } else if (distance < 4) {
            damage = (int32_t)(actor_random_byte(target) / 6u);
        } else {
            if ((int)(actor_random_byte(target) / 12u) < distance) {
                return true;
            }
            damage = (int32_t)(actor_random_byte(target) / 6u);
        }
        if (damage > 0) {
            (void)damage_enemy(target, world, damage, player_world_x, player_world_z, events);
        }
    }
    return true;
}

bool wolf_enemy_ai_update_tic(
    WolfActor *actors,
    uint32_t actor_count,
    WolfWorldState *world,
    float player_world_x,
    float player_world_z,
    float player_yaw_radians,
    WolfDifficulty difficulty,
    bool player_is_running,
    bool player_made_noise,
    WolfEnemyAIEvents *events)
{
    if (events != NULL) {
        memset(events, 0, sizeof(*events));
    }
    if ((actor_count > 0u && actors == NULL) || world == NULL ||
        !isfinite(player_world_x) || !isfinite(player_world_z) ||
        !isfinite(player_yaw_radians) ||
        difficulty < WOLF_DIFFICULTY_BABY || difficulty > WOLF_DIFFICULTY_HARD) {
        return false;
    }
    /* Thrust keeps the player's area current; hearing and shots depend on it. */
    wolf_world_state_update_player_area(world, player_world_x, player_world_z);

    for (uint32_t index = 0u; index < actor_count; ++index) {
        WolfActor *actor = &actors[index];

        WolfEnemyProfile profile;

        if (!actor->active || !actor->shootable ||
            !enemy_profile_for_family(actor->family, &profile)) {
            continue;
        }
        if (actor->ai_action_state_id != actor->state_id) {
            actor->ai_action_state_id = actor->state_id;
            actor->ai_action_fired = false;
        }
        if (!actor->attack_mode) {
            if (actor->ai_reaction_tics > 0u) {
                --actor->ai_reaction_tics;
                if (actor->ai_reaction_tics == 0u) {
                    /* A reaction timer expires only after the original random delay. */
                    first_sighting(actor, player_world_x, player_world_z, events);
                }
            } else if (wolf_world_state_tile_area_joined_to_player(
                           world, actor->tile_x, actor->tile_y)) {
                /*
                 * SightPlayer: noise reaches every enemy in an area joined to
                 * the player's, whether or not it can see them. An ambusher
                 * ignores noise until it has seen the player once.
                 */
                bool noticed;

                if (actor->ambush) {
                    noticed = actor_can_see_player(
                        actor, world, player_world_x, player_world_z);
                    if (noticed) {
                        actor->ambush = false;
                    }
                } else {
                    noticed = player_made_noise || actor_can_see_player(
                        actor, world, player_world_x, player_world_z);
                }
                if (noticed) {
                    actor->ai_reaction_tics = enemy_reaction_delay(actor);
                }
            }
        } else {
            if (enemy_state_is_shooting(&profile, actor->state_id)) {
                if (enemy_state_is_action(&profile, actor->state_id) &&
                    !actor->ai_action_fired) {
                    actor->ai_action_fired = true;
                    enemy_shoot_player(
                        actor, &profile, world, player_world_x, player_world_z,
                        player_yaw_radians, difficulty, player_is_running, events);
                }
            } else if (!enemy_state_is_pain_or_dead(&profile, actor->state_id)) {
                bool dodge = false;

                /*
                 * T_Chase rolls for an attack on every tic it thinks, with a
                 * per-tic chance of (tics << 4) / dist. Point-blank (same tile,
                 * or adjacent and within a quarter tile of the step's end)
                 * always attacks.
                 */
                if (has_line_of_sight(
                        world, actor->position_x, actor->position_z,
                        player_world_x, player_world_z)) {
                    int distance = chebyshev_tile_distance(
                        actor, world, player_world_x, player_world_z);
                    int chance = distance == 0 ||
                        (distance == 1 &&
                         remaining_step_distance_tiles(actor, world) <
                            WOLF_ENEMY_POINT_BLANK_STEP_TILES)
                        ? 300
                        : 16 / distance;

                    dodge = true;
                    if ((int)actor_random_byte(actor) < chance) {
                        face_player(actor, player_world_x, player_world_z);
                        (void)wolf_actor_movement_set_direction(
                            actor, WOLF_ACTOR_DIRECTION_NONE);
                        (void)wolf_actor_collection_set_state(
                            actor, profile.shoot_first);
                        continue;
                    }
                }
                choose_enemy_chase_step(
                    actor, actors, actor_count, index, world,
                    player_world_x, player_world_z, dodge);
            }
        }
    }
    return true;
}
