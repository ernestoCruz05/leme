# Gestures

The `gestures` block tunes the swipe that switches tags, the
[touchpad edges](#touchpad-edges), [bound gestures](#bound-gestures) and the
[touchscreen](#touchscreen). The gestures themselves are
[bindings](keybindings.md#gestures).

```scfg
gestures {
    workspace_switch {
        mode single
        fingers 3
        distance 300
        threshold 0.5
        deceleration 0.997
        velocity_window 150
        occupied false
    }
}
```

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `mode` | `single`, `scrub`, `free` | `single` | how far one swipe can go, see below |
| `fingers` | `0`, or `3` and up | `3` | fingers for the swipe, `0` turns it off |
| `button` | a [mouse button](keybindings.md#mouse-buttons) other than `left` | none | button that switches tags when you hold it and move sideways |
| `distance` | above `0` | `300` | swipe distance for one tag, in touchpad units |
| `threshold` | above `0`, below `1` | `0.5` | how far into the next tag a release must be to land there |
| `deceleration` | above `0`, below `1` | `0.997` | how much a flick coasts after release |
| `velocity_window` | ms, above `0` | `150` | how much of the end of the swipe sets the flick speed |
| `occupied` | `true`, `false` | `false` | skip tags with no windows, like `focus_next_tag occupied` |

| `mode` | Effect |
| --- | --- |
| `single` | one swipe reaches the next or previous tag only |
| `scrub` | drag across several tags, release lands on one of the two in view |
| `free` | drag across several tags and let a flick coast further |

Two-finger swipes are rejected because libinput does not deliver them. The
swipe direction follows the device's `natural_scroll`. The release settles with
a spring that [`animation.workspace.spring`](animation.md#springs) can tune.

## Overview and special tag swipes

A swipe [bound](keybindings.md#gestures) to `toggle_overview` or
`toggle_special` follows your fingers, and the opposite direction closes it.
`overview` and `special` take the same two keys:

```scfg
gestures {
    overview {
        distance 300
        threshold 0.5
    }
}
```

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `distance` | above `0` | `300` | swipe distance that opens or closes it, in touchpad units |
| `threshold` | above `0`, below `1` | `0.5` | how far a release must be to finish |

While the overview is open, the tag swipe moves the selection.

## Touchpad edges

`edges` sizes the [edge bindings](keybindings.md#touchpad-edges).

```scfg
gestures {
    edges {
        size 8
        step 5
    }
}
```

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `size` | `2` to `30` | `8` | how far from an edge a slide can start, in mm |
| `step` | `1` to `50` | `5` | how far a finger slides to run the binding once, in mm |

Edge bindings on the right and bottom edges win over `scroll_method edge`.

## Bound gestures

`binds` sets when a swipe, pinch or scroll
[binding](keybindings.md#gestures) runs.

```scfg
gestures {
    binds {
        fire threshold
        distance 100
        scale 0.25
        scroll 40
    }
}
```

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `fire` | `threshold`, `release` | `threshold` | run the command when the gesture gets far enough, or when you lift your fingers |
| `distance` | `16` and up | `100` | how far a swipe has to go, and the step of a `repeat` swipe, in touchpad units |
| `scale` | `0.1` to below `1` | `0.25` | how much a pinch has to shrink or grow |
| `scroll` | above `0` | `40` | how far two fingers scroll to run a [scroll binding](keybindings.md#scroll) once |

## Touchscreen

`touch` sets how a [touchscreen](touch.md) tells gestures from touches.

```scfg
gestures {
    touch {
        edge 3
        start_distance 2
        finger_wait 60
    }
}
```

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `edge` | `1` to `20` | `3` | how far from a screen edge a [`screen:` swipe](keybindings.md#screen-edges) can start, in mm |
| `start_distance` | `1` to `10` | `2` | how far fingers move before a swipe starts, in mm |
| `finger_wait` | ms, `0` to `300` | `60` | how long further fingers have to land after the last one, when a binding uses more of them |

On the screen the tag swipe, the overview and the special tag cover the whole
output instead of their `distance`, and the `binds` `distance` counts pixels.
