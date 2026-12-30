-- Gives a Behringer X-Touch Compact in MC mode the functions that it has no
-- buttons for: sends on faders, flip and banks.
--
-- To run it whenever REAPER starts, save it in REAPER's Scripts folder and add
-- this line to the file __startup.lua in the same folder:
--
--   dofile(reaper.GetResourcePath() .. "/Scripts/x_touch_compact.lua")
--
-- Run it again after changing the control surfaces in REAPER's preferences,
-- since that resets the buttons.

-- [button on the unit] = function; mcu.txt lists the numbers
local buttons = {
  [0x5b] = 0x2e, -- Rewind:  bank left
  [0x5c] = 0x2f, -- Forward: bank right
  [0x56] = 0x29, -- Loop:    sends on faders, and back to tracks
  [0x5f] = 0x32, -- Record:  flip
}
local unit_name = "X-TOUCH COMPACT"
local seconds_to_wait = 10 -- for the control surfaces when REAPER starts

if not reaper.APIExists("MCULive_Map") then
  reaper.ShowConsoleMsg("x_touch_compact.lua needs the ReaMCULive extension.\n")
  return
end

local function map_buttons()
  local unit_count = 0
  for device = 0, reaper.MCULive_GetDevice(-1, 0) - 1 do
    local _, name = reaper.GetMIDIInputName(reaper.MCULive_GetDevice(device, 0), "")
    if name:upper():find(unit_name, 1, true) then
      for button, target in pairs(buttons) do
        reaper.MCULive_Map(device, button, target, true)
      end
      unit_count = unit_count + 1
    end
  end
  return unit_count
end

-- Ends without a message when there is no unit, as it may just be unplugged.
local start = reaper.time_precise()
local function run()
  if map_buttons() == 0 and reaper.time_precise() - start < seconds_to_wait then
    reaper.defer(run)
  end
end
run()
