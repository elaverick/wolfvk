#include "unity.h"

#include "wolfvk/player_controller.h"
#include "wolfvk/world.h"

#include <math.h>

static WolfInput *create_test_input(void)
{
    return wolf_input_create();
}

static void set_key(WolfInput *input, SDL_Scancode key, bool pressed)
{
    SDL_Event event = {0};

    event.type = pressed ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.scancode = key;
    wolf_input_handle_event(input, &event);
}

/*
 * The original walk is BASEMOVE * MOVESCALE = 5250 global units (65536 per
 * tile) each 1/70-second tic; 0.05 seconds is 3.5 tics.
 */
#define WALK_TILES_PER_TIC (5250.0f / 65536.0f)
#define WALK_WORLD_IN_50_MS (WALK_TILES_PER_TIC * 3.5f * WOLF_WORLD_TILE_SIZE)

static bool create_open_test_world(WolfWorldState *world)
{
    WolfLevel level = {0};

    level.width = 5u;
    level.height = 5u;
    return wolf_world_state_init(world, &level, 98u);
}

void test_player_moves_forward_relative_to_camera(void)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();

    TEST_ASSERT_NOT_NULL(input);
    wolf_camera_initialize(&camera);
    TEST_ASSERT_TRUE(create_open_test_world(&world));
    set_key(input, SDL_SCANCODE_W, true);

    TEST_ASSERT_TRUE(wolf_player_update(&camera, input, &world, 0.05f));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, camera.position[0]);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, -WALK_WORLD_IN_50_MS, camera.position[2]);

    wolf_input_destroy(input);
}

void test_player_strafe_uses_camera_right_vector(void)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();

    TEST_ASSERT_NOT_NULL(input);
    wolf_camera_initialize(&camera);
    TEST_ASSERT_TRUE(create_open_test_world(&world));
    set_key(input, SDL_SCANCODE_D, true);

    TEST_ASSERT_TRUE(wolf_player_update(&camera, input, &world, 0.05f));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, WALK_WORLD_IN_50_MS, camera.position[0]);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, camera.position[2]);

    wolf_input_destroy(input);
}

/* ControlMovement thrusts sideways and forwards separately, so a diagonal is faster than either. */
void test_player_diagonal_movement_adds_strafe_and_forward_thrust(void)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();
    float distance;

    TEST_ASSERT_NOT_NULL(input);
    wolf_camera_initialize(&camera);
    TEST_ASSERT_TRUE(create_open_test_world(&world));
    set_key(input, SDL_SCANCODE_W, true);
    set_key(input, SDL_SCANCODE_D, true);

    TEST_ASSERT_TRUE(wolf_player_update(&camera, input, &world, 0.05f));
    distance = sqrtf(
        camera.position[0] * camera.position[0] +
        camera.position[2] * camera.position[2]);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, WALK_WORLD_IN_50_MS * sqrtf(2.0f), distance);

    wolf_input_destroy(input);
}

void test_player_mouse_motion_changes_yaw_and_pitch(void)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();
    SDL_Event event = {0};

    TEST_ASSERT_NOT_NULL(input);
    wolf_camera_initialize(&camera);
    TEST_ASSERT_TRUE(create_open_test_world(&world));

    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.xrel = 40.0f;
    event.motion.yrel = -20.0f;
    wolf_input_handle_event(input, &event);

    TEST_ASSERT_TRUE(wolf_player_update(&camera, input, &world, 0.0f));
    TEST_ASSERT_FLOAT_WITHIN(0.0001f, 0.1f, camera.yaw_radians);
    TEST_ASSERT_FLOAT_WITHIN(0.0001f, 0.05f, camera.pitch_radians);

    wolf_input_destroy(input);
}

void test_player_cannot_walk_through_wall_tiles(void)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();

    TEST_ASSERT_NOT_NULL(input);
    wolf_camera_initialize(&camera);
    TEST_ASSERT_TRUE(create_open_test_world(&world));
    world.level.wall_tiles[2u * WOLF_LEVEL_PLANE_WIDTH + 3u] = 1u;
    set_key(input, SDL_SCANCODE_D, true);

    /*
     * The square PLAYERSIZE footprint (0x5800) must stay clear of the wall
     * tile, and ClipMove drops a blocked step rather than creeping up to it.
     */
    TEST_ASSERT_TRUE(wolf_player_update(&camera, input, &world, 0.1f));
    TEST_ASSERT_TRUE(camera.position[0] > 0.2f);
    TEST_ASSERT_TRUE(camera.position[0] < (0.5f - 22528.0f / 65536.0f) * WOLF_WORLD_TILE_SIZE);

    wolf_input_destroy(input);
}

void test_player_slides_along_wall_when_forward_motion_is_blocked(void)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();

    TEST_ASSERT_NOT_NULL(input);
    wolf_camera_initialize(&camera);
    TEST_ASSERT_TRUE(create_open_test_world(&world));
    camera.position[0] = 0.15f * WOLF_WORLD_TILE_SIZE;
    world.level.wall_tiles[2u * WOLF_LEVEL_PLANE_WIDTH + 3u] = 1u;
    set_key(input, SDL_SCANCODE_W, true);
    set_key(input, SDL_SCANCODE_D, true);

    TEST_ASSERT_TRUE(wolf_player_update(&camera, input, &world, 0.1f));
    TEST_ASSERT_FLOAT_WITHIN(0.0001f, 0.15f * WOLF_WORLD_TILE_SIZE, camera.position[0]);
    TEST_ASSERT_TRUE(camera.position[2] < -0.20f);

    wolf_input_destroy(input);
}

void test_player_forward_direction_tracks_camera_yaw(void)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();

    TEST_ASSERT_NOT_NULL(input);
    wolf_camera_initialize(&camera);
    camera.yaw_radians = 1.57079633f;
    TEST_ASSERT_TRUE(create_open_test_world(&world));
    set_key(input, SDL_SCANCODE_W, true);

    TEST_ASSERT_TRUE(wolf_player_update(&camera, input, &world, 0.05f));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, WALK_WORLD_IN_50_MS, camera.position[0]);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, camera.position[2]);

    wolf_input_destroy(input);
}

void test_player_mouse_look_clamps_pitch(void)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();
    SDL_Event event = {0};

    TEST_ASSERT_NOT_NULL(input);
    wolf_camera_initialize(&camera);
    TEST_ASSERT_TRUE(create_open_test_world(&world));

    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.yrel = -10000.0f;
    wolf_input_handle_event(input, &event);
    TEST_ASSERT_TRUE(wolf_player_update(&camera, input, &world, 0.0f));
    TEST_ASSERT_TRUE(camera.pitch_radians > 1.4f);
    TEST_ASSERT_TRUE(camera.pitch_radians < 1.5f);

    wolf_input_begin_frame(input);
    event.motion.yrel = 10000.0f;
    wolf_input_handle_event(input, &event);
    TEST_ASSERT_TRUE(wolf_player_update(&camera, input, &world, 0.0f));
    TEST_ASSERT_TRUE(camera.pitch_radians < -1.4f);
    TEST_ASSERT_TRUE(camera.pitch_radians > -1.5f);

    wolf_input_destroy(input);
}

void test_player_opens_door_before_crossing_and_door_closes_on_original_timer(void)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();

    TEST_ASSERT_NOT_NULL(input);
    wolf_camera_initialize(&camera);
    TEST_ASSERT_TRUE(create_open_test_world(&world));

    /* Start inside the west-side floor tile, then walk up to the vertical normal door. */
    camera.position[0] = -3.2f;
    camera.position[2] = 0.0f;
    camera.yaw_radians = 1.57079633f;
    world.level.wall_tiles[2u * WOLF_LEVEL_PLANE_WIDTH + 2u] = 90u;
    world.level.wall_tiles[2u * WOLF_LEVEL_PLANE_WIDTH + 3u] = 1u;
    TEST_ASSERT_TRUE(wolf_world_state_init(&world, &world.level, 98u));

    set_key(input, SDL_SCANCODE_W, true);
    TEST_ASSERT_TRUE(wolf_player_update(&camera, input, &world, 0.1f));
    TEST_ASSERT_TRUE(camera.position[0] < -2.0f);

    /* A single Use press starts the 70 Hz, tics<<10 opening animation. */
    TEST_ASSERT_TRUE(wolf_world_state_use(
        &world, camera.position[0], camera.position[2], camera.yaw_radians));
    TEST_ASSERT_EQUAL_UINT8(WOLF_DOOR_OPENING, world.doors[0].action);

    for (int frame = 0; frame < 10; ++frame) {
        bool geometry_changed = false;
        TEST_ASSERT_TRUE(wolf_world_state_update(
            &world, 0.1f, camera.position[0], camera.position[2], &geometry_changed));
    }
    TEST_ASSERT_EQUAL_UINT8(WOLF_DOOR_OPEN, world.doors[0].action);
    TEST_ASSERT_EQUAL_UINT32(WOLF_WORLD_DOOR_OPEN_POSITION, world.doors[0].position);

    /* The player now passes through the fully-open door and stops at the next wall. */
    for (int frame = 0; frame < 16; ++frame) {
        bool geometry_changed = false;
        TEST_ASSERT_TRUE(wolf_world_state_update(
            &world, 0.1f, camera.position[0], camera.position[2], &geometry_changed));
        TEST_ASSERT_TRUE(wolf_player_update(&camera, input, &world, 0.1f));
    }
    TEST_ASSERT_TRUE(camera.position[0] > 0.2f);
    TEST_ASSERT_TRUE(camera.position[0] < (0.5f - 22528.0f / 65536.0f) * WOLF_WORLD_TILE_SIZE);

    wolf_input_destroy(input);
}

void test_player_pushes_secret_wall_in_facing_direction_at_original_speed(void)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();
    bool geometry_changed = false;

    TEST_ASSERT_NOT_NULL(input);
    wolf_camera_initialize(&camera);
    TEST_ASSERT_TRUE(create_open_test_world(&world));

    camera.position[0] = -2.0f;
    camera.position[2] = 0.0f;
    camera.yaw_radians = 1.57079633f;
    world.level.wall_tiles[2u * WOLF_LEVEL_PLANE_WIDTH + 2u] = 1u;
    world.level.object_tiles[2u * WOLF_LEVEL_PLANE_WIDTH + 2u] =
        WOLF_LEVEL_INFO_PUSHWALL_MARKER;
    TEST_ASSERT_TRUE(wolf_world_state_init(&world, &world.level, 98u));

    /* The P marker is actionable only when the player faces the marked wall. */
    TEST_ASSERT_TRUE(wolf_world_state_use(
        &world, camera.position[0], camera.position[2], camera.yaw_radians));
    TEST_ASSERT_TRUE(world.pushwall.active);
    TEST_ASSERT_EQUAL_INT8(1, world.pushwall.direction_x);
    TEST_ASSERT_EQUAL_INT8(0, world.pushwall.direction_y);

    /* One original tile takes 128 tics at 70 tics per second (about 1.83 seconds). */
    /* pwallstate starts at one: the first tile boundary is crossed after 127 tics. */
    for (int tick_frame = 0; tick_frame < 18; ++tick_frame) {
        TEST_ASSERT_TRUE(wolf_world_state_update(
            &world, 0.1f, camera.position[0], camera.position[2],
            &geometry_changed));
    }
    TEST_ASSERT_TRUE(wolf_world_state_update(
        &world, 1.0f / 70.0f, camera.position[0], camera.position[2],
        &geometry_changed));
    TEST_ASSERT_TRUE(geometry_changed);
    TEST_ASSERT_TRUE(world.pushwall.active);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 128.0f, world.pushwall.elapsed_ticks);

    /* The second tile takes another original 128 tics, ending at pwallstate 256. */
    for (int tick_frame = 0; tick_frame < 18; ++tick_frame) {
        TEST_ASSERT_TRUE(wolf_world_state_update(
            &world, 0.1f, camera.position[0], camera.position[2],
            &geometry_changed));
    }
    TEST_ASSERT_TRUE(wolf_world_state_update(
        &world, 2.0f / 70.0f, camera.position[0], camera.position[2],
        &geometry_changed));
    TEST_ASSERT_FALSE(world.pushwall.active);
    TEST_ASSERT_EQUAL_UINT16(
        1u, world.level.wall_tiles[2u * WOLF_LEVEL_PLANE_WIDTH + 4u]);
    TEST_ASSERT_EQUAL_UINT16(
        0u, world.level.wall_tiles[2u * WOLF_LEVEL_PLANE_WIDTH + 2u]);

    wolf_input_destroy(input);
}

/* Move right past a single info-plane object and return the final world-space X coordinate. */
static bool move_right_with_object(uint16_t marker, float *final_x)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();

    if (input == NULL || final_x == NULL) {
        wolf_input_destroy(input);
        return false;
    }
    wolf_camera_initialize(&camera);
    if (!create_open_test_world(&world)) {
        wolf_input_destroy(input);
        return false;
    }

    world.level.object_tiles[2u * WOLF_LEVEL_PLANE_WIDTH + 3u] = marker;
    set_key(input, SDL_SCANCODE_D, true);
    if (!wolf_player_update(&camera, input, &world, 0.1f)) {
        wolf_input_destroy(input);
        return false;
    }
    *final_x = camera.position[0];
    wolf_input_destroy(input);
    return true;
}

void test_player_cannot_walk_through_wl6_blocking_static_objects(void)
{
    float table_x;
    float armour_x;
    float barrel_x;

    /* Info markers 25, 39 and 24 are the table, suit of armour and green barrel. */
    TEST_ASSERT_TRUE(move_right_with_object(25u, &table_x));
    TEST_ASSERT_TRUE(move_right_with_object(39u, &armour_x));
    TEST_ASSERT_TRUE(move_right_with_object(24u, &barrel_x));
    TEST_ASSERT_TRUE(table_x < 0.97f);
    TEST_ASSERT_TRUE(armour_x < 0.97f);
    TEST_ASSERT_TRUE(barrel_x < 0.97f);
}

void test_player_can_walk_through_wl6_non_blocking_corpses_and_puddles(void)
{
    static const uint16_t passable_markers[] = {
        23u, /* puddle */
        32u, /* skeleton flat */
        42u, /* skeleton relaxed */
        124u /* dead guard */
    };

    for (size_t index = 0u; index < sizeof(passable_markers) / sizeof(passable_markers[0]); ++index) {
        float final_x = 0.0f;

        TEST_ASSERT_TRUE(move_right_with_object(passable_markers[index], &final_x));
        TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.0f * WALK_WORLD_IN_50_MS, final_x);
    }
}

/* Move with the given keys held for 0.05 seconds and report the distance and per-tic thrust. */
static void move_with_keys(
    const SDL_Scancode *keys,
    size_t key_count,
    float *distance,
    int32_t *thrust_per_tic)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();

    TEST_ASSERT_NOT_NULL(input);
    wolf_camera_initialize(&camera);
    TEST_ASSERT_TRUE(create_open_test_world(&world));
    for (size_t index = 0u; index < key_count; ++index) {
        set_key(input, keys[index], true);
    }
    TEST_ASSERT_TRUE(wolf_player_update_with_actors(
        &camera, input, &world, NULL, 0u, 0.05f, thrust_per_tic));
    *distance = sqrtf(
        camera.position[0] * camera.position[0] +
        camera.position[2] * camera.position[2]);
    wolf_input_destroy(input);
}

/* PollKeyboardMove: running doubles the move; ControlMovement backs off with BACKMOVESCALE 100, not 150. */
void test_player_runs_at_double_speed_and_backs_away_more_slowly(void)
{
    static const SDL_Scancode run_forward[] = {SDL_SCANCODE_LSHIFT, SDL_SCANCODE_W};
    static const SDL_Scancode walk_back[] = {SDL_SCANCODE_S};
    float distance = 0.0f;
    int32_t thrust = 0;

    move_with_keys(run_forward, 2u, &distance, &thrust);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.0f * WALK_WORLD_IN_50_MS, distance);
    TEST_ASSERT_EQUAL_INT32(10500, thrust);

    move_with_keys(walk_back, 1u, &distance, &thrust);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, WALK_WORLD_IN_50_MS * 100.0f / 150.0f, distance);
    TEST_ASSERT_EQUAL_INT32(3500, thrust);
}

/* thrustspeed reaches RUNSPEED when running or walking diagonally, but not walking straight. */
void test_player_thrust_reaches_run_speed_only_when_running_or_diagonal(void)
{
    static const SDL_Scancode walk[] = {SDL_SCANCODE_W};
    static const SDL_Scancode diagonal[] = {SDL_SCANCODE_W, SDL_SCANCODE_A};
    static const SDL_Scancode run_strafe[] = {SDL_SCANCODE_RSHIFT, SDL_SCANCODE_D};
    float distance = 0.0f;
    int32_t thrust = 0;

    move_with_keys(walk, 1u, &distance, &thrust);
    TEST_ASSERT_EQUAL_INT32(5250, thrust);
    TEST_ASSERT_TRUE(thrust < WOLF_PLAYER_RUN_SPEED);
    move_with_keys(diagonal, 2u, &distance, &thrust);
    TEST_ASSERT_TRUE(thrust >= WOLF_PLAYER_RUN_SPEED);
    move_with_keys(run_strafe, 2u, &distance, &thrust);
    TEST_ASSERT_TRUE(thrust >= WOLF_PLAYER_RUN_SPEED);
}

/* TryMove keeps the player's centre more than MINACTORDIST (one tile) from a live enemy on some axis. */
void test_player_is_blocked_within_one_tile_of_a_live_enemy(void)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();
    WolfActor enemy = {0};

    TEST_ASSERT_NOT_NULL(input);
    wolf_camera_initialize(&camera);
    TEST_ASSERT_TRUE(create_open_test_world(&world));
    enemy.active = true;
    enemy.shootable = true;
    enemy.tile_x = 3u;
    enemy.tile_y = 2u;
    enemy.position_x = WOLF_WORLD_TILE_SIZE;
    enemy.position_z = 0.0f;
    set_key(input, SDL_SCANCODE_D, true);

    TEST_ASSERT_TRUE(wolf_player_update_with_actors(
        &camera, input, &world, &enemy, 1u, 0.05f, NULL));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, camera.position[0]);

    /* A dead enemy is no longer shootable and no longer blocks. */
    enemy.shootable = false;
    TEST_ASSERT_TRUE(wolf_player_update_with_actors(
        &camera, input, &world, &enemy, 1u, 0.05f, NULL));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, WALK_WORLD_IN_50_MS, camera.position[0]);

    wolf_input_destroy(input);
}

void test_player_rejects_invalid_state_and_frame_time(void)
{
    WolfCamera camera;
    WolfWorldState world = {0};
    WolfInput *input = create_test_input();

    TEST_ASSERT_NOT_NULL(input);
    wolf_camera_initialize(&camera);
    TEST_ASSERT_TRUE(create_open_test_world(&world));

    TEST_ASSERT_FALSE(wolf_player_update(NULL, input, &world, 0.016f));
    TEST_ASSERT_FALSE(wolf_player_update(&camera, input, NULL, 0.016f));
    TEST_ASSERT_FALSE(wolf_player_update(&camera, input, &world, -0.01f));
    TEST_ASSERT_FALSE(wolf_player_update(&camera, input, &world, NAN));

    wolf_input_destroy(input);
}
