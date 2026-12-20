# Limitations

- No stylus or drawing tablet input. What a touchscreen does not do is under
  [touch limits](../configuration/touch.md#limits).
- [Input methods](../guides/input-methods.md) reach apps through
  `text-input-v3` only. `text-input-v1` is not implemented.
- Touchpad edge bindings need a touchpad that reports its size, and do not work
  when Leme runs inside another compositor.
- No ICC profiles or DRM leasing.
- Screenshots and screen shares of an [HDR](../configuration/outputs.md#hdr)
  output look washed out.
- No terminal swallowing.
- [Zoom](../configuration/outputs.md#zoom) needs a build with
  `-Deffects=true`. The pointer keeps its size. Screenshots and screen shares
  taken while zoomed include the pointer.
- [Shaders](../configuration/shaders.md) need a build with `-Deffects=true`
  and do nothing on the pixman renderer. A window shader sees one surface at a
  time.
- After a GPU reset, a window stays blank until it draws again. Monitors on a
  second GPU do not recover.
- Multi-monitor support still needs testing on more hardware.
- A disabled output stays off when the last other monitor is unplugged.
- [Automatic rotation](../configuration/outputs.md#automatic-rotation) uses one
  accelerometer, found at startup, and turns the screen without an animation.
  It does not lock by itself when a keyboard is attached.
- Portal window sharing needs `xdg-desktop-portal-luminous`;
  `xdg-desktop-portal-wlr` shares whole outputs unless given a custom chooser.
- Titlebars, maximize and minimize only exist in the experimental
  [desktop layout](../configuration/desktop.md).

## Desktop layout

- The file grid does not scroll, does not accept drops from other apps, and
  only drags copies into apps. Every output shows the same arrangement.
- File operations, folder scans and icon loading run inside the compositor, so
  a slow filesystem pauses it. There is no undo, and no permanent delete when
  Trash is unavailable.
- Name prompts take up to 1024 bytes, with no clipboard, compose, input method,
  mouse selection or key repeat.
- Containers cannot nest or merge. Client-drawn titlebars stay inside a
  container, and pointer split resizing only works in dwindle containers.
- Containers keep square corners with `corner_radius`. Menu, prompt and strip
  sizes are fixed.
- `timao` exposes a container only as a text id on its members.
