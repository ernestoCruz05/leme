# Touch

A touchscreen works without setup. Apps with touch support get the fingers
themselves. Everywhere else one finger acts as the mouse, and a press held for
half a second is a right click.

A `touch` block sets options for every touchscreen, and one with a device name
for that device only. `timao get inputs` lists the names.

```scfg
touch "ELAN22CA:00 04F3:22CA" {
    output eDP-1
}
```

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `enabled` | `true`, `false` | `true` | `false` ignores the touchscreen |
| `output` | an output name | the built-in panel | the output the touchscreen covers |

Three or more fingers swipe, pinch and hold with the touchpad's
[gesture bindings](keybindings.md#gestures), and one finger swiping in from an
edge of the screen is a [`screen:` binding](keybindings.md#screen-edges).

## Limits

- No stylus or drawing tablet input.
- Leme does not start an on-screen keyboard.
- In an app without touch support a finger drags like a mouse, so it does not
  scroll.
- No calibration.
- An app cannot keep a finger count for itself when a binding uses it.
