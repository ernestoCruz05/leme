# Tags

The `tags` block sets how many tags each output has and the default layout of
each one. Every output has its own set of tags.

```scfg
tags {
    initial 3
    maximum 9
    layout dwindle
    drop_mode simple

    tag 2 {
        layout master_stack
        drop_mode edges
        mfact 0.6
        nmaster 1
    }

    tag 4-6 {
        gap 4
        split_ratio 0.5
    }
}
```

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `initial` | `1` to `maximum` | `3` | tags that always exist |
| `maximum` | `1` to `64` | `9` | highest tag id |
| `layout` | `dwindle`, `master_stack`, `grid`, `centered_master`, `desktop` | `dwindle` | layout of every tag |
| `layout_cycle` | layout names | `dwindle master_stack desktop` | layouts `switch_layout` goes through, in order |
| `drop_mode` | `simple`, `edges` | `simple` | where a dragged tiled window lands: the half of the target facing its longer side, or the nearest edge |

Tags above `initial` are created when a window goes there and removed when the
last one leaves.

A `tag` block needs `maximum` set above it, even at the default, since tag ids
are checked against it as the file is read. A reload that lowers `maximum`
below a tag in use is rejected.

## Per-tag settings

`tag SPEC` overrides settings for one id, a range or a comma list, such as
`2`, `4-6` or `2,4-6`. No spaces inside the spec, and each id can only be in
one block.

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `layout` | `dwindle`, `master_stack`, `grid`, `centered_master`, `desktop` | `tags.layout` | layout of the tag |
| `drop_mode` | `simple`, `edges` | `tags.drop_mode` | where a window dragged onto this tag's windows lands |
| `mfact` | `0.10` to `0.90` | `0.5` | master area share, master-stack and centered master |
| `nmaster` | `1` to `16` | `1` | windows in the master area, master-stack and centered master |
| `gap` | `0` to `65535` | `style.gap` | gap between tiled windows |
| `split_ratio` | `0.10` to `0.90` | `0.5` | share a tile keeps when a new window splits it, dwindle |

Outer and smart gaps come from [appearance](appearance.md#gaps). A reload only
resets a tag's runtime layout and resize changes when its settings in the file
changed.

## Special tags

A special tag sits outside the numbered ones. `toggle_special` slides it down
over the tag you are on and slides it away again. There is one without a name,
and `tag special:NAME` declares up to 7 more.

```scfg
tags {
    tag special {
        inset 40
        dim 0.4
    }
    tag special:music
}

binds "common" {
    SUPER+x        toggle_special
    SUPER+SHIFT+x  move_view_to_tag special
    SUPER+s        toggle_special music
}
```

They take the [per-tag settings](#per-tag-settings) and two of their own:

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `inset` | `0` to `500` | `40` | margin between the usable area and the special tag, in px |
| `dim` | `0` to `1` | `0.4` | how dark the tag underneath gets |

A special tag holds one set of windows for all outputs, so showing it on
another output moves its windows there. It cannot use the `desktop` layout,
and it is not in the overview or the tag swipe.

## Overview

`toggle_overview` shows the focused output's tags as thumbnails, to pick one or
reorder them. A moved tag takes the number of the slot it lands in, and the
tags in between shift by one.

`grid` shows every tag at the same size. `strip` shows the selected tag large
with the others in a row, and its windows can be picked or dragged onto
another tag. `toggle_overview strip` opens that layout whatever the setting.

```scfg
tags {
    overview {
        layout grid
        strip bottom
    }
}
```

| Key | Values | Default | Effect |
| --- | --- | --- | --- |
| `layout` | `grid`, `strip` | `grid` | layout a plain `toggle_overview` opens |
| `strip` | `bottom`, `top` | `bottom` | where the row of tags sits in the `strip` layout |

| Key | `grid` | `strip` |
| --- | --- | --- |
| left, right | select a tag | select a tag, which becomes the large one |
| up, down | select a tag | step through the windows of the large tag |
| `Return` | go to the selected tag | go to the selected tag, or to the highlighted window |
| `Space` | lift the selected tag, move it with the arrows, drop it with `Space` or `Return` | the same |
| `Escape` | put a lifted tag back, or close | the same |

A click goes to a tag or window and a drag moves it. The keys are the default
bindings of the [`overview` mode](keybindings.md#modes).
