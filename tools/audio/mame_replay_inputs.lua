-- MAME 0.289 gauntdl: replay a GDL_INPUT_REPLAY_V1 timeline (player 1 only)
-- relative to the game-entry moment, and log the game state once per second.
-- Environment:
--   GDL_REPLAY  path of the .inputs file (cycles at 250 MHz = 1 s)
--   GDL_STATELOG output CSV: mame_seconds,since_entry,g_gameState,frame_counter
-- Game entry = first frame on which physical word 0x0000000C == 0x001598AC
-- (the same game-ELF test the launch capture uses, tools/mame_capture_launch.lua).
local m = manager.machine
local space = m.devices[":maincpu"].spaces["program"]
local events = {}
for line in io.lines(os.getenv("GDL_REPLAY")) do
  local c, p, b = line:match("^%s*(%d+)%s+(%d+)%s+(%d+)")
  if c and tonumber(p) == 1 then events[#events + 1] = {tonumber(c) / 250000000.0, tonumber(b)} end
end
local names = {[1] = "P1 Up", [2] = "P1 Down", [4] = "P1 Left", [8] = "P1 Right",
  [16] = "P1 Fight", [32] = "P1 Magic", [64] = "P1 Turbo", [128] = "1 Player Start", [256] = "Coin 1"}
local fields = {}
for _, port in pairs(m.ioport.ports) do
  for fname, f in pairs(port.fields) do
    for bit, want in pairs(names) do if fname == want then fields[bit] = f end end
  end
end
local log = assert(io.open(os.getenv("GDL_STATELOG"), "w"))
for bit, want in pairs(names) do log:write(string.format("# field %s %s\n", want, fields[bit] and "found" or "MISSING")) end
log:write("mame_s,entry_s,state,frame,adj4A_volume\n")
-- Operator adjustment reader, a transcription of the game's FUN_800caf68
-- (descriptor table at 0x8013DF68, packed CMOS image at 0x8020D7C0).
-- Adjustment 0x4A = volume: low byte game volume 0..255, high byte attract volume.
local function rd8(a) return space:read_u8(a & 0x1fffffff) end
local function adjustment(n)
  local d = space:read_u32((0x8013DF68 + 4 * n) & 0x1fffffff)
  local u4 = (d >> 14) & 7
  local u5 = u4 + 1
  local u2 = ((d >> 5) & 0x1ff) + u5
  local i3 = u2 >> 1
  if (u2 & 1) == 0 then u2 = 0 else u2 = rd8(0x8020D7C0 + i3) & 0xf; u5 = u4 end
  while u5 ~= 0 do
    if u5 == 1 then u2 = (u2 << 4) | (rd8(0x8020D7BF + i3) >> 4); break end
    u2 = (u2 << 8) | rd8(0x8020D7BF + i3); i3 = i3 - 1; u5 = u5 - 2
  end
  if (d & 0x1f) ~= 0 then u2 = (u2 << 8) | rd8(0x8020D847 + (d & 0x1f)) end
  return u2
end
local entry, nexti, held, lastsec = nil, 1, 0, -1
local function apply(mask)
  for bit, f in pairs(fields) do f:set_value((mask & bit) ~= 0 and 1 or 0) end
end
GDL_FRAME_SUB = emu.add_machine_frame_notifier(function()  -- handle kept global: an unreferenced subscription is collected
  local now = m.time:as_double()
  if not entry and space:read_u32(0x0000000C) == 0x001598AC then
    entry = now; log:write(string.format("# entry at %.4f\n", now))
  end
  if entry then
    local rel = now - entry
    while nexti <= #events and events[nexti][1] <= rel do held = events[nexti][2]; nexti = nexti + 1 end
    apply(held)
  end
  local s = math.floor(now)
  if s ~= lastsec then
    lastsec = s
    log:write(string.format("%d,%.3f,0x%X,%d,0x%X\n", s, entry and (now - entry) or -1,
      space:read_u32(0x0021CC00), space:read_u32(0x0021CC18), adjustment(0x4A)))
    log:flush()
  end
end)
