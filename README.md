# Power Armor Voice

An xNVSE plugin that gives Fallout: New Vegas the power armour helmet voice effect from Fallout 4.

## What it does

When an NPC wearing a power armour helmet speaks, the line goes through the same chain Fallout 4 uses
(`AudioEffectChainPowerArmorHelmet`): an overdrive, then a 1000 Hz high-pass filter. This replaces New Vegas's
own distortion effect for those lines. Other headgear that changes voices keeps the game's effect.

A helmet counts if it has the Power Armor flag and covers the head or hair. Others can be added by form ID in
the ini; the NCR Salvaged Power Helmet is there by default.

## Requirements

- Fallout: New Vegas 1.4.0.525
- [xNVSE](https://github.com/xNVSE/NVSE)
- Optional: [MCM Extender](https://www.nexusmods.com/newvegas/mods/93642), for the in-game settings menu

## Building

Needs MinGW-w64 for 32-bit Windows (`i686-w64-mingw32-g++`).

    ./build.sh

## Installing

Put `PowerArmorVoice.dll` and `PowerArmorVoice.ini` in `Data/NVSE/Plugins`, or in `NVSE/Plugins` inside a mod
folder in Mod Organizer 2. For the in-game menu, also put `PowerArmorVoice.json` in `Data/MCM`.

Settings changed in the ini or the menu apply to the next line spoken. `sExtraHelmets` needs a restart.

At startup the plugin writes `PowerArmorVoice.log` to the game folder. It checks the game's code before changing
anything, and does nothing if it does not match.

## Files

| File | Contents |
|---|---|
| `voice_dsp.h` | The effect itself |
| `plugin.cpp` | The hooks, helmet check and settings |
| `PowerArmorVoice.ini` | Settings, with Fallout 4's values as defaults |
| `MCM/PowerArmorVoice.json` | The MCM Extender menu |

## Credits

Code written by [Claude](https://claude.ai) (Anthropic). Idea and direction by darkfire14.

Worked out with the help of the [Fallout 4](https://github.com/momusdigital/f4_decomp) and
[New Vegas](https://github.com/momusdigital/fnv_decomp) decompilation projects. Contains no game files.
Not affiliated with or endorsed by Bethesda.

## Licence

Open source under the [MIT licence](LICENSE).
