/* PC port: frame-based semantic action state, independent of the DS2 report. */
#include <limits.h>
#include <stddef.h>

#include "pc_input_actions.h"

#define ACTION_REPEAT_DELAY_FRAMES 18u
#define ACTION_REPEAT_INTERVAL_FRAMES 5u

static PcInputActionState action_state[PC_INPUT_ACTION_COUNT];
static unsigned char previous_down[PC_INPUT_ACTION_COUNT];
static unsigned int held_frames[PC_INPUT_ACTION_COUNT];

void pcInputActionsUpdate(const unsigned char down[PC_INPUT_ACTION_COUNT])
{
    int i;

    for (i = 0; i < PC_INPUT_ACTION_COUNT; i++)
    {
        int is_down = (down != NULL) && (down[i] != 0);
        PcInputActionState* state = &action_state[i];

        state->down = (unsigned char)is_down;
        state->pressed = (unsigned char)(is_down && !previous_down[i]);
        state->released = (unsigned char)(!is_down && previous_down[i]);
        state->repeat = state->pressed;

        if (is_down)
        {
            if (state->pressed)
            {
                held_frames[i] = 0;
            }
            else
            {
                if (held_frames[i] < UINT_MAX)
                {
                    held_frames[i]++;
                }

                if ((held_frames[i] >= ACTION_REPEAT_DELAY_FRAMES) &&
                    (((held_frames[i] - ACTION_REPEAT_DELAY_FRAMES) % ACTION_REPEAT_INTERVAL_FRAMES) == 0))
                {
                    state->repeat = 1;
                }
            }
        }
        else
        {
            held_frames[i] = 0;
        }

        state->value = is_down ? 1.0f : 0.0f;
        previous_down[i] = (unsigned char)is_down;
    }
}

const PcInputActionState* pcInputActionGetState(PcInputActionId action)
{
    if ((action < 0) || (action >= PC_INPUT_ACTION_COUNT))
    {
        return NULL;
    }

    return &action_state[action];
}

int pcInputActionPressed(PcInputActionId action)
{
    const PcInputActionState* state = pcInputActionGetState(action);
    return (state != NULL) && (state->pressed != 0);
}
