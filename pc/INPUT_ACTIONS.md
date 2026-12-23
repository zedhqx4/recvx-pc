# Contextual semantic input actions

This branch starts a new input architecture for the PC port. Its governing rule is:

> The game defines the actions; the player decides which physical controls execute them.

The action system must not treat the DualShock 2 report as the canonical input model. The PS2
report remains a compatibility interface for code that has not yet been migrated, not the source
of truth for the new action system.

## Model

### Physical sources

A physical source is a keyboard scancode, a standardized gamepad button, or a gamepad axis. The
core does not include SDL headers: the platform adapter translates SDL input into this small
platform-neutral representation.

A binding connects one physical source to one semantic action in one context. Bindings are many-
to-many:

- An action may have several physical bindings (keyboard and controller, for example).
- One physical source may execute different actions in different contexts.
- A physical source may intentionally execute more than one action in the same context.

### Action Sets

Exactly one base Action Set is active:

- `Title`
- `Gameplay`
- `Menu`

The set identifies the main interaction mode. The same physical source can therefore have
unrelated meanings in different sets without being translated into another controller's button.

### Action Layers

Layers are overlays on the current Action Set. They are ordered; the most recently activated
layer has the highest priority. A layer can override selected actions while leaving every other
action inherited from the lower layer or base set.

An override is explicit. If a layer owns an action but contains no binding for it, that action is
unbound while the layer is active. This is how a cinematic layer can suppress `Options` while
routing the same physical control to `Skip`.

The first core defines `Cinematic` and `Modal` layers. The game-state resolver that activates
them is deliberately not part of this first core.

## Reference mappings

These are examples of the intended model, not yet shipped defaults or active game bindings:

| Physical control | Context | Semantic action |
|---|---|---|
| GameCube B | Gameplay | `Run` |
| GameCube B | Menu | `Cancel` |
| GameCube START | Title | `PressStart` |
| GameCube START | Gameplay | `Options` |
| GameCube START | Gameplay + Cinematic layer | `Skip` |

For the final START row, the Cinematic layer overrides `Options` and `Skip`; it binds START to
`Skip`. This produces one action instead of triggering both `Options` and `Skip`.

The player must be free to replace any of these defaults. For example, `Cancel` may be bound to
Xbox X or PlayStation Triangle regardless of the platform's conventional face-button layout.

## Action state

Every resolved action exposes:

- `down`: currently active / held.
- `pressed`: rising edge.
- `released`: falling edge.
- `repeat`: initial press and then frame-based repeat.
- `value`: normalized value from 0.0 to 1.0 (digital or analog).

The initial repeat defaults match the first prototype: 18 held frames before repeats, then every
5 frames. The timing is configurable in the core.

Changing Action Sets or activating/deactivating an Action Layer while a physical control is held
must not synthesize a `pressed` or `released` edge. The new action may report `down`, but it will
not fire an accidental one-shot action until the player releases and presses again.

## Core boundary in this branch

`pc_input_actions.c` implements the platform-neutral binding resolver and per-action state.
It intentionally does not yet:

- read SDL or choose a controller-family profile;
- decide which Action Set or Layer the game is currently in;
- edit bindings through `recvx-config.exe` or persist new binding syntax;
- translate semantic actions back into the DualShock 2 report;
- migrate existing game callsites.

The existing legacy input path is unchanged. New `.c` files under `pc/src` are included by the
current `pc/tools/common.py` source glob, so this core needs no explicit build-list edit.

## Core test

The standalone test verifies contextual START routing (`PressStart` / `Options` / `Skip`),
GameCube B routing (`Run` / `Cancel`), layer overrides, context changes while controls are held,
keyboard alternatives and signed analog-axis bindings.

From the repository root, with a C compiler available:

```sh
cc -std=c99 -Wall -Wextra -Werror -Ipc/include \
  pc/src/pc_input_actions.c pc/tests/test_input_actions.c \
  -o /tmp/test_input_actions && /tmp/test_input_actions
```

## Next integration stages

1. Add an SDL adapter that snapshots raw keyboard, gamepad buttons and axes into physical sources.
2. Add device-family default profiles and a user-editable binding format that supports multiple
   bindings, explicit unbinds and per-context overrides.
3. Implement a single game-state resolver for Action Sets and Layers, based only on verified
   runtime state transitions.
4. Migrate one vertical slice at a time, keeping the legacy DS2 path available for untouched code.
5. Move the settings UI and control glyphs to the semantic binding model.
