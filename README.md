# mhfu-hpbar-plugin

MHFU (ULUS10391) HP bar as a **PPSSPP PRX plugin** — no debugger socket,
no external overlay process. The plugin runs inside the emulated PSP,
reads the monster pointer array at `0x09C12240` directly from emulated
RAM (same offsets as the CWCheat HP Display code), and draws HP bars in
the VBlank handler (boss on top, then up to 6 small monsters).

Colors: red > 50% HP, orange > 25%, green ≤ 25% (boss flashes green at
capture range). Boss = known large-monster name (Bulldrome, Congalala,
Blangonga, Velocidrome, Giadrome, Khezu); unmapped species fall back to
max HP ≥ 400.

## Install

Copy `mhfu-hpbar.prx` to `~/.config/ppsspp/PSP/PLUGINS/` with plugins
enabled in PPSSPP settings, then (re)start emulation.

## Build

Needs a PSP toolchain (`pspdev`):

```
make        # produces mhfu-hpbar.prx
```

## Limitations (v1)

- Bars only, no text labels yet.
- VBlank-handler drawing technique; if bars flicker in your PPSSPP
  version, that's the first thing to revisit (hook the game's display
  list instead).
