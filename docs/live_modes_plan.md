# Live layout and Plug-in mode

Plan for giving the transport buttons live functions, a small window that shows what the unit controls, support for faders without motors, a mode that controls effects, and a layout for EQs. Steps marked "(done)" are built. All steps go into one release, so that users have to adapt only once.

## Goals

- Every mode is one press away, also on cheap units with few buttons.
- One button layout for all units, without settings or scripts.
- Any effect can be controlled without setup, including EQs and instruments.

Not goals: play, stop and record on the unit, mixing while in Plug-in mode, and separate modes for pan and instruments.

## Modes

| Mode | Buttons | Status |
| --- | --- | --- |
| Track | Track `0x28`, or press the current mode again | Exists |
| Sends | Send `0x29`, Rewind `0x5b` | Exists |
| Plug-in | Plug-in `0x2b`, Forward `0x5c` | Exists |
| EQ | EQ `0x2c`, Record `0x5f` | Exists; Plug-in mode on the first EQ of the track |

Pan `0x2a` and Instrument `0x2d` stay free for scripts.

## Master fader (done)

With several units, only the rightmost master fader controls the master volume or the "mcu live" track, in every mode.

```text
one master fader        [master volume]
two master faders       [nothing] [master volume]
three master faders     [nothing] [nothing] [master volume]
```

- A fixed master fader is a safety feature in live use: it is there to shut everything off when something goes wrong.
- In plug-in mode, the one left of the rightmost can control a parameter instead (step 8).
- A master fader that does nothing is down, as unused faders are in plug-in mode, and a move changes nothing in REAPER. REAPER hears no touch of a track from it, so it writes no automation. Scripts can still read and move it.
- Extenders have no master fader. They don't count, and are sent nothing for one.
- A unit whose default functions a script has turned off doesn't count, as the script decides what its faders do.
- The rightmost unit is the last one by surface offset. It can change when units are added or removed. A fader that is touched keeps what it controls until it is released, so that the volume can't jump.

## Controllers

What common low-cost units send in their Mackie mode. "Shift" means that it takes two buttons.

| Unit | Send | Plug-in | Flip | Bank | Rewind, Forward, Stop, Play | Cycle | Record | Motor faders | Track names |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Behringer BCF2000 | Yes | ? | Shift | Yes | Yes | Shift | Shift | 8 | No |
| Behringer X-Touch Compact | Yes | Yes | Yes | Yes | Yes | Yes | Yes | 9 | No |
| Behringer X-Touch Mini | Yes | Yes | No | No | Yes | Yes | Yes | No | No |
| M-Vave SMC-Mixer | No | No | No | Yes | Yes | No | Yes | No | No |
| iCON Platform M+ | No | No | No | Yes | Yes | Yes | Yes | 9 | Optional |
| Korg nanoKONTROL2 | No | No | No | Yes | Yes | Yes | Yes | No | No |

- Only Rewind, Forward, Stop and Play are on every unit, so they get the functions that are missing most often. Only the X-Touch Mini lacks Bank.
- BCF2000: Mute and Select have their own rows, and Solo and Rec arm need Shift. It has no master fader and no touch sensors.
- X-Touch Compact: the small encoders on the right are the mode buttons when pushed, and Bank and Channel when turned.
- X-Touch Mini: no Solo, Mute, Select or Rec arm, only V-Pots that can be pushed.
- nanoKONTROL2: no Select buttons, but a user reports that it sends Select when a fader moves. That would change the send target, or the effect in Plug-in mode.

Sources: the manuals of the [X-Touch Compact](https://www.kunzmedia.ch/wp-content/uploads/2023/02/Behringer_X-TOUCH-COMPACT_QSG_WW.pdf), [Platform M+](https://img.audiomania.ru/data/icon_platformm.pdf) and [nanoKONTROL2](https://www.korg.com/us/support/download/product/0/159/), a [report on its Select messages](https://www.forum.rme-audio.de/viewtopic.php?id=28952), [Ardour's page on the BCF2000](https://manual.ardour.org/using-control-surfaces/mackie-control-protocol/behringer-devices-in-mackielogic-control-mode/), and the note numbers in the [Mixxx mapping for the SMC-Mixer](https://github.com/mixxxdj/mixxx/blob/main/res/controllers/MVave-SMC-Mixer.midi.xml) and in [ipymidicontrols for the X-Touch Mini](https://github.com/jupyter-widgets/midicontrols/blob/master/src/xtouchmini/xtouchmini.ts).

## Step 1: transport buttons (done)

| Button | Number | Function | Light |
| --- | --- | --- | --- |
| Rewind | `0x5b` | Send | Sends mode is on |
| Forward | `0x5c` | Plug-in | Plug-in mode is on |
| Stop | `0x5d` | Flip | Flip is on |
| Play | `0x5e` | None; passed to the action list | Off |
| Record | `0x5f` | EQ | The shown effect is an EQ |
| Marker | `0x54` | Bank left | Off |
| Nudge | `0x55` | Bank right | Off |

- Marker and Nudge are for the X-Touch Mini, the only unit above without Bank buttons. Cycle `0x56` stays as it is.
- The dedicated buttons of a full MCU keep working.
- The lights no longer show REAPER's play state.
- By default these buttons, except Play, are no longer passed to the action list. `MCULive_SetButtonPassthrough` and `MCULive_Map` still override them, so handle them as default functions and not as remaps, which are applied first.
- The jog wheel does not change.
- Flip also works in Sends mode on a single unit: send levels on the V-Pots and send pans on the faders. It stays on when the mode changes.
- This is a breaking change: actions assigned to these buttons stop working.

## Step 2: monitor window (done)

`scripts/mculive_monitor.lua` opens a small window with what each unit controls, for units without a display. It uses only REAPER's own `gfx` functions, like `ReaBlink_Monitor.lua`, so it needs no other extension. It comes before Plug-in mode, which is hard to use or test on a BCF2000 without it.

```text
Unit 1   PLUG-IN   Faders: parameter   V-Pots: parameter
  1      2      3      4      5      6      7      8
Freq   Gain   BW     Freq   Gain   BW     Freq   Gain
120.0  -3.5   0.80   300.0  0.0    2.00   1000.0 0.0
120.0  -3.5 ^ 0.80   300.0  0.0    2.00   1000.0 0.0    faders
Select: effect   Mute: on/off   Rec: page   Bank: page
```

- The window only shows and never changes anything, and it is a toggle action, so it can be on a toolbar.
- The second row of the display shows the values on the V-Pots, also in Track and Sends mode. A value is sent only when it has changed, and at most five times a second.
- Three functions of the API give the state to scripts:
  - `MCULive_GetDisplay(device)` returns the 112 characters of the display. The extension keeps them also when the unit has no display or no MIDI output. Text from `MCULive_SetDisplay` is included.
  - `MCULive_GetMode(device)` returns the mode, and whether flip is on. The mode is 0 while a script has turned the default functions off.
  - `MCULive_GetFaderText(device, fader)` returns the value of a fader as text, since faders and V-Pots can control different things.
- The last line lists the buttons that change with the mode.
- The script has the text for faders, V-Pots and buttons in each mode. Everything else comes from the extension.

## Step 3: faders without motors (done)

A fader without a motor would make the value jump on its first move after a bank or mode change, which can be loud. The extension can't detect motors, so the settings of the control surface have a "Motorized faders" checkbox, on by default. It is also for units with motors whose faders should stay still. When it is off:

- The extension never moves a fader on its own, whatever changes in REAPER or on the unit. V-Pot rings, lights and the display keep their feedback, and `MCULive_SetFaderValue` still moves a fader, as the script asks for it.
- The user's own moves are still sent back, also ignored ones, since a unit with motors pulls a released fader back to the last position it was sent.
- A move only counts when the current value is at the fader's last position, or between its last and new position. Otherwise the fader does nothing until it reaches the value.
- This needs no list of bank and mode changes, and also covers values that change in REAPER.
- When REAPER closes, the lights are turned off one by one, as the reset message of an MCU moves the motors.
- A difference of one of 128 steps is allowed, as cheap faders have few steps.
- While the position is unknown, such as after a start, only a move to the value counts.
- A fader counts as touched only after a move that counted, as REAPER writes automation for a touched fader.
- The monitor shows `^` or `v` next to a value when the fader has to go up or down to reach it, and `?` while the position is unknown. `MCULive_GetFaderText` adds the mark.

A change of the setting takes effect at once, without a restart: REAPER creates the surface again.

V-Pots send steps and not positions, so they never jump.

## Step 4: Plug-in mode (done)

The unit controls one effect on the selected track, or the one that has the focus in REAPER (step 6). The track can also be the master track, which has no Select button, so it is selected in REAPER.

| Control | Function |
| --- | --- |
| V-Pots 1 to 8 | Eight parameters, in small steps |
| Faders 1 to 8 | The same eight parameters |
| Master fader | Master volume, as in the other modes, or a parameter (step 8) |
| Display | Name and value of each parameter |
| Select 1 to 8, or push a V-Pot | Choose the effect; the Select light shows the current one |
| Mute 1 to 8 | Turn the effect on or off; the light shows that it is off |
| Rec arm 1 to 8 | Go to parameter page 1 to 8 |
| Bank left, right | Previous or next parameter page |
| Channel left, right | Previous or next track |
| Solo, Flip | Nothing |

- With several units, the last one shows the effect and the others stay on tracks, as with Send. Send and Plug-in replace each other there.
- All parameters are shown, in the plug-in's own order. Rec arm reaches the first 64, and Bank goes on from there.
- After changing tracks, the first effect is shown, or the one that is open (step 6). Effects after the eighth can't be reached at first.
- One step of a V-Pot moves a switch or a stepped parameter by one step, when the plug-in reports its steps.
- Units without Channel buttons change tracks by going back to Track mode.
- Unused strips have a blank display and their faders down.
- A checkbox in the settings of the control surface, "Open effect window in plug-in mode", is off by default. When it is on, the window of the current effect opens in Plug-in mode. Choosing another effect or leaving the mode closes it, but windows that the user opened stay open.
- A flip from before has no effect in Plug-in mode, and comes back with the tracks or sends.
- When the shown effect is removed, the first one is shown, or the one that is open (step 6). When the effects change their order, the unit stays on the same effect.
- An effect that is offline has blank strips, as REAPER gives no values for it.
- With several units in Plug-in mode, which only a script can set up, each one has its own effect and page.

Seen in REAPER 7.86, and why it is built this way:

- REAPER keeps a parameter at the value it got, also against automation in read mode, until `TrackFX_EndParamEdit`. The extension calls it when a fader is released, or three seconds after the last move of a V-Pot or of a fader without a sensor. This also makes touch automation work.
- The values are read at the rate of the surface, instead of waiting for `CSURF_EXT_SETFXPARAM`. That message comes for automation and presets, but not when an effect goes offline or after an undo, and it can hold the value before the plug-in rounds it.
- The step sizes are in the units of the plug-in, and not normalized. JSFX report the resolution of continuous parameters as their step, such as 0.01 dB, so a step below half a percent of the range counts as none.
- REAPER's own Bypass and Delta round to 0 or 1 and report no step. A V-Pot therefore goes on from the value it wanted, and turns them on in the middle of the range.

## Step 5: EQ (done)

The EQ button shows the first supported EQ of the selected track, or of the track of the shown effect (step 6), in Plug-in mode. The supported EQs are ReaEQ, FabFilter Pro-Q 4 and ReEQ2 (JSFX by Justin Johnson, "nitsuj").

- When the track has none, the button inserts one at the end of the effect chain. This can be undone.
- A setting chooses which EQ is inserted: ReaEQ (default), Pro-Q 4 or ReEQ2.
- After changing tracks, the first EQ of the new track is shown. Nothing is inserted then: the strips stay blank until the EQ button is pressed.
- When an EQ is shown, pressing the button again goes back to tracks, however the EQ was reached.
- Choosing another effect with Select ends this: after that, changing tracks works as in Plug-in mode.
- These EQs have the same layout when they are reached with the Plug-in button.

A page is one band, with its eight most common parameters on the V-Pots. Rec arm chooses band 1 to 8, and Bank goes to the previous or next band. Select, Mute and Channel work as in Plug-in mode.

| V-Pot | Parameter | ReaEQ | Pro-Q 4 | ReEQ2 |
| --- | --- | --- | --- | --- |
| 1 | Frequency | Yes | Yes | Yes |
| 2 | Gain, -12 to 12 dB | Yes | Yes | Yes |
| 3 | Q | Bandwidth in octaves | Yes | Yes |
| 4 | Type | Yes | Yes | Yes |
| 5 | Slope | No | Yes | Only cuts |
| 6 | Dynamic range | No | Only types with a gain | Only bells and shelves |
| 7 | Dynamic threshold | No | Only types with a gain | Only bells and shelves |
| 8 | Band on or off | Yes | Yes | Yes |

The faders are the gain of bands 1 to 8, from -12 to 12 dB with 0 dB in the middle. Moving a fader chooses its band, so the V-Pots follow.

- From band 9 on, the faders show the eight bands around the chosen one, such as 9 to 16.
- A fader does nothing on a band without gain, such as a cut, or on an unused band, and stays at 0 dB.
- A gain outside the range of the fader is kept until the fader is moved.
- Flip does nothing, as in Plug-in mode.

Every inserted EQ starts with the same eight bands, which do not change the sound:

| Band | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Type | Low cut, off | Low shelf | Bell | Bell | Bell | Bell | High shelf | High cut, off |
| Frequency | 80 Hz | 100 Hz | 250 Hz | 800 Hz | 2.5 kHz | 5 kHz | 10 kHz | 16 kHz |

When the EQ in the setting is not installed, nothing is inserted, and the display and the monitor say so.

Bands that the user has made are shown as they are, and are never changed by showing them. Turning on an unused band adds it as a bell at 0 dB, whatever it was before. ReaEQ has only the bands that were added, so its last band is the first unused one.

The mode of the API stays 4. `MCULive_GetMode` also returns the chosen band, so that the monitor can show "EQ" and which bands the faders are.

Seen in REAPER 7.86, and why it is built this way:

- An EQ is found by its `fx_ident`, which holds the file name, and for a VST also an ID. It stays the same when the user renames the effect or installs it in another folder. It is empty while an effect is offline, so then the name has to do.
- `TrackFX_AddByName` also finds an ID, such as `VST:<1919247729` for ReaEQ, and a JSFX by its file name in any folder. It can also add a JSFX whose file is gone, so the extension checks that the new effect has bands.
- A freshly inserted EQ with the eight bands changes the level of noise by 0.0000 dB. The remaining difference is below -160 dB for Pro-Q 4 and ReEQ2, and nothing for ReaEQ.
- `TrackFX_SetPresetByIndex` with -2 loads the factory preset, so that a default preset of the user does not change the eight bands.
- ReaEQ starts with five bands: low shelf, two bells, high shelf and a high pass that is off. New bands always go to the end. The types can be changed with `BANDTYPE0` and so on, so all eight starting bands and their order are possible.
- A parameter that `TrackFX_SetEQParam` has set ignores `TrackFX_SetParam` until its window opens or the effect is loaded again. The extension therefore uses it only to add bands, and asks for a parameter that doesn't exist.
- REAPER makes no undo step for `BANDTYPE0`, `BANDENABLED0` or an added band until a parameter is set. The extension therefore sets the global gain to the value it already has.
- The parameter for the gain of ReaEQ goes from -inf to 12 dB. More is only possible in its window.
- Pro-Q 4 has 24 bands, all unused at first. The parameters are named `Band 1 Used`, `Band 1 Frequency` and so on. Its gain goes from -30 to 30 dB. A dynamic range is in effect at once, as `Band 1 Dynamics Enabled` is on at first. With `Band 1 Dynamics Auto` at 0 it ignores the threshold.
- ReEQ2 2.4 has 16 bands, all off at first, and the first one has 8 dB. The parameters are named `Filter1 Mode`, `Filter1 Frequency` and so on. REAPER shows frequency, Q and slope as plain numbers, such as 50.81, so the extension converts them with the scales in `ReEQ2.jsfx`. A dynamic range only works when `Filter1 Dynamic` is also on. The slope of its bells and shelves is not a parameter.
- Parameters are found by name and not by number, as the numbers can change between versions.

## Step 6: follow the focused effect (done)

In Plug-in mode, the unit shows the effect whose window the user clicks or opens in REAPER, and an open FX chain window shows the effect that the user chooses on the unit. The last thing that the user did wins.

From REAPER to the unit:

- The unit changes only when an effect gets the focus. An effect that keeps it changes nothing after Select, Channel or the EQ button. Going to the arrange view and clicking the same window again counts as a new focus, and so does closing and opening it.
- An effect on a track that is not selected is shown too, and the track selection stays as it is. Selecting another track afterwards shows an effect of that track, as before.
- Channel and the EQ button go on from the track of the shown effect. Selecting a track on another unit goes to that track, also when it was selected already. When that effect is removed, another one of the same track is shown.
- Closing a window changes nothing on the unit.
- Plug-in mode starts with the effect that has the focus, or that the FX chain window shows, when it is on the selected track. Otherwise it starts with the first one. The same goes for changing tracks, and when the shown effect is removed. After the EQ button it is always the first EQ.
- While a fader is touched, the unit waits with the change until it is released. Without a touch sensor that is three seconds after the last move, as elsewhere.
- Clicking an effect never changes the mode of the unit, as the faders would stop being volumes.
- After the EQ button, clicking another effect ends EQ, as Select does.
- Effects on items, input effects and effects in containers are ignored.
- Units in Track or Sends mode don't follow. When one of several units in Plug-in mode already shows the effect, the others stay where they are.

From the unit to REAPER:

- When the FX chain window of the track is open, choosing an effect with Select or the EQ button shows it there. A closed window stays closed. This does not count as a new focus and does not take the keyboard focus.
- It needs REAPER 7.06. In older versions the window stays as it is.
- An effect with a floating window is not shown in the chain window, as REAPER would then give the focus to the floating window.

Settings and display:

- A checkbox, "Follow focused effect", is on by default, also for old configurations. It turns off both directions.
- The monitor shows the track and the effect, such as `Kick: ReaComp`, as the effect can be on another track than the selected one. Scripts get this text with `MCULive_GetEffectName`.

Seen in REAPER 7.86, and why it is built this way:

- `GetTouchedOrFocusedFX(1, ...)` gives the focused effect in REAPER 7 and later. `GetFocusedFX2` is deprecated since then, and is only used in older versions. Neither is required to load the extension: without both, the unit does not follow.
- Both give the same effect, in chain and floating windows, and tell whether it still has the focus or the user has gone to another window. They give nothing after the window is closed, and nothing for a window in another project tab.
- The new effect comes a moment after its window got the focus, up to 70 ms. The unit therefore can't ignore the focus of its own windows right after opening them, but such a window is always of the effect that a unit shows.
- `TrackFX_Show` takes the keyboard focus from the arrange view when it changes the effect in a chain window. The setting `chain_sel` of `TrackFX_SetNamedConfigParm` does not.
- All this was tried with a script that activates windows and sends them clicks, and then with a real mouse and an X-Touch Compact.
- Undo keeps the pointers of the tracks and the IDs of the effects, so the unit stays on its effect.
- REAPER can open the FX chain window when the selected track changes. It opens a moment after the unit has chosen its effect. When the arrange view has the focus, the window can then show another effect than the unit until one of them is chosen. When the window has the focus, the unit follows it, which also ends EQ.

## Step 7: parameter mappings (done)

The useful parameters of a plug-in are often far apart or on late pages. A user can put any parameter on a chosen V-Pot number and a chosen fader number, once per plug-in, with the script `mculive_fx_mapping.lua` or with the API that it uses.

- `MCULive_SetFXMapping` maps a parameter or clears a mapping, and `MCULive_GetFXMapping` reads it. They take the `fx_ident` instead of a track and an effect, so that they also work for item effects.
- A mapping is for all instances of the plug-in, in all projects and on all units. The formats of a plug-in, such as VST2 and VST3, have separate ones, as `fx_ident` is the path of its file.
- The numbers are 0 to 63 and go on over the pages. V-Pots and faders are separate.
- A control without a mapping keeps its default parameter.
- The EQs of step 5 keep their layout and can't be mapped: `MCULive_GetFXMapping` returns -2 for them, so that a script can tell why. They are found by the `fx_ident` alone, with the same rule as on a track. A mapping that is already saved for one changes nothing.
- The highest mapped number of a fader or V-Pot counts as a page, so number 39 can be reached on a plug-in with 10 parameters. The pages between are blank. When the shown page is gone, after clearing a mapping or because the plug-in has fewer parameters, the unit goes to the last page that is left, as after removing a band of an EQ. An effect that goes offline keeps its page. While it is offline, only page 1 can be chosen.
- A mapped parameter that the plug-in doesn't have leaves the control blank instead of bringing the default back, and the mapping is kept.
- A parameter is stored by its number. When an update of the plug-in changes the order, it has to be mapped again.
- Each unit keeps the mapping of the shown effect loaded, so that the regular update of a surface neither allocates nor reads the saved text. It is loaded when another effect is shown, when the effect gets another number of parameters or comes back online, and when a script changes a mapping.
- After a change by a script, the motors wait as for other changes in REAPER.

The script lists the parameters of the focused effect, on a track or an item, also an input effect or one in a container:

- Clicking a V-Pot or fader number opens a menu with the numbers of pages 1 to 8 and the parameters that are mapped there. The choice moves the parameter: it leaves its other mapped numbers of that control, and replaces the parameter that was there. Its default number keeps it too until another parameter is put there.
- The choice is for the plug-in that the menu was opened for, also when another effect gets the focus before the menu closes.
- The menu marks a number whose parameter the plug-in doesn't have. As the list has no row for it, only Clear all or another choice for the number removes it.
- It needs REAPER 7, as it finds the effect with `GetTouchedOrFocusedFX`, and only the `gfx` functions of REAPER.

Seen in REAPER 7.86, and why it is built this way:

- `SetExtState` writes to `reaper-extstate.ini` at once. A key such as `C:\Program Files\Common Files\VST3\x.vst3<123` and a value with all 128 mappings, here 1259 characters, are the same after a restart. So are 400 such entries, keys of 4000 characters and values of 60000.
- After a restart, a key is gone when it has a `=`, starts with `[` or `;`, or starts or ends with a space or a tab. A line break splits the entry. The extension replaces these characters with `_`, and with them all control characters and a `[` or `;` at the end. Two plug-ins whose names differ only in them share a mapping. REAPER keeps all other printable characters of ASCII, also `;`, `[`, `]` and spaces inside the key, and `ä`.
- Keys that differ only in the case of A to Z are the same. This only matters on Linux, for files whose names differ only by that.
- `GetExtState` returns an empty text for an entry that was deleted or never set.
- For a parameter that the effect doesn't have, the value is -1 and the name and text are empty. Setting it changes nothing and returns false.
- `fx_ident` is `C:\Program Files\REAPER (x64)\Plugins\FX\reacomp.dll<1919247213` for ReaComp and `utility/volume` for a JSFX, and empty while the effect is offline or when the plug-in is not installed.
- `GetTouchedOrFocusedFX(1)` still gives the effect after a click in the window of a script. For an item effect, it gives the number of the item on its track.
- Deferred scripts wait while a menu of `gfx.showmenu` is open. In its items, `|` starts the next item and `&` underlines a letter, while `>`, `<`, `#` and `!` count only at the start.

## Step 8: last-touched parameter on the master fader (done)

A click on a knob of the shown effect in REAPER puts it on the master fader, without paging or mapping. The checkbox "Master fader controls last-touched parameter in plug-in mode" is off by default, also for old configurations.

```text
one master fader        [last-touched or master volume]
two master faders       [last-touched or nothing] [master volume]
three master faders     [nothing] [last-touched or nothing] [master volume]
```

- With several units, only the one left of the rightmost can have the parameter, when the setting is on for it. It has it while any unit is in plug-in mode, also when it shows tracks or is flipped, as the Plug-in button switches only the last unit.
- Only touches in the effect that plug-in mode shows count. The last one is remembered, so going to another effect and back brings it back, unless something was touched there.
- When an effect gets shown and REAPER's last touch is already in it, that counts, too. An example is a knob of another effect that the unit then follows.
- What a unit changes doesn't count, and neither does the bypass.
- Without a parameter, a single unit has the master volume, and the unit left of the rightmost has nothing. That is so without a unit in plug-in mode, before a touch in the shown effect, while the effect is offline, after it was removed, and before REAPER 7.
- While the fader is held, it keeps what it controls. When the effect goes away then, the fader controls nothing until it is released, and never the volume. Held means touched, or moved in the last three seconds when the unit sends no touch messages, with and without motors.
- After it has changed what it controls, its moves don't count until it is touched again, or for 250 ms when the unit has motors but sends no touch messages. Units can send moves shortly after the release, when the motor is not at the new value yet.
- A fader that is held when a script gives its unit back controls nothing until it is released. When a reset of the unit takes a parameter from a held fader, or comes before a script gives the unit back, a fader with a touch sensor doesn't change the volume before it is touched again.
- While it is on a parameter, REAPER hears no touch of a track, so it writes no automation of the volume. It hears when the parameter is released.
- Without motors, the fader has to reach the value first, in both directions.
- `MCULive_GetFaderName` returns the name of the parameter on a fader. The monitor shows it with the value of the master fader.

Seen in REAPER 7.86 with `GetTouchedOrFocusedFX(0, ...)`, and why it is built this way:

- Dragging, clicking or typing a value in the window of an effect counts as a touch. A click on the bypass gives the parameter "Bypass".
- Loading a preset, in the window or with the API, gives the parameter that was touched last in that effect. That can be the bypass.
- `TrackFX_SetParam`, `TrackFX_SetParamNormalized`, `TrackFX_EndParamEdit`, `TrackFX_SetEnabled`, `TrackFX_SetPresetByIndex` and `TrackFX_SetEQParam` with a value count, too, and the answer has changed when the call returns. A unit makes such changes only in `Run()` or when it is deleted, so an answer that has changed after that is its own. A real touch is read before that.
- `BANDTYPE0` and `BANDENABLED0`, a band that the extension adds to ReaEQ, seeking, undo, redo, going offline or online, and `TrackFX_SetEnabled` while the effect is offline don't count. Closing the window of ReaEQ counts after `TrackFX_SetEQParam` has set a value.
- Automation doesn't count in any automation mode, and neither does an LFO on a parameter. This was tried with ReaComp, ReaEQ, a JSFX, Pro-Q 4 and other plug-ins.
- An effect that reports its own changes to REAPER counts as touched, with nobody touching anything. The JS Loudness Meter does so with "Output loudness values as automation" on, and it does it all the time. This is why touches in other effects are ignored. One in the shown effect can still move the fader to another parameter.
- The answer has track -1 for the master track, an item number for item effects, and 0x1000000 or 0x2000000 added to the number of input effects and effects in containers. It follows an effect that is moved, stays when the effect goes offline, and is empty after it was removed.
- Each project tab has its own answer, which comes back with the tab.
- `TrackFX_GetParamFromIdent` with `:bypass` finds the bypass, whose name can be translated. It returns -1 while the effect is offline, so no touch is remembered then.
- After a unit has moved a parameter, a touch of the same one in REAPER can't be seen, as the answer stays the same.

## Tests

Write these first, in `src/csurf_mcu_test.cpp`:

- Step 1: each button does its function, flip works in Sends mode, the lights follow the modes and not the play state, and a script can still pass a button to the action list or map it.
- Step 2: the display text and the mode can be read in every mode, also without a MIDI output.
- Step 3: a fader away from the value does nothing, takes over when it reaches or passes the value, and does so again after a bank change. Without motors only the user's own moves are sent to the faders. With motors nothing changes.
- Step 4: faders and V-Pots set the right parameter, paging stops at the first and last page, and changes made in REAPER reach the unit.
- Step 4: no selected track, a track without effects, and an effect that is removed while it is shown.
- Step 4: only the last of several units changes mode.
- Step 4: effects on the master track, and the effect's window with the setting on and off.
- Step 5: the button shows an existing EQ, inserts the chosen one when there is none, and changing tracks inserts nothing.
- Step 5: moving a fader changes the gain of its band and chooses it, and does nothing on a cut or an unused band.
- Step 5: an inserted EQ has the eight bands, and an EQ that is not installed inserts nothing and shows a message.
- Step 5: each parameter of the three EQs, with fakes that have the names and ranges seen in REAPER.
- Step 6: an effect that gets the focus is shown, one that keeps it changes nothing after Select, and a touched fader delays the change.
- Step 6: an effect on another track, a closed window, item, input and container effects, both API functions and neither of them, and the setting turned off.
- Step 6: an open chain window follows the unit, and a closed one stays closed.
- Step 7: a mapped V-Pot and fader, the default after clearing, a change while the effect is shown, other instances, plug-ins and units, and a restart.
- Step 7: the three EQs refuse mappings, and keep their layout when one is saved.
- Step 7: the page of the highest mapped number, clearing it while the page is shown, an effect that is offline there, and a parameter that the plug-in doesn't have.
- Step 7: identifiers that an ini file can't hold, malformed saved text, and invalid arguments.
- Step 8: which master fader has the volume and which the parameter, with one to three units and extenders, in every mode.
- Step 8: changes on every unit, the bypass and other effects leave the parameter, and a touch right before a change on a unit counts.
- Step 8: a held fader never changes the volume, whatever ends the control of the parameter.

Hardware checks are done once, on the X-Touch Compact, after all steps. They are not repeated on the BCF2000.
