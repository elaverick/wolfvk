#ifndef WOLFVK_GAME_WORLD_H
#define WOLFVK_GAME_WORLD_H

#include "wolfvk/bonus_items.h"
#include "wolfvk/level.h"
#include "wolfvk/player_state.h"
#include "wolfvk/vulkan_renderer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WOLF_WORLD_MAX_DOORS 64u
#define WOLF_WORLD_DOOR_OPEN_POSITION 0xffffu
#define WOLF_WORLD_DOOR_TICKS_PER_SECOND 70.0f
#define WOLF_WORLD_DOOR_SPEED_PER_TIC 1024.0f
#define WOLF_WORLD_DOOR_OPEN_TICKS 300.0f
#define WOLF_WORLD_PUSHWALL_TILE_TICKS 128.0f

/* NUMAREAS: the original number of distinct floor area codes (107..143). */
#define WOLF_WORLD_AREA_COUNT 37u
/* A tile with no area code, such as a wall or a hand-built test map's floor. */
#define WOLF_WORLD_NO_AREA UINT8_MAX

typedef enum WolfDoorAction {
    WOLF_DOOR_CLOSED = 0,
    WOLF_DOOR_OPENING,
    WOLF_DOOR_OPEN,
    WOLF_DOOR_CLOSING
} WolfDoorAction;

typedef struct WolfDoor {
    /* Set while DoorOpening has joined the two rooms either side of the door. */
    bool areas_connected;
    uint8_t tile_x;
    uint8_t tile_y;
    bool vertical;
    uint8_t lock_type;
    WolfDoorAction action;
    uint32_t position;
    float open_ticks;
} WolfDoor;

typedef struct WolfPushWall {
    bool active;
    uint8_t source_x;
    uint8_t source_y;
    uint16_t wall_tile;
    int8_t direction_x;
    int8_t direction_y;
    float elapsed_ticks;
    bool second_tile_available;
} WolfPushWall;

typedef struct WolfWorldState {
    WolfLevel level;
    WolfDoor doors[WOLF_WORLD_MAX_DOORS];
    uint8_t door_at[WOLF_LEVEL_PLANE_WORDS];
    uint16_t door_count;
    uint16_t texture_page_count;
    /* Health, ammunition, keys and score; door locks check these keys. */
    WolfPlayerState player;
    bool has_secret_walls;
    WolfPushWall pushwall;
    uint32_t geometry_revision;
    /*
     * Original rooms (WL_ACT1.C areaconnect/areabyplayer). Each floor tile
     * belongs to one of NUMAREAS areas; open doors join areas, and enemies
     * only notice the player from an area joined to the player's.
     */
    uint8_t area_at[WOLF_LEVEL_PLANE_WORDS];
    uint8_t area_connections[WOLF_WORLD_AREA_COUNT][WOLF_WORLD_AREA_COUNT];
    bool area_by_player[WOLF_WORLD_AREA_COUNT];
    uint8_t player_area;
} WolfWorldState;

/* Copy a decoded WL6 level and initialise its original door and secret-wall markers. */
bool wolf_world_state_init(
    WolfWorldState *world,
    const WolfLevel *level,
    uint16_t texture_page_count);

/* True if a valid secret-wall marker is in the immediately facing map cell. */
bool wolf_world_state_has_secret_wall_ahead(
    const WolfWorldState *world,
    float player_world_x,
    float player_world_z,
    float player_yaw_radians);

/* Activate the original Use action in the cardinal direction nearest the player's yaw. */
bool wolf_world_state_use(
    WolfWorldState *world,
    float player_world_x,
    float player_world_z,
    float player_yaw_radians);

/* Advance doors and pushwalls using the original 70 Hz timing model. */
bool wolf_world_state_update(
    WolfWorldState *world,
    float delta_seconds,
    float player_world_x,
    float player_world_z,
    bool *geometry_changed);

/* Apply map-cell and moving-wall collision using the player's circular footprint. */
bool wolf_world_state_position_overlaps_solid(
    const WolfWorldState *world,
    float player_world_x,
    float player_world_z,
    float player_radius_tiles);

/*
 * The original actorat test for the player: walls, doors that are not fully
 * open, a moving pushwall's two cells, blocking static objects and anything
 * outside the map are solid.
 */
bool wolf_world_state_tile_blocks_player(
    const WolfWorldState *world,
    int tile_x,
    int tile_y);

/*
 * Record the player's current area, as Thrust did, and rebuild the set of
 * areas joined to it (ConnectAreas).
 */
void wolf_world_state_update_player_area(
    WolfWorldState *world,
    float player_world_x,
    float player_world_z);

/*
 * areabyplayer for the area of one tile. Maps without area codes (hand-built
 * test maps) treat every tile as joined, so hearing falls back to sight.
 */
bool wolf_world_state_tile_area_joined_to_player(
    const WolfWorldState *world,
    uint16_t tile_x,
    uint16_t tile_y);

/* Enemy actors may open ordinary doors and wait until the panel is fully open. */
bool wolf_world_state_actor_request_door_open(
    WolfWorldState *world, uint16_t tile_x, uint16_t tile_y);
bool wolf_world_state_actor_door_is_open(
    const WolfWorldState *world, uint16_t tile_x, uint16_t tile_y);

/*
 * Pick up keys, health, ammunition, weapons and treasure in the original grab
 * range just ahead of the player, applying them to world->player and removing
 * them from the map. Returns true if anything was picked up.
 */
bool wolf_world_state_collect_bonuses(
    WolfWorldState *world,
    float player_world_x,
    float player_world_z,
    float player_yaw_radians);

/*
 * As above, while also returning the exact bonus types collected during this
 * frame. At most nine adjacent map cells can be collected in one call.
 */
bool wolf_world_state_collect_bonuses_with_events(
    WolfWorldState *world,
    float player_world_x,
    float player_world_z,
    float player_yaw_radians,
    WolfBonusType *collected_bonuses,
    size_t bonus_capacity,
    size_t *collected_count);

/* Dynamic geometry reserves one two-sided quad per door and four for a map with pushwalls. */
uint32_t wolf_world_state_dynamic_quad_count(const WolfWorldState *world);

/* Rebuild the fixed-size animated door and pushwall section of the scene mesh. */
bool wolf_world_state_build_dynamic_quads(
    const WolfWorldState *world,
    VulkanQuad *quads,
    uint32_t quad_count);

/* True while a door panel or secret wall is visibly moving. */
bool wolf_world_state_has_animated_geometry(const WolfWorldState *world);

/* Incremented when a secret wall leaves or finally occupies a map cell. */
uint32_t wolf_world_state_geometry_revision(const WolfWorldState *world);

#endif
