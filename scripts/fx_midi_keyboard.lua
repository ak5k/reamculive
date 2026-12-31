-- Controls the first effects of the selected track from a MIDI keyboard: knobs
-- change parameters, and pads or keys turn effects on and off.
--
-- 1. Add an "MCU Live Extender" device in Preferences > Control/OSC/web, with the
--    keyboard as its MIDI input.
-- 2. Run example.lua, and turn a knob or hit a pad to see its number:
--      message 0xb0 0x4a 0x40    is knob 0x4a, now at 0x40
--      button 0x24 pressed       is pad 0x24
-- 3. Stop example.lua, write the numbers in the tables below and run this.

local device = 0 -- the number that example.lua shows

-- Effects and parameters are counted from 0, in the order REAPER lists them.
-- Endless knobs must be set to send absolute values, from 0 to 127.
local knobs = {
  [0x4a] = { effect = 0, parameter = 0 },
  [0x47] = { effect = 0, parameter = 1 },
  [0x4c] = { effect = 1, parameter = 0 },
}
-- [pad] = effect to turn on and off
local pads = {
  [0x24] = 0,
  [0x25] = 1,
}

if not reaper.APIExists("MCULive_GetDevice") or reaper.MCULive_GetDevice(device, 0) < 0 then
  reaper.ShowConsoleMsg("fx_midi_keyboard.lua found no MCU Live device " .. device .. " with a MIDI input.\n")
  return
end

-- The keyboard is not an MCU, so its keys must not mute or solo tracks, or run
-- the actions of MCU buttons. This lasts until REAPER restarts or its control
-- surfaces are changed.
reaper.MCULive_SetDefault(device, false)
for button = 0, 127 do
  reaper.MCULive_SetButtonPassthrough(device, button, false)
end

local function handle(track, status, data1, data2)
  local kind = status & 0xf0 -- the rest is the MIDI channel
  if kind == 0xb0 and knobs[data1] then
    local knob = knobs[data1]
    reaper.TrackFX_SetParamNormalized(track, knob.effect, knob.parameter, data2 / 127)
  elseif kind == 0x90 and data2 > 0 and pads[data1] then
    local effect = pads[data1]
    reaper.TrackFX_SetEnabled(track, effect, not reaper.TrackFX_GetEnabled(track, effect))
  end
end

-- skip what was played before the script started
while reaper.MCULive_GetMIDIMessage(device, -1) > 0 do
  reaper.MCULive_GetMIDIMessage(device, 0)
end

local function run()
  local track = reaper.GetSelectedTrack(0, 0)
  local size = reaper.MCULive_GetMIDIMessage(device, -1)
  while size > 0 do
    local status, data1, data2
    size, status, data1, data2 = reaper.MCULive_GetMIDIMessage(device, 0)
    if track then handle(track, status, data1, data2) end
  end
  reaper.defer(run)
end
run()
