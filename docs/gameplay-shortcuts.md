# Windows gameplay shortcuts

Build from source using the steps in [SETUP.md](../SETUP.md). The SDK setup script checks out the ReXGlue revision used for these changes and applies the [gameplay patch](../patches/rexglue-gameplay-shortcuts.patch).

Use the numeric keypad while the game is focused. These shortcuts were developed against the retail European game image. The timer and charge changes use addresses specific to that build.

| Key | Action |
| --- | --- |
| Numpad 5 | Toggle automatic repeated B presses. |
| Numpad 6 | Add time to the active Crash event deadline. Each press adds 10 seconds by default. |
| Numpad 7 | Toggle the Road Rage countdown freeze. The race continues while the timer is held. |
| Numpad 8 | Toggle the Preview/Burning Lap timer freeze. |
| Numpad 9 | Toggle instant Crashbreaker charging once the bar starts filling in a Crash event. |

The toggles start off on every launch. The automatic Crashbreaker charge lock keeps the bar near full when the prompt appears so B can trigger the explosion.

To change the time added by Numpad 6, set `crash_extra_seconds = 10` to the number of seconds you want in the installed game's `xerenge.conf`. Use a value greater than zero and no greater than 600.
