# Input methods

Leme passes text between apps and an input method such as fcitx5 or ibus
through `text-input-v3` and `input-method-v2`. Start it from the config:

```scfg
exec {
    fcitx5
}
```

One input method runs at a time, and a sandboxed app cannot be one.

## Apps

Apps that speak `text-input-v3` need no setup. GTK 3 and 4 do when
`GTK_IM_MODULE` is unset, so leave it unset. fcitx5's page on
[Wayland](https://fcitx-im.org/wiki/Using_Fcitx_5_on_Wayland) lists what other
apps need, and gives these variables:

```scfg
env {
    XMODIFIERS @im=fcitx
    QT_IM_MODULE fcitx
    QT_IM_MODULES "wayland;fcitx"
    SDL_IM_MODULE fcitx
}
```

Chromium needs `--enable-wayland-ime --wayland-text-input-version=3`. Electron
apps only speak `text-input-v1`, which Leme does not have, so they reach the
input method through XWayland.
