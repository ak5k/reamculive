-- Reads buttons, encoders and faders from every MCULive device and shows them in
-- REAPER's console. Close the console and terminate the script to stop it.
-- Devices are added in Preferences > Control/OSC/web, as "MCU Live".

local device_count = reaper.MCULive_GetDevice(-1, 0)

for device = 0, device_count - 1 do
  -- disable built-in stuff
  reaper.MCULive_SetDefault(device, false)
  -- disable buttons passthrough as MIDI
  for button = 0, 127 do
    reaper.MCULive_SetButtonPassthrough(device, button, false)
  end
end

local function show(device, text)
  reaper.ShowConsoleMsg("device " .. device .. ": " .. text .. "\n")
end

local function handle(device, status, data1, data2, message)
  if status == 0x90 then
    show(device, string.format("button 0x%02x %s", data1, data2 > 0 and "pressed" or "released"))
    -- light the button while it is held
    reaper.MCULive_SetButtonValue(device, data1, data2)
  elseif status == 0xb0 and data1 >= 0x10 and data1 < 0x18 then
    -- bit 0x40 is the direction and the rest is the number of steps
    local steps = data2 & 0x3f
    if data2 & 0x40 ~= 0 then steps = -steps end
    show(device, "encoder " .. data1 - 0x10 .. " turned by " .. steps)
  elseif status >= 0xe0 and status < 0xf0 then
    show(device, "fader " .. status - 0xe0 .. " moved to " .. (data1 | data2 << 7) / 16383)
  elseif status == 0xf0 then
    show(device, "SysEx message of " .. #message .. " bytes")
  else -- from other MIDI controllers
    show(device, string.format("message 0x%02x 0x%02x 0x%02x", status, data1, data2))
  end
end

local function run()
  for device = 0, device_count - 1 do
    -- the messages since the last cycle
    local size = reaper.MCULive_GetMIDIMessage(device, -1)
    while size > 0 do
      local status, data1, data2, frame_offset, message
      size, status, data1, data2, frame_offset, message = reaper.MCULive_GetMIDIMessage(device, 0)
      handle(device, status, data1, data2, message)
    end
  end
  reaper.defer(run)
end

-- Marker, Nudge, Rewind, Forward, Stop and Record have functions of MCU Live
local function is_passed_by_default(button)
  return button >= 0x33 and button ~= 0x54 and button ~= 0x55 and (button < 0x5b or button == 0x5e or button > 0x5f)
end

local function restore()
  for device = 0, device_count - 1 do
    reaper.MCULive_SetDefault(device, true)
    for button = 0, 127 do
      reaper.MCULive_SetButtonPassthrough(device, button, is_passed_by_default(button))
    end
  end
end

reaper.atexit(restore)
run()
