# Mini window

The mini is a small live picture of one window, shown in a corner while that
window is out of sight. Click it to go to the window, or drag it to another
corner or output.

```scfg
mini {
    size 480
    corner bottom_right
}

binds "common" {
    SUPER+i toggle_mini
}
```

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `size` | `64` to `4096` | `480` | longest side of the picture, in logical pixels |
| `corner` | `top_left`, `top_right`, `bottom_left`, `bottom_right` | `bottom_right` | where it starts |
| `margin` | `0` to `1000` | `16` | distance from the edges of the output |
| `fps` | `1` to `1000` | `30` | how often the window may draw while only its mini shows |
