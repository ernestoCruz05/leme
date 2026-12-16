# Outputs

Every connected output is enabled unless its block says otherwise. An
`output "NAME"` block sets the mode, scale and placement of one connector.
Without one, an output uses its preferred mode at scale 1, placed left to
right.

```scfg
output "DP-1" {
    mode 1920x1080
    refresh 165.0
    scale 1.0
    transform normal
    position 0 0
}

output "HDMI-A-1" {
    mode 2560x1440
    right_of "DP-1"
}
```

| Key | Values | Effect |
| --- | --- | --- |
| `mode` | `WIDTHxHEIGHT` | resolution |
| `refresh` | Hz, needs `mode` | the advertised rate within 1 Hz of it |
| `scale` | `0.5` to `4.0` | output scale |
| `transform` | `normal`, `90`, `180`, `270` | rotation |
| `position` | `X Y` | position in the layout |
| `left_of`, `right_of`, `top_of`, `bottom_of` | a connector name | position next to another output |
| `enabled` | `true`, `false` | `false` turns the output off and moves its windows to another one |
| `adaptive_sync` | `true`, `false`, `fullscreen` | adaptive sync (VRR), off by default and ignored where unsupported; `fullscreen` turns it on only while a window is fullscreen |
| `hdr` | `true`, `false` | [HDR](#hdr) on a monitor that advertises it, off by default |
| `sdr_brightness` | `80` to `1000` cd/m² | white of SDR windows while HDR is on, `203` by default |
| `shader` | a [shader](shaders.md) name or `none` | draws the output through that shader |

`wlr-randr` lists connector names and modes. A block takes one relation, and
`position` wins over it. Outputs that cannot be placed go to the right.
Overlapping outputs are rejected.

The [output commands](../reference/commands.md#outputs) turn outputs off and
on from a binding, such as the
[lid switch](keybindings.md#lid-and-tablet-switches). The last output that is
on cannot be disabled.

The layout is shifted so no output sits at a negative coordinate, because X11
windows cannot be reached there. Output-management tools such as `wlr-randr`
or `kanshi` can change outputs until the next `reload_config`, and they are not
shifted.

## Automatic rotation

`auto_rotate true` turns an output with the accelerometer of a tablet or
convertible. `transform` is the orientation until the sensor is read.

```scfg
output "DSI-1" {
    transform 270
    auto_rotate true
}
```

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `auto_rotate` | `true`, `false` | `false` | follow the accelerometer |
| `rotate_delay` | `0` to `5000` ms | `500` | how long a new orientation has to hold before the screen turns |
| `rotate_allow` | one to four of `normal`, `90`, `180`, `270` | all four | the orientations it may pick |
| `rotate_mount` | `normal`, `90`, `180`, `270`, `flipped`, `flipped-90`, `flipped-180`, `flipped-270` | `normal` | how the sensor sits in the device, for a screen that turns the wrong way |

[`rotation_lock`](../reference/commands.md#outputs) stops the screen from
turning, and so does changing the transform by hand. A turn applies the output
configuration again, so changes made by output-management tools are lost.

Without setup Leme reads the sensor twice a second. The udev rule in
`session/` lets the `input` group wait for it to move instead:

```sh
sudo install -m644 session/70-leme-accelerometer.rules /etc/udev/rules.d/
sudo udevadm control --reload
sudo udevadm trigger -s iio
```

Restart Leme afterwards.

## HDR

`hdr true` drives a monitor that advertises HDR in BT.2020 and PQ. SDR windows
show their white at `sdr_brightness`, and HDR apps such as `mpv` send real HDR.

```scfg
output "DP-2" {
    hdr true
    sdr_brightness 250
}
```

HDR needs the Vulkan renderer, which Leme starts by itself when
[`renderer`](appearance.md#renderer) is `auto` and `WLR_RENDERER` is unset.
Night light tools such as `wlsunset` are refused on HDR outputs.
`sdr_brightness` needs a build with [`-Deffects=true`](appearance.md#effects).

## Zoom

`zoom` magnifies an output and leaves its bars at their size. The view stays
centered on the pointer, and focusing a window from the keyboard moves the
pointer to it.

```scfg
binds "common" {
    SUPER+scroll:up    zoom +0.25
    SUPER+scroll:down  zoom -0.25
    SUPER+0            zoom 1
    pinch:4            gesture_zoom
}
```

`gesture_zoom` follows your fingers: spread them to zoom, move them to pan, and
pinch in past `1` to open the [tag overview](tags.md#overview).

The factor goes from `1` to `20`. It needs a build with
[`-Deffects=true`](appearance.md#effects), and
[`animation { zoom { } }`](animation.md) makes the steps glide.

## Behavior across outputs

An `output` block without a name sets how focus and windows move between
outputs:

```scfg
output {
    cross_output_focus true
    cross_output_move false
    cross_output_drag true
    warp_cursor true
    secondary_gpu on_demand
}
```

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `cross_output_focus` | `true`, `false` | `true` | `focus DIR` continues onto the next output |
| `cross_output_move` | `true`, `false` | `false` | `move DIR` continues onto the next output |
| `cross_output_drag` | `true`, `false` | `true` | dragging carries a window to another output |
| `warp_cursor` | `true`, `false` | `true` | the pointer follows commands that change the focused output |
| `secondary_gpu` | `on_demand`, `always` | `on_demand` | when GPUs other than the boot GPU are opened |

With `on_demand`, a second GPU, such as the discrete GPU of a laptop, is only
opened while a monitor is connected to it and closed 5 seconds after the last
one is unplugged, so it can power down. `always` opens every GPU at startup.
`WLR_DRM_DEVICES` overrides both.

## Activation

The `publication` block decides what happens when an app asks for a window on
another tag or output to be focused, such as a browser opening a link:

```scfg
publication {
    activation follow
}
```

| `activation` | Effect |
| --- | --- |
| `follow` (default) | switches to that tag and output and focuses the window |
| `urgent` | marks the window urgent and leaves focus alone |
| `ignore` | drops the request |

A window on the focused tag is always focused. `follow` moves the pointer even
with `warp_cursor false`.
