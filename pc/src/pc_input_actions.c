/* PC port: contextual semantic input actions, independent of SDL and the legacy DS2 report. */
#include <limits.h>
#include <string.h>

#include "pc_input_actions.h"

typedef struct
{
    unsigned int overrides;
    unsigned char active;
} PcInputLayerState;

static PcInputBinding bindings[PC_INPUT_ACTION_MAX_BINDINGS];
static size_t binding_count;
static PcInputActionState action_state[PC_INPUT_ACTION_COUNT];
static unsigned char previous_down[PC_INPUT_ACTION_COUNT];
static unsigned int held_frames[PC_INPUT_ACTION_COUNT];
static PcInputLayerState layer_state[PC_INPUT_ACTION_LAYER_COUNT];
static PcInputActionLayerId active_layers[PC_INPUT_ACTION_MAX_LAYERS];
static size_t active_layer_count;
static PcInputActionSetId active_set;
static unsigned int repeat_delay_frames = 18;
static unsigned int repeat_interval_frames = 5;
static int context_changed;

static int valid_action(PcInputActionId action)
{
    return (action >= 0) && (action < PC_INPUT_ACTION_COUNT);
}

static int valid_context(PcInputContextType type, int id)
{
    if (type == PC_INPUT_CONTEXT_ACTION_SET)
        return (id > PC_INPUT_ACTION_SET_NONE) && (id < PC_INPUT_ACTION_SET_COUNT);
    if (type == PC_INPUT_CONTEXT_ACTION_LAYER)
        return (id >= 0) && (id < PC_INPUT_ACTION_LAYER_COUNT);
    return 0;
}

static int same_binding(const PcInputBinding* a, const PcInputBinding* b)
{
    return (a->action == b->action) &&
           (a->context_type == b->context_type) &&
           (a->context_id == b->context_id) &&
           (a->source.type == b->source.type) &&
           (a->source.code == b->source.code) &&
           (a->source.direction == b->source.direction) &&
           (a->threshold == b->threshold);
}

void pcInputActionsReset(void)
{
    binding_count = 0;
    memset(action_state, 0, sizeof(action_state));
    memset(previous_down, 0, sizeof(previous_down));
    memset(held_frames, 0, sizeof(held_frames));
    memset(layer_state, 0, sizeof(layer_state));
    memset(active_layers, 0, sizeof(active_layers));
    active_layer_count = 0;
    active_set = PC_INPUT_ACTION_SET_NONE;
    repeat_delay_frames = 18;
    repeat_interval_frames = 5;
    context_changed = 1;
}

int pcInputActionsBind(const PcInputBinding* binding)
{
    size_t i;
    PcInputBinding normalized;

    if ((binding == NULL) || !valid_action(binding->action) ||
        !valid_context(binding->context_type, binding->context_id) ||
        (binding->source.type < 0) || (binding->source.type >= PC_INPUT_SOURCE_COUNT))
        return 0;

    if ((binding->source.type == PC_INPUT_SOURCE_GAMEPAD_AXIS) &&
        (binding->source.direction != -1) && (binding->source.direction != 1))
        return 0;

    if ((binding->source.type != PC_INPUT_SOURCE_GAMEPAD_AXIS) && (binding->source.direction != 0))
        return 0;

    normalized = *binding;
    /* The ordered comparison also rejects NaN, which would silently never activate. */
    if (!(normalized.threshold <= 1.0f))
        return 0;
    if (normalized.threshold <= 0.0f)
        normalized.threshold = 0.5f;

    for (i = 0; i < binding_count; i++)
    {
        if (same_binding(&bindings[i], &normalized))
            return 1;
    }

    if (binding_count >= PC_INPUT_ACTION_MAX_BINDINGS)
        return 0;

    bindings[binding_count++] = normalized;
    context_changed = 1;
    return 1;
}

int pcInputActionsClearContextBindings(PcInputContextType context_type, int context_id)
{
    size_t read_index, write_index = 0;
    int removed = 0;

    if (!valid_context(context_type, context_id))
        return 0;

    for (read_index = 0; read_index < binding_count; read_index++)
    {
        if ((bindings[read_index].context_type == context_type) &&
            (bindings[read_index].context_id == context_id))
        {
            removed++;
            continue;
        }
        if (write_index != read_index)
            bindings[write_index] = bindings[read_index];
        write_index++;
    }

    binding_count = write_index;
    if (removed != 0)
        context_changed = 1;
    return removed;
}

int pcInputActionsSetActionSet(PcInputActionSetId action_set)
{
    if ((action_set < PC_INPUT_ACTION_SET_NONE) || (action_set >= PC_INPUT_ACTION_SET_COUNT))
        return 0;

    if (active_set != action_set)
    {
        active_set = action_set;
        context_changed = 1;
    }
    return 1;
}

int pcInputActionsSetLayerActive(PcInputActionLayerId layer, int active)
{
    size_t i;

    if ((layer < 0) || (layer >= PC_INPUT_ACTION_LAYER_COUNT))
        return 0;

    active = active != 0;

    for (i = 0; i < active_layer_count; i++)
    {
        if (active_layers[i] == layer)
            break;
    }

    if (active)
    {
        if (i < active_layer_count)
        {
            /* Re-activating an existing layer brings it to the top of the stack. */
            size_t j;
            for (j = i; j + 1 < active_layer_count; j++)
                active_layers[j] = active_layers[j + 1];
            active_layers[active_layer_count - 1] = layer;
            if (i + 1 != active_layer_count)
                context_changed = 1;
            return 1;
        }

        if (active_layer_count >= PC_INPUT_ACTION_MAX_LAYERS)
            return 0;

        active_layers[active_layer_count++] = layer;
        layer_state[layer].active = 1;
        context_changed = 1;
        return 1;
    }

    if (i < active_layer_count)
    {
        size_t j;
        for (j = i; j + 1 < active_layer_count; j++)
            active_layers[j] = active_layers[j + 1];
        active_layer_count--;
        layer_state[layer].active = 0;
        context_changed = 1;
    }

    return 1;
}

int pcInputActionsSetLayerOverrides(PcInputActionLayerId layer, unsigned int action_mask)
{
    unsigned int valid_mask = (1u << PC_INPUT_ACTION_COUNT) - 1u;

    if ((layer < 0) || (layer >= PC_INPUT_ACTION_LAYER_COUNT) || (action_mask & ~valid_mask))
        return 0;

    if (layer_state[layer].overrides != action_mask)
    {
        layer_state[layer].overrides = action_mask;
        if (layer_state[layer].active)
            context_changed = 1;
    }

    return 1;
}

static int source_matches(const PcInputBinding* binding, const PcInputPhysicalState* physical)
{
    return (binding->source.type == physical->type) && (binding->source.code == physical->code);
}

static float binding_value(const PcInputBinding* binding, const PcInputPhysicalState* physical)
{
    float value = physical->value;

    if (binding->source.type == PC_INPUT_SOURCE_GAMEPAD_AXIS)
        value *= (float)binding->source.direction;
    else
        value = (value != 0.0f) ? 1.0f : 0.0f;

    if (value < 0.0f) value = 0.0f;
    if (value > 1.0f) value = 1.0f;
    return value;
}

static int find_action_context(PcInputActionId action, PcInputContextType* type, int* id)
{
    size_t i;
    unsigned int mask = PC_INPUT_ACTION_MASK(action);

    for (i = active_layer_count; i > 0; i--)
    {
        PcInputActionLayerId layer = active_layers[i - 1];
        if ((layer_state[layer].overrides & mask) != 0)
        {
            *type = PC_INPUT_CONTEXT_ACTION_LAYER;
            *id = layer;
            return 1;
        }
    }

    if (active_set != PC_INPUT_ACTION_SET_NONE)
    {
        *type = PC_INPUT_CONTEXT_ACTION_SET;
        *id = active_set;
        return 1;
    }

    return 0;
}

static float evaluate_action(PcInputActionId action, const PcInputPhysicalState* physical, size_t physical_count)
{
    PcInputContextType context_type;
    int context_id;
    size_t i, j;
    float value = 0.0f;

    if (!find_action_context(action, &context_type, &context_id))
        return 0.0f;

    for (i = 0; i < binding_count; i++)
    {
        const PcInputBinding* binding = &bindings[i];
        if ((binding->action != action) || (binding->context_type != context_type) ||
            (binding->context_id != context_id))
            continue;

        for (j = 0; j < physical_count; j++)
        {
            float candidate;
            if (!source_matches(binding, &physical[j]))
                continue;

            candidate = binding_value(binding, &physical[j]);
            if (candidate >= binding->threshold && candidate > value)
                value = candidate;
        }
    }

    return value;
}

void pcInputActionsUpdate(const PcInputPhysicalState* physical, size_t physical_count)
{
    int i;

    if ((physical == NULL) || (physical_count == 0))
        physical_count = 0;

    for (i = 0; i < PC_INPUT_ACTION_COUNT; i++)
    {
        PcInputActionState* state = &action_state[i];
        float value = evaluate_action((PcInputActionId)i, physical, physical_count);
        int is_down = value > 0.0f;

        state->down = (unsigned char)is_down;
        state->value = value;
        state->pressed = (unsigned char)(is_down && !previous_down[i]);
        state->released = (unsigned char)(!is_down && previous_down[i]);
        state->repeat = state->pressed;

        if (context_changed)
        {
            /* A held physical control must not create a phantom edge when its meaning changes. */
            state->pressed = 0;
            state->released = 0;
            state->repeat = 0;
            held_frames[i] = is_down ? 1u : 0u;
        }
        else if (is_down)
        {
            if (state->pressed)
                held_frames[i] = 0;
            else if (held_frames[i] < UINT_MAX)
                held_frames[i]++;

            if (!state->pressed && repeat_interval_frames != 0 &&
                held_frames[i] >= repeat_delay_frames &&
                ((held_frames[i] - repeat_delay_frames) % repeat_interval_frames) == 0)
                state->repeat = 1;
        }
        else
        {
            held_frames[i] = 0;
        }

        previous_down[i] = (unsigned char)is_down;
    }

    context_changed = 0;
}

const PcInputActionState* pcInputActionGetState(PcInputActionId action)
{
    if (!valid_action(action))
        return NULL;
    return &action_state[action];
}

int pcInputActionDown(PcInputActionId action)
{
    const PcInputActionState* state = pcInputActionGetState(action);
    return (state != NULL) && state->down;
}

int pcInputActionPressed(PcInputActionId action)
{
    const PcInputActionState* state = pcInputActionGetState(action);
    return (state != NULL) && state->pressed;
}

int pcInputActionReleased(PcInputActionId action)
{
    const PcInputActionState* state = pcInputActionGetState(action);
    return (state != NULL) && state->released;
}

int pcInputActionRepeat(PcInputActionId action)
{
    const PcInputActionState* state = pcInputActionGetState(action);
    return (state != NULL) && state->repeat;
}

float pcInputActionValue(PcInputActionId action)
{
    const PcInputActionState* state = pcInputActionGetState(action);
    return (state != NULL) ? state->value : 0.0f;
}

void pcInputActionsSetRepeatTiming(unsigned int delay_frames, unsigned int interval_frames)
{
    repeat_delay_frames = delay_frames;
    repeat_interval_frames = interval_frames;
}
