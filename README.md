# ReaMCULive

## REAPER Programmable ReaScript API control surface extension

* Works with any MIDI and MCU compatible controller. REAPER 6.76 or later required.
* Built-in extras for MCU usage (WIP).
* ReaScript API to interact with device(s).
  * Get and send MIDI messages to devices via API.
    * See the [example script](scripts/example.lua), which reads buttons, encoders and faders.
  * Build/customize your own perfect control surface implementation.
  * Default built-in behavior can be disabled (recommended for scripting).
* OOTB modified MCU implementation to better suite live needs (WIP).
  * Supports multiple MCU units and extenders.
  * Mostly fixed assignments for solid and safe workflow.
  * Works nicely in studio production too.
  * Works nicely in tandem with ReaSolotus.
    * To get discrete solo/monitoring bus.
  * 'Console split' modes for sends and effects
    * With multiple MCUs, the last one changes its mode and the others stay on the tracks.
  * With multiple MCUs, only the rightmost [master fader](#master-fader) controls the master volume.
  * Rec arm buttons as fixed bank/page/layer shortcuts.
  * Assignable buttons via ReaScript API.
  * Sends as 'Sends on faders' to selected target track.
    * Mute enables/disables send to selected target track.
    * V-Pots as send pans.
  * Any effect on a track, without setup, in [plug-in mode](#plug-in-mode), which follows the effect that you click in REAPER.
  * One layout for the bands of ReaEQ, FabFilter Pro-Q 4 and ReEQ2, with an [EQ button](#eqs).
  * Show/hide tracks from REAPER Mixer Control Panel (MCP).
  * If track with name containing words 'mcu' and 'live' is found, Master fader gets attached to it. The project remembers the track, also when it is renamed.

[More information](https://forum.cockos.com/showthread.php?t=277948)

See also the [system requirements](https://github.com/ak5k/reaper-common/blob/main/docs/system-requirements.md).

## Built-in functions

| Control | Function |
| --- | --- |
| Rec arm 1 to 8 | Go to page 1 to 8; the pages continue on the next unit |
| Solo | Toggle solo; double press solos only this track |
| Mute | Toggle mute. In sends mode, turn the send to the selected track on or off; without a send, create one that is on |
| Select | Select only this track; double press clears the selection |
| Track | Faders control the tracks |
| Send, Rewind | Faders control the sends to the selected track; press again for the tracks |
| Plug-in, Forward | Faders and V-Pots control an effect; press again for the tracks |
| Bank and Channel left, right | Move by all the faders |
| Marker, Nudge | Bank left, right |
| Flip, Stop | Swap faders and V-Pots, also for sends |
| EQ, Record | Faders and V-Pots control the first [EQ](#eqs) of the track, or insert one; press again for the tracks |

Rewind, Forward, Stop and Record have these functions because small units often lack the other ones. The Rewind light shows that sends are on, the Forward light shows plug-in mode, the Stop light shows flip, and the Record light shows that the effect is an EQ. No light shows whether REAPER plays or records.

Pushing a V-Pot does nothing, except in plug-in mode. All other buttons, such as Play, are passed to REAPER's action list as MIDI, where you can assign them. When a script turns that off with `MCULive_SetButtonPassthrough`, the arrow buttons scroll.

To assign an action to a button with a function, such as Stop, a script can pass it to the action list with `MCULive_SetButtonPassthrough`, or give it a command with `MCULive_Map`.

### Master fader

The master fader controls the master volume, or the pan while flip is on. If there is a track with 'mcu' and 'live' in its name, it controls that track instead.

With several units, only the rightmost master fader does this, in every mode. The master faders of the other units do nothing: they are down, and moving them changes nothing in REAPER. A script can still read and move them.

```text
one unit       [master volume]
two units      [nothing] [master volume]
three units    [nothing] [nothing] [master volume]
```

* The rightmost unit is the one with the highest surface offset in its settings. When two have the same, it is the one that is later in REAPER's list.
* Extenders have no master fader, so they don't count.
* A unit whose default functions a script has turned off doesn't count either. Add a MIDI keyboard as "MCU Live Extender", so that it never takes the master volume from a unit.

In plug-in mode, one master fader can control the [last-touched parameter](#last-touched-parameter) instead.

### Plug-in mode

The unit controls one effect. It starts with the first one on the selected track, or with the one that is [open in REAPER](#following-the-focused-effect), and shows the effect that you click there. Select the master track in REAPER, or click one of its effects.

| Control | Function in plug-in mode |
| --- | --- |
| Faders and V-Pots 1 to 8 | The same eight parameters, unless you have [mapped](#mapping-parameters) others; V-Pots move them in small steps |
| Master fader | [Master volume](#master-fader), or the [last-touched parameter](#last-touched-parameter) |
| Select, or push a V-Pot | Choose one of the first eight effects; the light shows the current one |
| Mute | Turn the effect on or off; the light shows that it is off |
| Rec arm 1 to 8 | Go to parameter page 1 to 8 |
| Bank left, right, or Marker, Nudge | Previous or next parameter page, also after page 8 |
| Channel left, right | Previous or next track |
| Solo, Flip | Nothing |

* A unit without Channel buttons changes the track by going back to the tracks and using Select.
* Strips without a parameter are blank, and their faders are down. So are all strips when the effect is offline, or when no effect is there.
* When the parameter names are too long for the display, words that all names on a page start with, such as "Band 1", are left out.
* In touch mode, REAPER writes automation while a fader is touched. A V-Pot, and a fader without a touch sensor, count as touched for three seconds after a move.
* "Open effect window in plug-in mode" in the settings of the control surface opens the window of the current effect. It closes when you choose another effect or track, or leave plug-in mode. Windows that you have opened yourself stay open.

#### Following the focused effect

Click or open the window of an effect in REAPER, or choose an effect in an FX chain window, and the unit controls that effect. The last thing that you do counts:

* The effect can be on a track that is not selected. The selection stays as it is, and Channel and the EQ button go on from the track of the effect. Selecting another track shows an effect of that track.
* A new track starts with the effect that has the focus, or had it last while its window is still open. Otherwise it starts with the effect that its FX chain window shows, or with the first one.
* After Select or another track, go to another window and click the effect again to get it back. Closing a window changes nothing.
* While a fader is touched, the unit waits until you release it.
* An open FX chain window shows the effect that you choose with Select or the EQ button, unless the effect has a floating window. This needs REAPER 7.06 or later. A closed window stays closed.
* When REAPER is set to open the FX chain window of a new track and that window has the focus, the unit shows the effect in it, also after the EQ button.
* Clicking an effect never turns plug-in mode on. Effects on items, input effects and effects in containers are ignored.

Turn off "Follow focused effect" in the settings of the control surface to stop both the unit and the FX chain window from following.

#### Last-touched parameter

Turn on "Master fader controls last-touched parameter in plug-in mode" in the settings of the control surface, and click a knob of the shown effect in REAPER to put its parameter on the master fader. The setting is off by default, and needs REAPER 7 or later.

With several units, only the unit left of the rightmost one can do this. It does so while any unit is in plug-in mode, also when it shows tracks itself. The setting has no effect on the other units.

```text
one unit       [last-touched, or master volume]
two units      [last-touched, or nothing] [master volume]
three units    [nothing] [last-touched, or nothing] [master volume]
```

* **With one unit, the master volume is not at hand while the fader is on a parameter.** Leave plug-in mode to get it back.
* The fader keeps the last parameter that you touched in the shown effect. Touches in other effects, the bypass, and what you do on the units don't change it.
* When another effect is shown, or the effect is offline or removed, the fader goes back to the master volume, or down with several units. Going back to the effect brings the parameter back, unless you have touched another shown effect since.
* While the fader is touched, it keeps what it controls. When its effect goes away then, it does nothing until you release it. After the release, let the motor bring the fader to its new value and touch it again. This keeps the volume from jumping. A fader without a touch sensor counts as touched for three seconds after its last move.
* Flip has no effect on the parameter.
* The fader can move to another parameter by itself when the shown effect reports its own changes to REAPER, such as a meter that writes automation.
* Loading a preset counts as touching the parameter that was touched last in that effect.
* After a unit has moved a parameter, touching the same one in REAPER is not noticed until you touch another one.

#### Mapping parameters

Without setup, V-Pot and fader N control parameter N, in the plug-in's own order. Use the [mapping window](#mapping-window) to put any parameter on another V-Pot or fader. A mapping is for every instance of the plug-in, in all projects and on all units, and REAPER keeps it after a restart.

A script of your own can do the same. This puts the ratio of ReaComp on fader 1 of page 1 and on V-Pot 1 of page 2:

```lua
local _, ident = reaper.TrackFX_GetNamedConfigParm(track, fx, "fx_ident")
reaper.MCULive_SetFXMapping(ident, 0, 0, 1) -- fader number 0: parameter 1
reaper.MCULive_SetFXMapping(ident, 1, 8, 1) -- V-Pot number 8: parameter 1
```

* `MCULive_SetFXMapping(fxIdent, control, number, parameter)` maps a parameter. It returns false when `fxIdent` is empty, when another argument is out of range, and for an EQ with its own layout.
* `MCULive_GetFXMapping(fxIdent, control, number)` returns the mapped parameter, -1 when nothing is mapped or an argument is invalid, or -2 for an EQ with its own layout.
* `fxIdent` is the plug-in's whole `fx_ident`. The VST2 and VST3 versions of a plug-in therefore have separate mappings, and moving a plug-in to another folder loses its mapping. REAPER doesn't tell the `fx_ident` of an effect that is offline.
* `control` is 0 for a fader and 1 for a V-Pot. `number` is 0 to 63 and goes on over the pages of eight, so 8 is the first strip of page 2.
* `parameter` is REAPER's parameter number, which counts from 0. -1 clears the mapping and brings the default back.
* A control without a mapping keeps its default parameter, so a parameter can be on more than one control.
* Rec arm, Bank, Marker and Nudge go up to the page of the highest mapped number, also when the plug-in has fewer parameters. Controls there without a mapping are blank. When you clear the mapping that the shown page was there for, the unit goes to the last page that is left.
* When the plug-in doesn't have a mapped parameter, such as after an update, its V-Pot is blank and its fader does nothing. The mapping is kept.
* The [EQs](#eqs) keep their own layout and can't be mapped.
* When the fader and the V-Pot of a strip have different parameters, the display and the monitor show only the V-Pot's name.

### EQs

ReaEQ, FabFilter Pro-Q 4 and ReEQ2 (JSFX by Justin Johnson) have their own layout in plug-in mode, however you get there. The V-Pots control one band, and the faders are the gains of the bands.

| Control | Function with an EQ |
| --- | --- |
| V-Pots 1 to 8 | Frequency, gain, Q, type, slope, dynamic range, dynamic threshold, and the band on or off |
| Faders 1 to 8 | Gain of bands 1 to 8, from -12 to 12 dB; moving a fader chooses its band |
| Rec arm 1 to 8 | Choose band 1 to 8; the light shows the band |
| Bank left, right, or Marker, Nudge | Previous or next band |

All other controls work as in plug-in mode.

* The EQ button shows the first of these EQs on the track, and changes nothing in it. When there is none, it inserts one after the other effects. You can undo that in one step.
* Choose the EQ to insert with "Default EQ" in the settings of the control surface. With several units, the setting of the last one counts. When the EQ is not installed, the display says so.
* An inserted EQ has eight bands that don't change the sound: a low cut that is off, a low shelf, four bells, a high shelf and a high cut that is off.
* After you have used the EQ button, changing the track shows its first EQ. When the track has none, the strips are blank, and Select and Mute do nothing, until you press the EQ button. After choosing another effect, or without the EQ button, changing the track works as in plug-in mode.
* A V-Pot is blank when the EQ or the type of the band doesn't have its parameter. ReaEQ has no slope and no dynamics, and a bandwidth in octaves instead of a Q. Dynamics are only for types with a gain. The slope of ReEQ2 is only for cuts.
* An unused band shows "Unused". Turn V-Pot 8 to the right to add it, as a bell at 0 dB. In ReaEQ the first unused band is the last one that you can choose.
* The fader of a cut or an unused band does nothing, and stays at 0 dB. From band 9 on, the faders are bands 9 to 16, and so on.
* A gain outside the range of the fader stays until you move the fader.
* Turning the dynamic range also turns on the dynamics of the band.

### Display

The first row shows the track names, and the second row shows the values on the V-Pots: a pan such as `50L`, `C` or `50R`, or a volume in dB. In plug-in mode the rows show the names and values of the parameters, and the last strip of an EQ shows which band is chosen. Units without a display can use the [monitor window](#monitor-window).

### Motor delay

Motorized faders don't follow every change in REAPER, such as during automation, since they would make noise all the time. A fader moves once its value has stayed the same for 400 ms. What you do on the unit, such as changing the page, moves the faders at once. Set the time with "Motor delay" in the settings of the control surface; 0 turns it off.

### Faders without motors

Turn off "Motorized faders" in the settings of the control surface when the unit has no motors, or when its faders should stay still. Nothing in REAPER moves the faders then, also when it closes, and a script still can. Turning the setting off resets the unit once more, which can move the faders.

A fader that is away from its value, such as after changing the page, does nothing until it reaches or passes the value. This keeps the volume from jumping. The first move after a start does nothing either, unless it is at the value, since the unit has not told where the fader was.

The [monitor window](#monitor-window) shows a mark next to the value of the fader:

| Mark | Meaning |
| --- | --- |
| `^` | Move the fader up to reach the value |
| `v` | Move the fader down to reach the value |
| `?` | Move the fader, as its position is not known yet |
| None | The fader controls the value |

### Behringer X-Touch Compact

In MC mode, push the small encoders on the right for Track, Send and Plug-in, and turn the lowest two for Bank and Channel. Flip is below the master fader. The buttons in each channel are, from the top, Solo, Mute, Select and page.

## Scripts

| Script | Function |
| --- | --- |
| [example.lua](scripts/example.lua) | Shows what a device sends |
| [fx_midi_keyboard.lua](scripts/fx_midi_keyboard.lua) | Knobs and pads of a MIDI keyboard control effects |
| [mculive_fx_mapping.lua](scripts/mculive_fx_mapping.lua) | Puts parameters of the focused effect on V-Pots and faders, in a small window |
| [mculive_monitor.lua](scripts/mculive_monitor.lua) | Shows what each unit controls, in a small window |

### Monitor window

`mculive_monitor.lua` shows the mode of each unit, its track names, and the values on its V-Pots and faders. In plug-in mode it shows the track and the effect, such as `Kick: ReaComp`, and the [last-touched parameter](#last-touched-parameter) while it is on the master fader, such as `Master fader: Threshold  -18.0`. It never changes anything. In the action list, choose New action > Load ReaScript to load it, and run it or add it to a toolbar. The button is lit while the window is open. Close the window to stop it; in REAPER 7 you can also run it again.

### Mapping window

`mculive_fx_mapping.lua` lists all parameters of the effect that you click in REAPER, with their V-Pot and fader numbers in [plug-in mode](#mapping-parameters). It needs REAPER 7 or later, and works without a connected unit. Load, run and stop it as the monitor.

* Click a number in the V-Pot or Fader column and choose another one. The parameter leaves its other mapped numbers, and replaces the one that was on the new number. Clear brings the default back.
* The default number of a mapped parameter also keeps the parameter, until you put another one there.
* Numbers count from 1 and go on over the pages, so 9 is the first strip of page 2.
* A bright number is a mapping, and a dim one in brackets is the default. A dash means that another parameter has taken the default number.
* The effect can be on a track or an item, an input effect, or in a container. The mapping is for the plug-in, and units use it at once.
* Clear all removes every mapping of the shown plug-in, also of parameters that it no longer has. You can't undo it.
* Scroll with the mouse wheel or the scroll bar.

### Effects from a MIDI keyboard

To control effects from a MIDI keyboard:

1. In Preferences > Control/OSC/web, add "MCU Live Extender" and choose the keyboard as its MIDI input.
2. In the action list, choose New action > Load ReaScript, and load `example.lua` and `fx_midi_keyboard.lua`.
3. Run `example.lua`, turn a knob and hit a pad. The console shows their numbers.
4. Terminate `example.lua`, and write the numbers in the tables at the top of `fx_midi_keyboard.lua`.
5. Select a track with effects and run `fx_midi_keyboard.lua`.

## ReaScript API

REAPER's ReaScript documentation describes each function:

```text
MCULive_GetButtonValue
MCULive_GetDevice
MCULive_GetDisplay
MCULive_GetEffectName
MCULive_GetEncoderValue
MCULive_GetFXMapping
MCULive_GetFaderName
MCULive_GetFaderText
MCULive_GetFaderValue
MCULive_GetMIDIMessage
MCULive_GetMode
MCULive_Map
MCULive_Reset
MCULive_SendMIDIMessage
MCULive_SetButtonPassthrough
MCULive_SetButtonPressOnly
MCULive_SetButtonValue
MCULive_SetDefault
MCULive_SetDisplay
MCULive_SetEncoderValue
MCULive_SetFXMapping
MCULive_SetFaderValue
MCULive_SetMeterValue
MCULive_SetOption
```

[mcu.txt](mcu.txt) lists the button numbers and MIDI messages of an MCU.

## Build and test

Needs CMake 4.2 or later. The build system is in [reaper-common](https://github.com/ak5k/reaper-common), a submodule. The presets are `windows` (Visual Studio), `macos` (Xcode) and `linux`:

```sh
git clone --recurse-submodules https://github.com/ak5k/reamculive
cd reamculive
cmake --preset linux
cmake --build --preset linux
ctest --preset linux -j
```

The build installs the plug-in to your REAPER; add `-DCMAKE_INSTALL_PREFIX=<folder>` to the `cmake --preset` command to install it elsewhere. Quit REAPER before you build again on Windows.

After changing `src/res.rc`, regenerate the dialogs for macOS and Linux with `perl build/linux/_deps/wdl-src/WDL/swell/swell_resgen.pl --force src/res.rc`.

## License

[MIT](LICENSE), except for the files that come from Cockos's `reaper_csurf`, which are under the [LGPL](LICENSE-LGPL). [NOTICE](NOTICE) lists them. They are a part of the plug-in, so the LGPL applies to the plug-in binaries, too.
