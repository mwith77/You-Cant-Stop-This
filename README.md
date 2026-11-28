# You Can't Stop This

Lets the gameplay modifiers and the HUD be used on Grounded difficulty, in The
Last of Us Part I and The Last of Us Part II. On Grounded the games lock the
gameplay modifiers, switch them off and hide parts of the HUD; the mod lifts
these locks while the game runs, each with its own setting.

- Gameplay modifiers: on Grounded they are unlocked and bought in Extras as on
  the other difficulties, and can be switched on. They stay disabled in a
  Permadeath game, as the game has it. With the Infinite Listen Mode Range
  modifier on, Listen Mode can be used on Grounded too.
- HUD: the parts the game hides on Grounded can be shown: Health and Weapon
  (the health bar, and the weapon and ammo display), Status Effects, and the
  Grab/Strike Prompts. A part switched on is shown as the game's own HUD
  options and the HUD toggle key set it, and its rows in the game's HUD
  options are unlocked on Grounded, each showing its own value.

In The Last of Us Part II, No Return's daily runs are left as the game has
them: there the modifiers stay disabled and the HUD stays hidden on Grounded.

Version 1.0.0, for The Last of Us Part I 1.1.5.0 (`tlou-i.exe`) and The Last
of Us Part II 1.6.10721.105 (`tlou-ii.exe`), both from Steam, with the version
numbers each game's Options menu shows. In any other version of the games,
each change is made only where the mod finds the game's code as it expects;
a part it does not find is left as the game has it, and its log says so.

It loads through
[Endure and Survive: Universal Mod Loader](https://github.com/mwith77/Endure-and-Survive)
(called TLOU Plugin Loader up to version 1.1.0), version 2.0.0 or later, and
does nothing without it. Its settings page is drawn by
[Mod Menu Framework](https://github.com/mwith77/Mod-Menu-Framework), version
1.3.0 or later; without the framework the same settings are edited in the ini
directly.

The release ZIPs, one for each game, are on this repository's Releases page and
on Nexus Mods:
[The Last of Us Part I](https://www.nexusmods.com/thelastofuspart1/mods/289),
[The Last of Us Part II](https://www.nexusmods.com/thelastofuspart2/mods/976).
The loader is on Nexus Mods for
[The Last of Us Part I](https://www.nexusmods.com/thelastofuspart1/mods/226)
and [The Last of Us Part II](https://www.nexusmods.com/thelastofuspart2/mods/868),
and the framework for
[The Last of Us Part I](https://www.nexusmods.com/thelastofuspart1/mods/227)
and [The Last of Us Part II](https://www.nexusmods.com/thelastofuspart2/mods/869).

## Files

| File | Contents |
| --- | --- |
| `you_cant_stop_this.cpp` | The mod: the gameplay modifiers, Listen Mode and the HUD parts on Grounded, and the HUD rows of the game's options. |
| `you_cant_stop_this.rc` | The version resource, and `you_cant_stop_this.ini` built into the DLL as its default settings. |
| `you_cant_stop_this.ini` | The settings, with their defaults, the same in both games. |
| `tlou_plugin_sdk.h` | The loader header the mod includes (Endure and Survive 2.0.0's). |
| `build_cant_stop.bat` | Builds the DLL. |
| `LICENSE` | The MIT License. |
| `The Last of Us - Part 1\Mods\Mod Menu Framework\Mod Menus\you_cant_stop_this.menupage`, `The Last of Us - Part 2\Mods\Mod Menu Framework\Mod Menus\you_cant_stop_this.menupage` | The settings page, one for each game. |

The folders `The Last of Us - Part 1` and `The Last of Us - Part 2` are laid
out as their files go into each game's folder.

## Building

From the x64 Native Tools Command Prompt for Visual Studio, which provides
`cl` and `rc`, run `build_cant_stop.bat` in this folder. It builds
`you_cant_stop_this.dll` and its map, `you_cant_stop_this.map`. One DLL serves
both games.

## Installing

Laid out as it goes into the game folder, under a folder of its own in `Mods`:

    Mods\You Can't Stop This\               you_cant_stop_this.dll
    Mods\Mod Menu Framework\Mod Menus\      you_cant_stop_this.menupage (that game's page)

Each game's release ZIP holds these files under `Mods`, and is extracted into
that game's folder, the one holding `tlou-i.exe` or `tlou-ii.exe`. It needs
Endure and Survive: Universal Mod Loader 2.0.0 or later in the same game, which
loads it, and Mod Menu Framework 1.3.0 or later for its settings page.

The ZIPs carry no ini. Each time the game starts, the mod writes
`you_cant_stop_this.ini` beside its DLL where it is missing or empty, and adds
any setting it lacks, keeping every value already set, so updating never
resets it.

Uninstalling is deleting `Mods\You Can't Stop This` and
`Mods\Mod Menu Framework\Mod Menus\you_cant_stop_this.menupage`. No file of the
game's own is changed: the mod changes the game's code in memory only, while
the game runs, and adds nothing of its own to saves or the game's profile.
Without the mod, Grounded locks the gameplay modifiers and hides the HUD parts
again, as the game has it.

## Settings

The page, YOU CAN'T STOP THIS, has five settings:

| Setting | In the ini | Default | What it does |
| --- | --- | --- | --- |
| Gameplay Modifiers on Grounded | `groundedModifiers` | ON (`1`) | Lets the gameplay modifiers be used on Grounded. They are unlocked and bought in Extras as usual, and stay disabled in a Permadeath game and, in Part II, in No Return's daily runs. With Infinite Listen Mode Range on, Listen Mode can also be used on Grounded. |
| HUD on Grounded | `groundedHud` | ON (`1`) | Shows the HUD parts the game hides on Grounded, as the three rows below choose. Off, the HUD on Grounded is as the game has it. In Part II's No Return daily runs the HUD stays hidden on Grounded. |
| Health and Weapon | `groundedHealthAndWeapon` | ON (`1`) | Lifts Grounded's lock from the Health and Weapon HUD: the health bar, and the weapon and ammo display. |
| Status Effects | `groundedStatusEffects` | ON (`1`) | Lifts Grounded's lock from the status effects HUD. |
| Grab/Strike Prompts | `groundedGrapplePrompts` | ON (`1`) | Lifts Grounded's lock from the Grab/Strike prompts. |

Health and Weapon, Status Effects and Grab/Strike Prompts can be changed only
while HUD on Grounded is ON. The settings are kept in `you_cant_stop_this.ini`,
and a change, from the page or in the ini, takes effect while the game runs. A
setting the ini lacks counts as ON.

## Logs

The mod keeps one log, `Mods\You Can't Stop This\you_cant_stop_this.log`,
newest line first, at most 1 MB, and writes only failures and errors.
