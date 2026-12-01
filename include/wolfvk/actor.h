#ifndef WOLFVK_ACTOR_H
#define WOLFVK_ACTOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WOLF_ACTOR_ANIMATION_NAME_LENGTH 24u
#define WOLF_ACTOR_STATE_NONE UINT16_MAX

typedef enum WolfGuardState {
    WOLF_GUARD_STATE_STAND = 0u,
    WOLF_GUARD_STATE_PATROL_FIRST = 1u,
    WOLF_GUARD_STATE_PATROL_LAST = 6u,
    WOLF_GUARD_STATE_CHASE_FIRST = 7u,
    WOLF_GUARD_STATE_CHASE_LAST = 12u,
    WOLF_GUARD_STATE_SHOOT_FIRST = 13u,
    WOLF_GUARD_STATE_SHOOT_ACTION = 14u,
    WOLF_GUARD_STATE_SHOOT_LAST = 15u,
    WOLF_GUARD_STATE_PAIN_FIRST = 16u,
    WOLF_GUARD_STATE_PAIN_LAST = 17u,
    WOLF_GUARD_STATE_DIE_FIRST = 18u,
    WOLF_GUARD_STATE_DIE_LAST = 20u,
    WOLF_GUARD_STATE_DEAD = 21u,
    WOLF_GUARD_STATE_COUNT = 22u
} WolfGuardState;

/* Officer states retain the shared patrol/chase indices but use their own combat chain. */
typedef enum WolfOfficerState {
    WOLF_OFFICER_STATE_STAND = 0u,
    WOLF_OFFICER_STATE_PATROL_FIRST = 1u,
    WOLF_OFFICER_STATE_PATROL_LAST = 6u,
    WOLF_OFFICER_STATE_CHASE_FIRST = 7u,
    WOLF_OFFICER_STATE_CHASE_LAST = 12u,
    WOLF_OFFICER_STATE_SHOOT_FIRST = 13u,
    WOLF_OFFICER_STATE_SHOOT_ACTION = 14u,
    WOLF_OFFICER_STATE_SHOOT_LAST = 15u,
    WOLF_OFFICER_STATE_PAIN_FIRST = 16u,
    WOLF_OFFICER_STATE_PAIN_LAST = 17u,
    WOLF_OFFICER_STATE_DIE_FIRST = 18u,
    WOLF_OFFICER_STATE_DIE_LAST = 21u,
    WOLF_OFFICER_STATE_DEAD = 22u,
    WOLF_OFFICER_STATE_COUNT = 23u
} WolfOfficerState;

/* SS soldiers use a nine-state burst with four independently timed shots. */
typedef enum WolfSSState {
    WOLF_SS_STATE_STAND = 0u,
    WOLF_SS_STATE_PATROL_FIRST = 1u,
    WOLF_SS_STATE_PATROL_LAST = 6u,
    WOLF_SS_STATE_CHASE_FIRST = 7u,
    WOLF_SS_STATE_CHASE_LAST = 12u,
    WOLF_SS_STATE_SHOOT_FIRST = 13u,
    WOLF_SS_STATE_SHOOT_ACTION_1 = 14u,
    WOLF_SS_STATE_SHOOT_ACTION_2 = 16u,
    WOLF_SS_STATE_SHOOT_ACTION_3 = 18u,
    WOLF_SS_STATE_SHOOT_ACTION_4 = 20u,
    WOLF_SS_STATE_SHOOT_LAST = 21u,
    WOLF_SS_STATE_PAIN_FIRST = 22u,
    WOLF_SS_STATE_PAIN_LAST = 23u,
    WOLF_SS_STATE_DIE_FIRST = 24u,
    WOLF_SS_STATE_DIE_LAST = 26u,
    WOLF_SS_STATE_DEAD = 27u,
    WOLF_SS_STATE_COUNT = 28u
} WolfSSState;

/* Mutants use a shorter two-shot attack chain and four-frame death animation. */
typedef enum WolfMutantState {
    WOLF_MUTANT_STATE_STAND = 0u,
    WOLF_MUTANT_STATE_PATROL_FIRST = 1u,
    WOLF_MUTANT_STATE_PATROL_LAST = 6u,
    WOLF_MUTANT_STATE_CHASE_FIRST = 7u,
    WOLF_MUTANT_STATE_CHASE_LAST = 12u,
    WOLF_MUTANT_STATE_SHOOT_FIRST = 13u,
    WOLF_MUTANT_STATE_SHOOT_ACTION_1 = 13u,
    WOLF_MUTANT_STATE_SHOOT_ACTION_2 = 15u,
    WOLF_MUTANT_STATE_SHOOT_LAST = 16u,
    WOLF_MUTANT_STATE_PAIN_FIRST = 17u,
    WOLF_MUTANT_STATE_PAIN_LAST = 18u,
    WOLF_MUTANT_STATE_DIE_FIRST = 19u,
    WOLF_MUTANT_STATE_DIE_LAST = 22u,
    WOLF_MUTANT_STATE_DEAD = 23u,
    WOLF_MUTANT_STATE_COUNT = 24u
} WolfMutantState;

#define WOLF_ACTOR_STATE_MAX_COUNT WOLF_SS_STATE_COUNT

typedef enum WolfActorFamily {
    WOLF_ACTOR_GUARD = 0,
    WOLF_ACTOR_OFFICER,
    WOLF_ACTOR_SS,
    WOLF_ACTOR_MUTANT,
    WOLF_ACTOR_FAMILY_COUNT
} WolfActorFamily;

typedef enum WolfActorDirection {
    WOLF_ACTOR_DIRECTION_EAST = 0,
    WOLF_ACTOR_DIRECTION_NORTH_EAST,
    WOLF_ACTOR_DIRECTION_NORTH,
    WOLF_ACTOR_DIRECTION_NORTH_WEST,
    WOLF_ACTOR_DIRECTION_WEST,
    WOLF_ACTOR_DIRECTION_SOUTH_WEST,
    WOLF_ACTOR_DIRECTION_SOUTH,
    WOLF_ACTOR_DIRECTION_SOUTH_EAST,
    WOLF_ACTOR_DIRECTION_NONE
} WolfActorDirection;

typedef struct WolfActor WolfActor;
typedef void (*WolfActorStateCallback)(WolfActor *actor, void *context);

/*
 * A state definition is immutable shared data. Its duration is measured in
 * original 70 Hz game tics; zero denotes a persistent state such as standing.
 */
typedef struct WolfActorStateDefinition {
    const char *animation;
    uint8_t pose;
    uint16_t duration_tics;
    uint16_t next_state;
    WolfActorStateCallback think;
    WolfActorStateCallback on_enter;
} WolfActorStateDefinition;

/*
 * Per-instance actor data. Animation/state data remains in the shared
 * definition table, while position, health and elapsed timing belong here.
 */
struct WolfActor {
    uint32_t id;
    WolfActorFamily family;
    uint16_t tile_x;
    uint16_t tile_y;
    float position_x;
    float position_z;
    float yaw_radians;
    int32_t health;
    uint16_t state_id;
    uint16_t state_tics_remaining;
    uint32_t state_elapsed_tics;
    char animation[WOLF_ACTOR_ANIMATION_NAME_LENGTH];
    uint8_t pose;
    bool active;
    bool shootable;
    /* C2 grid movement: the destination tile is reserved while traversing it. */
    WolfActorDirection movement_direction;
    bool movement_enabled;
    bool movement_follow_path_arrows;
    float movement_speed_world_per_tic;
    bool movement_in_progress;
    bool movement_waiting_for_door;
    uint16_t movement_door_tile_x;
    uint16_t movement_door_tile_y;
    /* Shared perception, combat and animation state for supported humanoid enemy families. */
    bool attack_mode;
    /*
     * FL_AMBUSH: a standing enemy placed on AMBUSHTILE ignores noise and
     * reacts only once it sees the player.
     */
    bool ambush;
    bool ai_action_fired;
    bool ai_first_attack;
    bool ai_score_awarded;
    uint16_t ai_reaction_tics;
    uint32_t ai_random_state;
    /* Identifies the current state's one-shot AI action (SS bursts fire four times; mutants fire twice). */
    uint16_t ai_action_state_id;
};

/* Initialise a live actor at its decoded map position and enter its first state. */
bool wolf_actor_initialize(
    WolfActor *actor,
    uint32_t id,
    WolfActorFamily family,
    uint16_t tile_x,
    uint16_t tile_y,
    float position_x,
    float position_z,
    float yaw_radians,
    int32_t health,
    const WolfActorStateDefinition *states,
    size_t state_count,
    uint16_t initial_state,
    void *context);

/* Enter a state, resetting its tic timer and invoking its entry action once. */
bool wolf_actor_set_state(
    WolfActor *actor,
    const WolfActorStateDefinition *states,
    size_t state_count,
    uint16_t state_id,
    void *context);

/* Advance exactly one 70 Hz actor tic; a timed state changes at most once. */
bool wolf_actor_update_tic(
    WolfActor *actor,
    const WolfActorStateDefinition *states,
    size_t state_count,
    void *context);

#endif
