# Semantic input actions — prototype

This branch introduces the first PC-side semantic-action slice. It does **not** replace the legacy DS2 report globally.

## Architecture

The PC platform samples physical keyboard/gamepad bindings and supplies semantic down states to
`pcInputActionsUpdate()` once per presented game frame. The action layer derives:

- `down`: held in the current frame.
- `pressed`: rising edge, true for one frame.
- `released`: falling edge, true for one frame.
- `repeat`: true on the initial press and then after 18 held frames, every 5 frames.
- `value`: digital value, 1.0 while held and 0.0 otherwise.

Action IDs are reserved for the audited gameplay/menu actions. In this prototype only
`PC_INPUT_ACTION_SKIP_MOVIES` has a physical binding; the remaining IDs are scaffolding and stay
inactive until migrated.

## SkipMovies

The two movie-cancel callsites in `sdfunc.c` now query
`pcInputActionPressed(PC_INPUT_ACTION_SKIP_MOVIES)`. They no longer inspect
`rmi.MVCancelButton` or a `Pad[].press` mask.

The existing `MovieInfo.MovieCancelFlag` checks remain unchanged: a movie that the game marks as
non-cancellable still cannot be skipped by this action.

When no new binding is specified, the platform preserves the existing per-movie default:
- ordinary movies: the old Cross source (the current `key_cross` / `pad_cross` values);
- `MV_016.PSS`: the old Start source (the current `key_start` / `pad_start` values).

An explicit SkipMovies binding overrides that compatibility default for the corresponding device:

```ini
key_skipmovies=Escape
pad_skipmovies=back
```

Use `none` to intentionally disable one source. If one of the two settings is omitted, that device
continues to use the movie-specific default. SDL scancode names and SDL gamepad button/trigger names
are accepted, using the same name format as the existing `key_*` and `pad_*` settings.

The first prototype exposes these two INI settings directly; the existing configuration UI has not
yet been migrated to semantic actions.

## Scope and compatibility

- The old DS2 report and all unmigrated consumers remain in place.
- New action consumers must query action IDs directly; do not convert them back into DS2 bits.
- This change does not migrate Options, Start, Attack, Accept/Cancel, movement, Aim, Map, Status,
  Interact, Pause or Resume.
- Existing input replay/recording continues to describe the legacy DS2 report; action-specific
  replay recording is not part of this slice.
