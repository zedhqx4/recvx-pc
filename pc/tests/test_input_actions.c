#include <assert.h>
#include <stdio.h>

#include "pc_input_actions.h"

/* Synthetic physical controls; the engine deliberately does not include SDL headers. */
enum { TEST_KEY_ENTER = 13, TEST_PAD_B = 2, TEST_PAD_START = 6, TEST_AXIS_LEFTY = 1 };

static PcInputBinding make_binding(PcInputActionId action, PcInputContextType context_type,
                                    int context_id, PcInputSourceType source_type, int code)
{
    PcInputBinding binding;
    binding.action = action;
    binding.context_type = context_type;
    binding.context_id = context_id;
    binding.source.type = source_type;
    binding.source.code = code;
    binding.source.direction = 0;
    binding.threshold = 0.5f;
    return binding;
}

static void update_one(PcInputPhysicalState* physical, size_t count)
{
    pcInputActionsUpdate(physical, count);
}

int main(void)
{
    PcInputPhysicalState input[2];
    PcInputBinding binding;
    unsigned int cinematic_overrides;

    pcInputActionsReset();

    /* One physical GameCube B has independent meanings in different Action Sets. */
    binding = make_binding(PC_INPUT_ACTION_RUN, PC_INPUT_CONTEXT_ACTION_SET,
                           PC_INPUT_ACTION_SET_GAMEPLAY, PC_INPUT_SOURCE_GAMEPAD_BUTTON, TEST_PAD_B);
    assert(pcInputActionsBind(&binding));
    binding.action = PC_INPUT_ACTION_CANCEL;
    binding.context_id = PC_INPUT_ACTION_SET_MENU;
    assert(pcInputActionsBind(&binding));

    /* START is PressStart on the title screen and Options during gameplay. */
    binding = make_binding(PC_INPUT_ACTION_PRESS_START, PC_INPUT_CONTEXT_ACTION_SET,
                           PC_INPUT_ACTION_SET_TITLE, PC_INPUT_SOURCE_GAMEPAD_BUTTON, TEST_PAD_START);
    assert(pcInputActionsBind(&binding));
    binding.action = PC_INPUT_ACTION_OPTIONS;
    binding.context_id = PC_INPUT_ACTION_SET_GAMEPLAY;
    assert(pcInputActionsBind(&binding));

    /* Cinematic is an overlay: it replaces Options with Skip for the same physical START. */
    binding = make_binding(PC_INPUT_ACTION_SKIP, PC_INPUT_CONTEXT_ACTION_LAYER,
                           PC_INPUT_ACTION_LAYER_CINEMATIC, PC_INPUT_SOURCE_GAMEPAD_BUTTON, TEST_PAD_START);
    assert(pcInputActionsBind(&binding));
    cinematic_overrides = PC_INPUT_ACTION_MASK(PC_INPUT_ACTION_OPTIONS) |
                          PC_INPUT_ACTION_MASK(PC_INPUT_ACTION_SKIP);
    assert(pcInputActionsSetLayerOverrides(PC_INPUT_ACTION_LAYER_CINEMATIC, cinematic_overrides));

    input[0].type = PC_INPUT_SOURCE_GAMEPAD_BUTTON;
    input[0].code = TEST_PAD_START;
    input[0].value = 0.0f;
    input[1].type = PC_INPUT_SOURCE_GAMEPAD_BUTTON;
    input[1].code = TEST_PAD_B;
    input[1].value = 0.0f;

    assert(pcInputActionsSetActionSet(PC_INPUT_ACTION_SET_TITLE));
    update_one(input, 2);
    input[0].value = 1.0f;
    update_one(input, 2);
    assert(pcInputActionDown(PC_INPUT_ACTION_PRESS_START));
    assert(pcInputActionPressed(PC_INPUT_ACTION_PRESS_START));
    assert(!pcInputActionDown(PC_INPUT_ACTION_OPTIONS));

    /* Change context while START remains held: switch the meaning without a phantom press. */
    assert(pcInputActionsSetActionSet(PC_INPUT_ACTION_SET_GAMEPLAY));
    update_one(input, 2);
    assert(!pcInputActionDown(PC_INPUT_ACTION_PRESS_START));
    assert(pcInputActionDown(PC_INPUT_ACTION_OPTIONS));
    assert(!pcInputActionPressed(PC_INPUT_ACTION_OPTIONS));

    /* Release, then press again: Options receives a real edge. */
    input[0].value = 0.0f;
    update_one(input, 2);
    assert(pcInputActionReleased(PC_INPUT_ACTION_OPTIONS));
    input[0].value = 1.0f;
    update_one(input, 2);
    assert(pcInputActionPressed(PC_INPUT_ACTION_OPTIONS));

    /* Layer activation suppresses Options and routes the same START to Skip. */
    assert(pcInputActionsSetLayerActive(PC_INPUT_ACTION_LAYER_CINEMATIC, 1));
    update_one(input, 2);
    assert(!pcInputActionDown(PC_INPUT_ACTION_OPTIONS));
    assert(pcInputActionDown(PC_INPUT_ACTION_SKIP));
    assert(!pcInputActionPressed(PC_INPUT_ACTION_SKIP));

    input[0].value = 0.0f;
    update_one(input, 2);
    input[0].value = 1.0f;
    update_one(input, 2);
    assert(pcInputActionPressed(PC_INPUT_ACTION_SKIP));

    /* B is Run in Gameplay, Cancel in Menu, and keeps held state across context changes. */
    input[0].value = 0.0f;
    input[1].value = 1.0f;
    assert(pcInputActionsSetLayerActive(PC_INPUT_ACTION_LAYER_CINEMATIC, 0));
    update_one(input, 2);
    assert(pcInputActionsSetActionSet(PC_INPUT_ACTION_SET_GAMEPLAY));
    update_one(input, 2);
    assert(pcInputActionDown(PC_INPUT_ACTION_RUN));
    assert(!pcInputActionDown(PC_INPUT_ACTION_CANCEL));

    assert(pcInputActionsSetActionSet(PC_INPUT_ACTION_SET_MENU));
    update_one(input, 2);
    assert(!pcInputActionDown(PC_INPUT_ACTION_RUN));
    assert(pcInputActionDown(PC_INPUT_ACTION_CANCEL));
    assert(!pcInputActionPressed(PC_INPUT_ACTION_CANCEL);

    /* More than one physical source may feed one action (keyboard OR pad). */
    binding = make_binding(PC_INPUT_ACTION_ACCEPT, PC_INPUT_CONTEXT_ACTION_SET,
                           PC_INPUT_ACTION_SET_MENU, PC_INPUT_SOURCE_KEYBOARD, TEST_KEY_ENTER);
    assert(pcInputActionsBind(&binding));
    binding.source.type = PC_INPUT_SOURCE_GAMEPAD_BUTTON;
    binding.source.code = TEST_PAD_B;
    assert(pcInputActionsBind(&binding));

    input[0].type = PC_INPUT_SOURCE_KEYBOARD:
    input[0].code = TEST_KEY_ENTER;
    input[0].value = 0.0f;
    input[1].type = PC_INPUT_SOURCE_GAMEPAD_BUTTON;
    input[1].code = TEST_PAD_B;
    input[1].value = 1.0f;
    update_one(input, 2);
    assert(pcInputActionDown(PC_INPUT_ACTION_ACCEPT));
    assert(pcInputActionValue(PC_INPUT_ACTION_ACCEPT) == 1.0f);

    input[0].value = 1.0f;
    input[1].value = 0.0f;
    update_one(input, 2);
    assert(pcInputActionDown(PC_INPUT_ACTION_ACCEPT));

    /* Signed analog axes can be bound independently in either direction. */
    binding = make_binding(PC_INPUT_ACTION_AIM, PC_INPUT_CONTEXT_ACTION_SET,
                           PC_INPUT_ACTION_SET_GAMEPLAY, PC_INPUT_SOURCE_GAMEPAD_AXIS, TEST_AXIS_LEFTY);
    binding.source.direction = -1;
    binding.threshold = 0.25f;
    assert(pcInputActionsBind(&binding));
    assert(pcInputActionsSetActionSet(PC_INPUT_ACTION_SET_GAMEPLAY));
    input[0].type = PC_INPUT_SOURCE_GAMEPAD_AXIS;
    input[0].code = TEST_AXIS_LEFTY;
    input[0].value = -0.75f;
    update_one(input, 1);
    assert(pcInputActionDown(PC_INPUT_ACTION_AIM));
    assert(pcInputActionValue(PC_INPUT_ACTION_AIM) > 0.74f &&
           pcInputActionValue(PC_INPUT_ACTION_AIM) < 0.76f);

    /* Invalid floating thresholds must be rejected rather than becoming dead bindings. */
    binding.threshold = 0.0f / 0.0f;
    assert(!pcInputActionsBind(&binding));

    /* Repeat timing remains explicit and frame based. */
    assert(pcInputActionsSetActionSet(PC_INPUT_ACTION_SET_MENU));
    binding = make_binding(PC_INPUT_ACTION_ACCEPT, PC_INPUT_CONTEXT_ACTION_SET,
                           PC_INPUT_ACTION_SET_MENU, PC_INPUT_SOURCE_KEYBOARD, TEST_KEY_ENTER);
    /* Clear and restore the context to guarantee a fresh binding state for this check. */
    assert(pcInputActionsClearContextBindings(PC_INPUT_CONTEXT_ACTION_SET, PC_INPUT_ACTION_SET_MENU) >= 1);
    assert(pcInputActionsBind(&binding));
    pcInputActionsSetRepeatTiming(2, 2);
    input[0].type = PC_INPUT_SOURCE_KEYBOARD;
    input[0].code = TEST_KEY_ENTER;
    input[0].value = 0.0f;
    update_one(input, 1);
    input[0].value = 1.0f;
    update_one(input, 1);
    assert(pcInputActionPressed(PC_INPUT_ACTION_ACCEPT));
    assert(!pcInputActionRepeat(PC_INPUT_ACTION_ACCEPT) || pcInputActionPressed(PC_INPUT_ACTION_ACCEPT));
    update_one(input, 1);
    assert(!pcInputActionRepeat(PC_INPUT_ACTION_ACCEPT));
    update_one(input, 1);
    assert(pcInputActionRepeat(PC_INPUT_ACTION_ACCEPT));

    puts("pc_input_actions: all contextual routing tests passed");
    return 0;
}
