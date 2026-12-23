/* PC port: semantic input actions, independent of the emulated DualShock 2 report. */
#pragma once

typedef enum {
    PC_INPUT_ACTION_SKIP_MOVIES = 0,
    PC_INPUT_ACTION_OPTIONS,
    PC_INPUT_ACTION_START,
    PC_INPUT_ACTION_ATTACK,
    PC_INPUT_ACTION_ACCEPT,
    PC_INPUT_ACTION_CANCEL,
    PC_INPUT_ACTION_RUN,
    PC_INPUT_ACTION_FORWARD,
    PC_INPUT_ACTION_BACKWARD,
    PC_INPUT_ACTION_TURN_LEFT,
    PC_INPUT_ACTION_TURN_RIGHT,
    PC_INPUT_ACTION_AIM,
    PC_INPUT_ACTION_CHANGE_AIM,
    PC_INPUT_ACTION_MAP,
    PC_INPUT_ACTION_STATUS,
    PC_INPUT_ACTION_INTERACT,
    PC_INPUT_ACTION_PAUSE,
    PC_INPUT_ACTION_RESUME,
    PC_INPUT_ACTION_COUNT
} PcInputActionId;

typedef struct {
    unsigned char down;
    unsigned char pressed;
    unsigned char released;
    unsigned char repeat;
    float value;
} PcInputActionState;

/* Called once per presented game frame with the current semantic down states. */
void pcInputActionsUpdate(const unsigned char down[PC_INPUT_ACTION_COUNT]);

/* State remains valid until the next pcInputActionsUpdate(). Invalid IDs return NULL. */
const PcInputActionState* pcInputActionGetState(PcInputActionId action);
int pcInputActionPressed(PcInputActionId action);

/* Compatibility default used by movie playback when no SkipMovies override exists. */
typedef enum {
    PC_INPUT_MOVIE_SKIP_DEFAULT_ATTACK = 0,
    PC_INPUT_MOVIE_SKIP_DEFAULT_START = 1
} PcInputMovieSkipDefault;

/* The movie wrapper sets this before starting playback. Explicit INI binds override it. */
void pcInputActionSetMovieSkipDefault(PcInputMovieSkipDefault binding);
