/* PC port: contextual semantic input actions, independent of SDL and the legacy DS2 report. */
#pragma once

#include <stddef.h>

#define PC_INPUT_ACTION_MAX_BINDINGS 256
#define PC_INPUT_ACTION_MAX_LAYERS 8
#define PC_INPUT_ACTION_MASK(action) (1u << (unsigned int)(action))

typedef enum
{
    PC_INPUT_ACTION_SET_NONE = 0,
    PC_INPUT_ACTION_SET_TITLE,
    PC_INPUT_ACTION_SET_GAMEPLAY,
    PC_INPUT_ACTION_SET_MENU,
    PC_INPUT_ACTION_SET_COUNT
} PcInputActionSetId;

typedef enum
{
    PC_INPUT_ACTION_LAYER_CINEMATIC = 0,
    PC_INPUT_ACTION_LAYER_MODAL,
    PC_INPUT_ACTION_LAYER_COUNT
} PcInputActionLayerId;

typedef enum
{
    PC_INPUT_ACTION_PRESS_START = 0,
    PC_INPUT_ACTION_OPTIONS,
    PC_INPUT_ACTION_SKIP,
    PC_INPUT_ACTION_SKIP_MOVIES,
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

typedef enum
{
    PC_INPUT_SOURCE_KEYBOARD = 0,
    PC_INPUT_SOURCE_GAMEPAD_BUTTON,
    PC_INPUT_SOURCE_GAMEPAD_AXIS,
    PC_INPUT_SOURCE_COUNT
} PcInputSourceType;

typedef enum
{
    PC_INPUT_CONTEXT_ACTION_SET = 0,
    PC_INPUT_CONTEXT_ACTION_LAYER
} PcInputContextType;

typedef struct
{
    PcInputSourceType type;
    int code;       /* SDL scancode, SDL_GamepadButton or SDL_GamepadAxis; no SDL headers here. */
    int direction; /* axis bindings only: +1 = positive half, -1 = negative half. */
} PcInputSource;

typedef struct
{
    PcInputSourceType type;
    int code;
    float value;   /* buttons: 0..1; axes: -1..1 (trigger axes may use 0..1). */
} PcInputPhysicalState;

typedef struct
{
    PcInputActionId action;
    PcInputContextType context_type;
    int context_id;              /* PcInputActionSetId or PcInputActionLayerId. */
    PcInputSource source;
    float threshold;             /* 0..1; default 0.5 when <= 0. */
} PcInputBinding;

typedef struct
{
    unsigned char down;
    unsigned char pressed;
    unsigned char released;
    unsigned char repeat;
    float value;
} PcInputActionState;

/* Clears bindings, active contexts and per-action state. Call once during platform startup. */
void pcInputActionsReset(void);

/* Multiple sources may feed one action, and one source may feed multiple actions. */
int pcInputActionsBind(const PcInputBinding* binding);
int pcInputActionsClearContextBindings(PcInputContextType context_type, int context_id);

/* Exactly one base Action Set is active. Layers are overlays; the last activated layer wins. */
int pcInputActionsSetActionSet(PcInputActionSetId action_set);
int pcInputActionsSetLayerActive(PcInputActionLayerId layer, int active);

/*
 * An override mask makes a layer own those actions completely. If an action is in the mask but
 * has no binding on that layer, it is intentionally unbound there (it does not inherit below).
 */
int pcInputActionsSetLayerOverrides(PcInputActionLayerId layer, unsigned int action_mask);

/* Called once per game frame with the current raw physical input snapshot. */
void pcInputActionsUpdate(const PcInputPhysicalState* physical, size_t physical_count);

/* The returned state is valid until the next pcInputActionsUpdate(). Invalid IDs return NULL. */
const PcInputActionState* pcInputActionGetState(PcInputActionId action);
int pcInputActionDown(PcInputActionId action);
int pcInputActionPressed(PcInputActionId action);
int pcInputActionReleased(PcInputActionId action);
int pcInputActionRepeat(PcInputActionId action);
float pcInputActionValue(PcInputActionId action);

/* Repeat is frame-based, matching the old prototype defaults (18-frame delay, 5-frame interval). */
void pcInputActionsSetRepeatTiming(unsigned int delay_frames, unsigned int interval_frames);
