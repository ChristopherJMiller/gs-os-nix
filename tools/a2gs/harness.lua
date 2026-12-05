-- a2gs: MAME's side of the command channel (tools/a2gs/a2gs/proto.py).
--
-- MAME runs this with -autoboot_script. Each frame it looks for the next
-- command file, ctl/cmd.NNNNNN, in the directory A2GS_CTL names, runs it,
-- and answers into ctl/rsp.NNNNNN (written as .tmp, then renamed). A
-- command's arguments are hex-encoded, one a line. A failure is answered
-- `err`, never left without an answer.
--
-- A verb answers at once, or returns a waiter: a function called once a
-- frame until it says it is done (keys held for some frames, posted text
-- typed, a save state written). No later command is read until it is.

local ctl = os.getenv("A2GS_CTL")
if not ctl then
  print("a2gs: A2GS_CTL is not set; the harness is idle")
  return
end

local machine = manager.machine
local space = machine.devices[":maincpu"].spaces["program"]
local next_seq = 1
local pending = nil            -- { seq = "NNNNNN", waiter = function }

local function unhex(s)
  return (s:gsub("%x%x", function(h) return string.char(tonumber(h, 16)) end))
end

local function read_cmd(path)
  local f = io.open(path, "rb")
  if not f then return nil end
  local raw = f:read("a")
  f:close()
  local lines = {}
  for line in raw:gmatch("([^\n]*)\n") do lines[#lines + 1] = line end
  local verb = table.remove(lines, 1)
  local args = {}
  for i, l in ipairs(lines) do args[i] = unhex(l) end
  return verb, args
end

-- The card's registers, $C0n0-$C0nF, in each bank the IIgs maps I/O into.
-- A save state cannot hold the card (its MAME device saves no state), so
-- once a program has touched it, `save` refuses. The harness's own peeks
-- and pokes do not count.
-- The watched slot is the card's, or with no card slot 4, where it would be
-- (session.mame_env): there the taps count the program's accesses and each
-- verb it writes to CMD ($C0n0), which `card` answers -- the card's work,
-- which `just a2gs-repl` holds to a2min's line by line, and with no card a
-- count of none (docs/superpowers/plans/2026-12-05-card-on-mame.md).
-- The taps live in a global, as the frame notifier does: MAME removes a tap
-- when Lua collects its object, and a local nothing refers to is collected
-- (measured: in a local, a program's hash on the card left `save` allowed).
local card_used = false
local harness_access = false
local accesses = 0
local verb_count = {}           -- opcode -> times written to CMD
local verb_order = {}           -- opcodes in order of first write
a2gs_card_taps = {}
local taps = a2gs_card_taps
local card_slot = tonumber(os.getenv("A2GS_CARD_SLOT") or "")
local watch = tonumber(os.getenv("A2GS_WATCH_SLOT") or "") or card_slot
if watch then
  local lo = 0xC080 + watch * 16
  for _, bank in ipairs({ 0x00, 0x01, 0xE0, 0xE1 }) do
    local a = bank * 0x10000 + lo
    local function used()
      if harness_access then return false end
      if card_slot then card_used = true end
      accesses = accesses + 1
      return true
    end
    taps[#taps + 1] = space:install_read_tap(a, a + 15, "a2gs-card-r" .. bank,
      function(offset, data, mask) used() end)
    taps[#taps + 1] = space:install_write_tap(a, a + 15, "a2gs-card-w" .. bank,
      function(offset, data, mask)
        if used() and offset & 0xF == 0 then
          local v = data & 0xFF
          if not verb_count[v] then verb_count[v] = 0; verb_order[#verb_order + 1] = v end
          verb_count[v] = verb_count[v] + 1
        end
      end)
  end
end

local function after_frames(n, body)
  return function()
    n = n - 1
    if n > 0 then return false end
    return true, true, body or ""
  end
end

local verbs = {}

function verbs.time()
  return ""
end

function verbs.peek(args)
  local addr, n = tonumber(args[1], 16), tonumber(args[2])
  if not addr or not n or n < 1 or n > 65536 then error("peek wants ADDR LEN", 0) end
  local out = {}
  harness_access = true
  for i = 0, n - 1 do out[#out + 1] = string.format("%02X", space:read_u8(addr + i)) end
  harness_access = false
  return table.concat(out)
end

function verbs.poke(args)
  local addr, bytes = tonumber(args[1], 16), unhex(args[2])
  if not addr then error("poke wants ADDR HEX", 0) end
  harness_access = true
  for i = 1, #bytes do space:write_u8(addr + i - 1, bytes:byte(i)) end
  harness_access = false
  return ""
end

function verbs.snap()
  machine.video:snapshot()
  return ""
end

function verbs.quit()
  machine:exit()
  return ""
end

-- The text pages (main $E00400, aux $E10400, 1,024 bytes each), then the
-- switches TEXT $C01A, 80COL $C01F, ALTCHAR $C01E, PAGE2 $C01C, NEWVIDEO $C029.
function verbs.screen()
  local out = {}
  harness_access = true
  for _, base in ipairs({ 0xE00400, 0xE10400 }) do
    for i = 0, 1023 do out[#out + 1] = string.char(space:read_u8(base + i)) end
  end
  for _, a in ipairs({ 0xE0C01A, 0xE0C01F, 0xE0C01E, 0xE0C01C, 0xE0C029 }) do
    out[#out + 1] = string.char(space:read_u8(a))
  end
  harness_access = false
  return table.concat(out)
end

-- Text through MAME's natural keyboard; answered once it is all typed.
function verbs.post(args)
  local nk = machine.natkeyboard
  nk:post(args[1])
  local settle = 3
  return function()
    if nk.is_posting then return false end
    settle = settle - 1
    if settle > 0 then return false end
    return true, true, ""
  end
end

local function field_of(name)
  local tag, fname = name:match("^([^\t]+)\t(.+)$")
  local port = tag and machine.ioport.ports[tag]
  local field = port and port.fields[fname]
  if not field then error("no input field " .. name:gsub("\t", " "), 0) end
  return field
end

-- press FRAMES FIELD...: press the fields in order, STAGGER frames apart (a
-- chord's modifiers must be down before its key: with all three of
-- Ctrl+OpenApple+Esc in one frame the IIgs saw Esc alone), hold them FRAMES
-- frames more, release them, and answer 8 frames later, so the next key
-- is a new press.
local STAGGER = 2
function verbs.press(args)
  local frames = tonumber(args[1])
  if not frames or frames < 1 or #args < 2 then error("press wants FRAMES FIELD...", 0) end
  local fields = {}
  for i = 2, #args do fields[#fields + 1] = field_of(args[i]) end
  local frame, down = 0, 0
  local release_at = (#fields - 1) * STAGGER + frames
  return function()
    while down < #fields and frame >= down * STAGGER do
      down = down + 1
      fields[down]:set_value(1)
    end
    frame = frame + 1
    if frame == release_at then
      for _, f in ipairs(fields) do f:clear_value() end
    end
    if frame < release_at + 8 then return false end
    return true, true, ""
  end
end

-- The ADB mouse (MAME's macadb.cpp). MAME reads each axis as an 8-bit value
-- and reports the change since its last poll, 7 bits signed: at most 63
-- counts a poll. A change of more than 128 it takes for a wrap, moving a
-- little the same way (255 -> 0 is -1, 0 -> 255 is +1). A report equal to
-- the one before it is dropped, so each step is held for HOLD frames, long
-- enough for a poll that sees no change between two steps. The axes are
-- set with set_value; at an end of 0-255 an axis turns over, and the count
-- that costs is owed to the next steps.
local mouse = nil
local function mouse_state()
  if mouse then return mouse end
  local function axis(tag, name)
    return { field = field_of(tag .. "\t" .. name), v = machine.ioport.ports[tag]:read() & 0xff }
  end
  mouse = { x = axis(":macadb:MOUSE1", "Mouse X"), y = axis(":macadb:MOUSE2", "Mouse Y"),
            button = field_of(":macadb:MOUSE0\tMouse Button 0") }
  return mouse
end

-- One step of at most `step` counts toward `remaining`; returns the counts
-- the IIgs will see.
local function axis_step(a, remaining, step)
  local s = math.max(-step, math.min(step, remaining))
  if s == 0 then return 0 end
  local nv = a.v + s
  if nv > 255 then
    if a.v == 255 then a.v = 0; a.field:set_value(0); return -1 end
    nv = 255
  elseif nv < 0 then
    if a.v == 0 then a.v = 255; a.field:set_value(255); return 1 end
    nv = 0
  end
  local moved = nv - a.v
  a.v = nv
  a.field:set_value(nv)
  return moved
end

-- mouse BUTTONS FRAMES HOLD [DX DY]...: the button down (BUTTONS bit 0) or
-- up from now on; then each move in turn, in steps of at most 63 counts,
-- one every HOLD frames; answer 8 frames after the last step has been held
-- and FRAMES frames have passed. mouse.py plans the moves.
local ADB_MAX = 63
function verbs.mouse(args)
  local buttons, frames, hold = tonumber(args[1]), tonumber(args[2]), tonumber(args[3])
  if not (buttons and frames and hold) or hold < 1 or #args % 2 == 0 then
    error("mouse wants BUTTONS FRAMES HOLD [DX DY]...", 0)
  end
  local moves = {}
  for i = 4, #args, 2 do
    local dx, dy = tonumber(args[i]), tonumber(args[i + 1])
    if not (dx and dy) then error("mouse: a move is two integers, not " .. args[i] .. " " .. args[i + 1], 0) end
    moves[#moves + 1] = { dx, dy }
  end
  local m = mouse_state()
  if buttons & 1 == 1 then m.button:set_value(1) else m.button:clear_value() end
  local frame, k, rx, ry, moved_at = 0, 0, 0, 0, 0
  return function()
    if frame % hold == 0 then
      while rx == 0 and ry == 0 and k < #moves do
        k = k + 1
        rx, ry = moves[k][1], moves[k][2]
      end
      if rx ~= 0 or ry ~= 0 then
        rx = rx - axis_step(m.x, rx, ADB_MAX)
        ry = ry - axis_step(m.y, ry, ADB_MAX)
        moved_at = frame
      end
    end
    frame = frame + 1
    if rx ~= 0 or ry ~= 0 or k < #moves then return false end
    if frame < math.max(frames, moved_at + hold) + 8 then return false end
    return true, true, ""
  end
end

function verbs.ports()
  local out = {}
  for tag, port in pairs(machine.ioport.ports) do
    for name, _ in pairs(port.fields) do out[#out + 1] = tag .. "\t" .. name end
  end
  table.sort(out)
  return "# MAME " .. emu.app_version() .. "\n" .. table.concat(out, "\n") .. "\n"
end

function verbs.card()
  local out = { "accesses " .. accesses }
  for _, v in ipairs(verb_order) do out[#out + 1] = string.format("%02x %d", v, verb_count[v]) end
  return table.concat(out, "\n") .. "\n"
end

function verbs.save(args)
  if card_used then error("card used since boot", 0) end
  machine:save(args[1])
  return after_frames(3)
end

function verbs.load(args)
  machine:load(args[1])
  card_used = false
  accesses, verb_count, verb_order = 0, {}, {}
  return after_frames(3)
end

local function answer(seq, ok, body)
  local tmp = string.format("%s/rsp.%s.tmp", ctl, seq)
  local f = assert(io.open(tmp, "wb"))
  local t = string.format("%.6f", machine.time:as_double())
  if ok then
    f:write("ok ", t, "\n", body)
  else
    f:write("err ", t, " ", (tostring(body):gsub("\n", " ")), "\n")
  end
  f:close()
  os.rename(tmp, string.format("%s/rsp.%s", ctl, seq))
end

local function poll()
  if pending then
    local okw, done, ok, body = pcall(pending.waiter)
    if not okw then
      answer(pending.seq, false, done)
      pending = nil
    elseif done then
      answer(pending.seq, ok, body)
      pending = nil
    else
      return
    end
  end
  local seq = string.format("%06d", next_seq)
  local path = string.format("%s/cmd.%s", ctl, seq)
  local verb, args = read_cmd(path)
  if not verb then return end
  os.remove(path)
  next_seq = next_seq + 1
  local fn = verbs[verb]
  if not fn then
    answer(seq, false, "unknown verb " .. verb)
    return
  end
  local ok, body = pcall(fn, args)
  if ok and type(body) == "function" then
    pending = { seq = seq, waiter = body }
  else
    answer(seq, ok, body)
  end
end

a2gs_frame_sub = emu.add_machine_frame_notifier(poll)
print("a2gs: harness ready, commands in " .. ctl)
