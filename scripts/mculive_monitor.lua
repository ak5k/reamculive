-- Shows what each MCU Live device controls, for units without a display. It
-- never changes anything. Close the window, or run the script again, to stop it.
-- It is a toggle action, so it can be on a toolbar.

-- What the controls do in each mode of MCULive_GetMode. Flip swaps the faders
-- and the V-Pots.
local modes = {
  [0] = { name = "SCRIPT", faders = "script", vpots = "script", buttons = "A script controls this unit" },
  [1] = { name = "TRACK", faders = "volume", vpots = "pan",
          buttons = "Select: track   Mute: track   Rec: page   Bank: page" },
  [2] = { name = "SENDS", faders = "send volume", vpots = "send pan",
          buttons = "Select: send target   Mute: send on/off   Rec: page   Bank: page" },
  [4] = { name = "PLUG-IN", faders = "parameter", vpots = "parameter",
          buttons = "Select: effect   Mute: on/off   Rec: page   Bank: page" },
}
-- Mode 4 while the effect is a supported EQ
local eq = { name = "EQ", faders = "gain of each band", vpots = "chosen band",
             buttons = "Select: effect   Mute: on/off   Rec: band   Bank: band" }
local strip_count = 8
local master_fader = 8 -- counts from 0
local row_size = 56 -- characters on one row of the display
local line_size = row_size + 7 -- the longest line, which is a row and its label

-- Cuts a name that is too long for the window.
local function shorten(text)
  if (utf8.len(text) or #text) <= line_size then return text end
  return text:sub(1, (utf8.offset(text, line_size - 2) or line_size - 2) - 1) .. "..."
end

local function unit_text(device)
  local mode, is_flip, eq_band = reaper.MCULive_GetMode(device)
  local shown = eq_band ~= 0 and eq or modes[mode]
  local faders, vpots = shown.faders, shown.vpots
  if is_flip then faders, vpots = vpots, faders end

  -- An EQ can have more bands than faders, such as 9 to 16.
  local first = eq_band > 0 and (eq_band - 1) // strip_count * strip_count or 0
  local numbers, values = "", ""
  for strip = 1, strip_count do
    local _, value = reaper.MCULive_GetFaderText(device, strip - 1)
    local number = first + strip
    numbers = numbers .. string.format(number == eq_band and " [%d]%s" or "  %d%s", number,
                                       string.rep(" ", (number == eq_band and 4 or 5) - #tostring(number)))
    values = values .. string.format("%-7s", value)
  end

  local _, display = reaper.MCULive_GetDisplay(device)
  local _, effect = reaper.MCULive_GetEffectName(device)
  local lines = {
    shorten(string.format("Unit %d   %s%s   %s", device + 1, shown.name, is_flip and ", FLIP" or "", effect)),
    string.format("Faders: %s   V-Pots: %s", faders, vpots),
    numbers,
    display:sub(1, row_size),
    display:sub(row_size + 1) .. " V-Pots",
    values .. " faders",
  }
  local _, parameter = reaper.MCULive_GetFaderName(device, master_fader)
  if parameter ~= "" then
    local _, value = reaper.MCULive_GetFaderText(device, master_fader)
    lines[#lines + 1] = shorten(string.format("Master fader: %s  %s", parameter, value))
  end
  lines[#lines + 1] = shown.buttons
  return table.concat(lines, "\n")
end

local function monitor_text()
  if not reaper.APIExists("MCULive_GetFaderName") then
    return "The ReaMCULive extension is missing, or older than this script.\n" ..
           "Install the latest version and restart REAPER."
  end
  local units = {}
  for device = 0, reaper.MCULive_GetDevice(-1, 0) - 1 do
    units[#units + 1] = unit_text(device)
  end
  if #units == 0 then
    return "There is no MCU Live device.\nAdd one in Preferences > Control/OSC/web."
  end
  return table.concat(units, "\n\n")
end

local _, _, section, command = reaper.get_action_context()

local function set_toggle_state(state)
  reaper.SetToggleCommandState(section, command, state)
  reaper.RefreshToolbar2(section, command)
end

-- Opens the window, or resizes it when it is open and the title is empty.
local function open_window(title, line_count)
  gfx.init(title, 560, line_count * 16 + 16)
end

local shown_line_count

local function run()
  if gfx.getchar() < 0 then return end -- the window was closed
  local text = monitor_text()
  local _, line_breaks = text:gsub("\n", "")
  if line_breaks + 1 ~= shown_line_count then -- a unit, or the line of a master fader
    shown_line_count = line_breaks + 1
    open_window("", shown_line_count)
  end
  gfx.x, gfx.y = 8, 8
  gfx.drawstr(text)
  gfx.update()
  reaper.defer(run)
end

-- REAPER 7: run the script again to stop it, without a question
if reaper.set_action_options then reaper.set_action_options(1) end

open_window("MCU Live Monitor", 6)
gfx.setfont(1, "Courier New", 16)
set_toggle_state(1)
reaper.atexit(function() set_toggle_state(0) end)
run()
