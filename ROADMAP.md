# Leme roadmap

Last updated: 2026-12-20

Leme is early alpha. This page lists what works and what is planned. Setup and
configuration are in the [documentation](docs/README.md), and missing features
in [limitations](docs/reference/limitations.md).

## Available now

- Windows: native Wayland and XWayland windows, per-output adaptive tags,
  dwindle, master-stack, grid and centered master layouts, an experimental
  [desktop layout](docs/configuration/desktop.md), floating and fullscreen
  windows, sticky windows, scratchpads, window rules and a
  [tag overview](docs/configuration/tags.md#overview).
- Pointer: tiled drags with drop previews, split resizing, and drags across
  outputs.
- Look: gaps, borders, opacity and optional
  [animations](docs/configuration/animation.md). Builds with `-Deffects=true`
  add rounded corners, blur, [zoom](docs/configuration/outputs.md#zoom) and
  GLSL [shaders](docs/configuration/shaders.md) on windows, borders and outputs.
- Outputs: persistent placement, hotplug, windows that return to their monitor,
  power control, outputs turned off from the config or a binding, adaptive
  sync, [HDR](docs/configuration/outputs.md#hdr), night light, automatic
  rotation from the accelerometer and temporary changes from output managers. See
  [multi-monitor](docs/guides/multi-monitor.md).
- Input: keyboard layouts, binding modes, touchpad and mouse options, touchpad
  swipes between tags, [gesture bindings](docs/configuration/keybindings.md#gestures),
  [mouse button bindings](docs/configuration/keybindings.md#mouse-buttons),
  touchpad edges, lid and tablet switch bindings, pinch and hold gestures in
  apps, [touchscreens](docs/configuration/touch.md) with the same gestures
  and screen edge swipes, relative pointer, pointer constraints, shortcut
  inhibition, virtual keyboards and pointers, and
  [input methods](docs/guides/input-methods.md).
- Desktop integration: layer shell, session lock, idle notification and
  inhibition, clipboard, drag and drop, screen and window capture,
  [screen sharing](docs/guides/screen-sharing.md) through a portal, XDG
  activation, `xdg-foreign`, server-side decorations, foreign toplevel
  lists, [shell decorations](docs/guides/shell-decorations.md), and
  `security-context-v1` for sandboxed apps.
- Session: `leme-session` sets up the environment, D-Bus and the session log,
  and `leme-session.target` starts and stops systemd user services with Leme.
  See [startup](docs/configuration/startup-and-environment.md).
- Configuration and control: reloadable scfg with diagnostics and
  `leme --config-check` ([config errors](docs/configuration/config-errors.md)),
  and [`timao`](docs/reference/timao.md) for commands, queries and watches.

## Next

- A live miniature of a window in a corner of the screen.
- Animations for bars, launchers and notifications.
- Moving and swapping tags between monitors.
- An overview of all windows.

## Planned

- Styluses, drawing tablets and pads.
- Terminal swallowing.
- Supervision recipes for services started without systemd or from `exec`.

## Not planned for now

- ICC profiles.
- DRM leasing.
- Session restore across restarts.
