# Upscaling

A picture can be drawn small and built up to its target. The player decides first, then the game's
`Lighting`, then the frame. The [Lighting properties](../../docs/engine/RENDERING_PRESETS.md#the-upscale-node)
and the upscalers are the engine's; this page is about the settings.

| Setting | Option | Value |
|---|---|---|
| `client.upscaler` | `--upscaler` | `Default` (the game decides), `None`, `Temporal`, `FSR1`, `FSR2`, `Neural`, `DLSS` |
| `client.render-scale` | `--render-scale` | part of each side that is drawn: `auto`, or `25%` to `100%` |
| `client.upscale-target` | `--upscale-target` | `window`, `720p`, `1080p`, `1440p`, `2160p` |
| `client.upscale-sharpness` | `--upscale-sharpness` | 0 to 1, 0.2 by default |

- Case does not matter. `0.67` means `67%` and `1440` means `1440p`.
- The nearest size the upscaler takes is used, so `Neural` always draws half.
- The other three do nothing while the upscaler is `Default`.
- A wrong word on the command line ends the client and names the ones there are. One in a settings file is
  reported and the default is used.
- An upscaler this machine cannot run gives way to the next best.

`client --upscaler FSR2 --render-scale 50% --upscale-target 1440p`

## In the game

The ESC menu has a row each for the upscaler, the size drawn and the size built up to. Enter goes to the
next one, and only what the machine and the upscaler can do is offered. The upscaler's row says why another
cannot run here. Like the menu's other rows, a choice lasts until the client closes; write it to the settings
file to keep it.

## From a server

`server.upscaler`, `server.render-scale`, `server.upscale-target` and `server.upscale-sharpness`, or the
options of the same names, write the `Lighting` of every world the server starts, before its scripts run.
What is not named stays as the world was saved. A script and each player may still choose something else, and
a replay keeps what was recorded.

## In Studio

Client Settings has the same choices for a run in Play. The preferences have them for viewports outside Play,
under General, Viewport. An upscaler that cannot run is greyed with the reason as its hint.
