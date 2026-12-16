# Shaders

A `shader` block names a GLSL file. A [window rule](window-rules.md) puts it
on windows, `border_shader` in [`style`](appearance.md) on borders, `shader`
in an `open` or `close` [animation](animation.md) on windows while they open
or close, and `shader` in an [output](outputs.md) block on the whole output.
Shaders run with the Vulkan and GLES2 renderers and need a build with
`-Deffects=true`.

```scfg
shader "grey" {
    path shaders/grey.glsl
    values {
        amount 0.8
        tint "#ffeedd"
    }
}

window "mpv" {
    shader grey
}
```

```glsl
vec4 shade(vec2 uv) {
    vec4 c = leme_texture(uv);
    vec3 grey = vec3(dot(c.rgb, vec3(0.2126, 0.7152, 0.0722)));
    return vec4(mix(c.rgb, grey, amount) * tint.rgb, c.a);
}
```

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `path` | a file, relative to the config directory | required | the GLSL source, at most 64 KiB |
| `animate` | `true`, `false` | `false` | `leme_time` runs and shaded windows redraw every frame |
| `fps` | `1` to `1000` | none | with `animate`, redraws at most this many times a second, and `leme_time` moves in steps of `1/fps` |
| `values` | up to 16 lines of `NAME NUMBER` or `NAME "#RRGGBB[AA]"` | none | a `float` or `vec4` global with that name |

To give every shader one rate, set `vars { shader_fps 30 }` and write
`fps $shader_fps` in each block.

The file defines `vec4 shade(vec2 uv)` in GLSL ES 1.00 and returns a colour
that is not premultiplied. Colours are as the app drew them, before any
conversion to linear light. Leme provides:

| Name | Type | Meaning |
| --- | --- | --- |
| `leme_texture(uv)` | `vec4` | the window's or output's pixel at `uv`, not premultiplied |
| `leme_texel` | `vec2` | the size of one pixel in `uv` units |
| `leme_pos` | `vec2` | this pixel's position in the window, in physical pixels |
| `leme_size` | `vec2` | the window's size in physical pixels |
| `leme_color` | `vec4` | in a border shader, the border's active or inactive colour |
| `leme_time` | `float` | seconds since the shader loaded, `0.0` without `animate` |
| `leme_progress` | `float` | in an animation, `0.0` to `1.0` when opening and `1.0` to `0.0` when closing, past either end with a bouncy spring; otherwise `1.0` |

In a border shader, `leme_pos` and `leme_size` cover the window with its
border, and `leme_texture` does not exist. In an output shader they cover the
output, and colours are as the monitor gets them, PQ-encoded on an HDR output.
Screenshots and screen shares include the output shader. Popups, menus and
other surfaces of a shaded window get the shader too, each with its own
`leme_pos` and `leme_size`. Names starting with `leme_` or `gl_` are reserved.
`leme --config-check` compiles every shader and reports errors at their line
in the GLSL file.

`timao act '(set-config (list "shader" "grey" "amount") 0.5)'` changes a value
until the next reload.

## Limits

- The pixman renderer ignores shaders.
- `leme_time` is a 32-bit float: after a day it moves in steps of about
  8 ms. `reload_config` restarts it.
- An output with a shader is never scanned out directly, so a fullscreen game
  or video on it goes through the compositor. With `animate` and no `fps`,
  the output redraws every frame.
- On GLES2, an output shader keeps an extra RGBA8 copy of each of the output's
  buffers, so 10-bit colour drops to 8 bits.
