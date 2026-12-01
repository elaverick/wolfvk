#ifndef WOLFVK_PLAYER_CONTROLLER_H
#define WOLFVK_PLAYER_CONTROLLER_H

#include "wolfvk/actor.h"
#include "wolfvk/camera.h"
#include "wolfvk/game_world.h"
#include "wolfvk/input.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * RUNSPEED (WL_DEF.H): an enemy shot is harder to land once the player's
 * thrust for the tic reaches this many global units. Walking straight ahead
 * (35 * 150 = 5250) stays under it; running or walking diagonally does not.
 */
#define WOLF_PLAYER_RUN_SPEED 6000

/*
 * Apply mouse-look and the original keyboard movement (Shift runs). Live
 * enemies in the actor list block the player as TryMove did. The thrust the
 * keys give for one 70 Hz tic is written to thrust_per_tic when it is not
 * NULL, in the original global units used by RUNSPEED.
 */
bool wolf_player_update_with_actors(
    WolfCamera *camera,
    const WolfInput *input,
    const WolfWorldState *world,
    const WolfActor *actors,
    uint32_t actor_count,
    float delta_seconds,
    int32_t *thrust_per_tic);

/* As wolf_player_update_with_actors, with no enemies to collide with. */
bool wolf_player_update(
    WolfCamera *camera,
    const WolfInput *input,
    const WolfWorldState *world,
    float delta_seconds);

#endif
