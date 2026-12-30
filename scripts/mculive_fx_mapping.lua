-- Puts the parameters of the focused effect on other V-Pots and faders of
-- plug-in mode. Click a number to change it. A mapping is for every instance of
-- the plug-in, and REAPER keeps it. Close the window, or run the script again, to
-- stop it. It is a toggle action, so it can be on a toolbar.

local fader, vpot = 0, 1 -- the controls of MCULive_SetFXMapping
local number_count = 64 -- of each control, on eight pages
local strip_count = 8
local rows_per_notch = 5 -- of the mouse wheel
local row_height = 20
local list_top = 2 * row_height + 12
local bright, dim = 1, 0.55

-- Cuts a text that has more characters than its column.
local function shorten(text, size)
  if not utf8.len(text) then text = text:gsub("[\x80-\xff]", "?") end
  if utf8.len(text) <= size then return text end
  return text:sub(1, utf8.offset(text, size - 2) - 1) .. "..."
end

-- Calls the function of REAPER for an effect of a track, such as
-- TrackFX_GetParamName, or the same one for an effect of an item.
local function call(effect, name, ...)
  return reaper[effect.api .. name](effect.owner, effect.index, ...)
end

-- Returns nil without a focused effect. An effect keeps the focus when the user
-- clicks this window, and loses it when its own window closes.
local function find_effect()
  local is_found, track_index, item_index, take_index, index = reaper.GetTouchedOrFocusedFX(1)
  if not is_found then return nil end
  local track = track_index < 0 and reaper.GetMasterTrack(0) or reaper.GetTrack(0, track_index)
  if item_index < 0 then return { api = "TrackFX_", owner = track, index = index } end
  local take = reaper.GetTake(reaper.GetTrackMediaItem(track, item_index), take_index)
  return { api = "TakeFX_", owner = take, index = index }
end

-- Returns the parameter on each number, and the numbers of each parameter as text.
local function read_mapping(ident, control)
  local parameters, numbers = {}, {}
  for number = 0, number_count - 1 do
    local parameter = reaper.MCULive_GetFXMapping(ident, control, number)
    if parameter >= 0 then
      parameters[number] = parameter
      numbers[parameter] = (numbers[parameter] and numbers[parameter] .. " " or "") .. number + 1
    end
  end
  return { parameters = parameters, numbers = numbers }
end

-- Takes the parameter off its numbers, and puts it on the new one unless that is nil.
local function map(ident, control, parameter, new_number)
  for number = 0, number_count - 1 do
    if reaper.MCULive_GetFXMapping(ident, control, number) == parameter then
      reaper.MCULive_SetFXMapping(ident, control, number, -1)
    end
  end
  if new_number then reaper.MCULive_SetFXMapping(ident, control, new_number, parameter) end
end

local function clear_all(ident)
  for _, control in ipairs({ fader, vpot }) do
    for number = 0, number_count - 1 do
      if reaper.MCULive_GetFXMapping(ident, control, number) >= 0 then
        reaper.MCULive_SetFXMapping(ident, control, number, -1)
      end
    end
  end
end

-- The name of the parameter that is on a number, for a menu item. There, | starts
-- the next item, and & underlines a letter unless it is doubled.
local function menu_name(effect, parameter)
  if parameter >= call(effect, "GetNumParams") then
    return "parameter " .. parameter + 1 .. ", which the plug-in doesn't have"
  end
  local _, name = call(effect, "GetParamName", parameter, "")
  return (name:gsub("[|%c]", " "):gsub("&", "&&"))
end

local was_down = false -- the left mouse button

-- Asks for a number. The script waits here until the menu closes, and another
-- effect can have the focus then.
local function show_menu(effect, ident, control, parameter, mapping)
  local items = { (mapping.numbers[parameter] and "" or "#") .. "Clear", "" }
  for number = 0, number_count - 1 do
    local strip = number % strip_count
    if strip == 0 then items[#items + 1] = ">Page " .. number // strip_count + 1 end
    local mapped = mapping.parameters[number]
    items[#items + 1] = (strip == strip_count - 1 and "<" or "") .. (mapped == parameter and "!" or "") ..
                            number + 1 .. (mapped and "   " .. menu_name(effect, mapped) or "")
  end
  local choice = gfx.showmenu(table.concat(items, "|"))
  was_down = false -- so that the click that closes a menu can open the next one
  if choice == 1 then
    map(ident, control, parameter, nil)
  elseif choice > 1 then
    map(ident, control, parameter, choice - 2)
  end
end

local function draw(text, x, y, width, brightness)
  gfx.set(brightness)
  gfx.x, gfx.y = x, y
  gfx.drawstr(shorten(text, width // gfx.measurestr("0")), 0, x + width, y + row_height)
end

-- Draws a text that can be clicked. Returns whether the mouse is over it.
local function draw_button(text, x, y, width, brightness)
  local is_over = gfx.mouse_x >= x and gfx.mouse_x < x + width and gfx.mouse_y >= y and gfx.mouse_y < y + row_height
  if is_over then
    gfx.set(0.25)
    gfx.rect(x, y, width, row_height)
  end
  draw(text, x + 4, y + 2, width - 8, brightness)
  return is_over
end

local first_row = 0
local shown_ident
local grab -- where the mouse holds the scroll bar, from its top, or nil

-- Scrolls with the wheel or the scroll bar. Returns the top and the height of the
-- bar, or nil when all rows fit.
local function scroll(count, row_count, bar_x, is_click)
  local last = math.max(0, count - row_count)
  first_row = math.max(0, math.min(first_row - gfx.mouse_wheel / 120 * rows_per_notch, last))
  local height = math.max(row_height, (gfx.h - list_top) * row_count / count)
  local travel = gfx.h - list_top - height
  if last == 0 or travel <= 0 then
    grab = nil
    return nil
  end

  if is_click and gfx.mouse_x >= bar_x and gfx.mouse_y >= list_top then
    grab = gfx.mouse_y - list_top - first_row / last * travel
    if grab < 0 or grab >= height then grab = height / 2 end -- next to the bar, which goes to the mouse
  elseif gfx.mouse_cap & 1 == 0 then
    grab = nil
  end
  if grab then first_row = math.max(0, math.min((gfx.mouse_y - list_top - grab) / travel * last, last)) end
  return list_top + first_row / last * travel, height
end

local function show_parameters(effect, name, ident, is_click)
  if ident ~= shown_ident then shown_ident, first_row = ident, 0 end
  local count = call(effect, "GetNumParams")
  local row_count = (gfx.h - list_top) // row_height
  local char_width = gfx.measurestr("0")
  local bar_x = gfx.w - char_width
  local bar_y, bar_height = scroll(count, row_count, bar_x, is_click)
  if grab then is_click = false end

  local fader_x = math.max(gfx.w, 60 * char_width) - 10 * char_width -- a narrower window cuts the last columns
  local vpot_x = fader_x - 10 * char_width
  local value_x = vpot_x - 17 * char_width
  local name_x = 8 + 6 * char_width
  local mappings = { [fader] = read_mapping(ident, fader), [vpot] = read_mapping(ident, vpot) }

  local is_mapped = next(mappings[fader].numbers) or next(mappings[vpot].numbers)
  draw(name, 8, 8, vpot_x - 16, bright)
  local is_over_clear = draw_button("Clear all", fader_x - char_width, 6, 11 * char_width, is_mapped and bright or dim)
  draw("   #", 8, list_top - row_height, 5 * char_width, dim)
  draw("Parameter", name_x, list_top - row_height, value_x - name_x, dim)
  draw("Value", value_x, list_top - row_height, vpot_x - value_x, dim)
  draw("V-Pot", vpot_x + 4, list_top - row_height, 9 * char_width, dim)
  draw("Fader", fader_x + 4, list_top - row_height, 9 * char_width, dim)

  local clicked_parameter, clicked_control
  local first = math.floor(first_row)
  for parameter = first, math.min(first + row_count, count) - 1 do
    local y = list_top + (parameter - first) * row_height
    local _, parameter_name = call(effect, "GetParamName", parameter, "")
    local _, value = call(effect, "GetFormattedParamValue", parameter, "")
    draw(string.format("%4d", parameter + 1), 8, y + 2, 5 * char_width, dim)
    draw(parameter_name, name_x, y + 2, value_x - name_x - char_width, bright)
    draw(value, value_x, y + 2, vpot_x - value_x - char_width, bright)
    for control, x in pairs({ [fader] = fader_x, [vpot] = vpot_x }) do
      -- Without a mapping, a parameter is on its own number, if no other one is there.
      local numbers = mappings[control].numbers[parameter]
      local default = mappings[control].parameters[parameter] and "-" or "(" .. parameter + 1 .. ")"
      if draw_button(numbers or default, x, y, 9 * char_width, numbers and bright or dim) then
        clicked_parameter, clicked_control = parameter, control
      end
    end
  end

  if bar_y then
    gfx.set(0.15)
    gfx.rect(bar_x, list_top, char_width, gfx.h - list_top)
    gfx.set(grab and 0.7 or 0.45)
    gfx.rect(bar_x, bar_y, char_width, bar_height)
  end

  if is_click and is_over_clear then
    clear_all(ident)
  elseif is_click and clicked_parameter then
    gfx.x, gfx.y = gfx.mouse_x, gfx.mouse_y
    show_menu(effect, ident, clicked_control, clicked_parameter, mappings[clicked_control])
  end
end

-- Shows the parameters, or returns a message why it can't.
local function show(is_click)
  if not reaper.APIExists("MCULive_SetFXMapping") then
    return "The ReaMCULive extension is missing, or older than this script.\n" ..
           "Install the latest version and restart REAPER."
  end
  if not reaper.APIExists("GetTouchedOrFocusedFX") then return "This script needs REAPER 7 or later." end
  local effect = find_effect()
  if not effect then return "Click an effect in REAPER to see its parameters." end
  local _, name = call(effect, "GetNamedConfigParm", "fx_name", "")
  local _, ident = call(effect, "GetNamedConfigParm", "fx_ident", "")
  if ident == "" then return name .. "\n\nThis effect is offline or not installed, so its parameters are not known." end
  if reaper.MCULive_GetFXMapping(ident, fader, 0) == -2 then
    return name .. "\n\nThis EQ has its own layout in plug-in mode and can't be mapped."
  end
  show_parameters(effect, name, ident, is_click)
end

local _, _, section, command = reaper.get_action_context()

local function set_toggle_state(state)
  reaper.SetToggleCommandState(section, command, state)
  reaper.RefreshToolbar2(section, command)
end

local function run()
  if gfx.getchar() < 0 then return end -- the window was closed
  local is_down = gfx.mouse_cap & 1 ~= 0
  local is_click = is_down and not was_down
  was_down = is_down
  local message = show(is_click)
  if message then
    gfx.set(bright)
    gfx.x, gfx.y = 8, 8
    gfx.drawstr(message)
  end
  gfx.mouse_wheel = 0
  gfx.update()
  reaper.defer(run)
end

-- REAPER 7: run the script again to stop it, without a question
if reaper.set_action_options then reaper.set_action_options(1) end

gfx.init("MCU Live FX Mapping", 640, list_top + 20 * row_height)
gfx.setfont(1, "Courier New", 16)
set_toggle_state(1)
reaper.atexit(function() set_toggle_state(0) end)
run()
