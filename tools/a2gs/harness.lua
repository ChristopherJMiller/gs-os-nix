-- a2gs: MAME's side of the command channel (tools/a2gs/a2gs/proto.py).
--
-- MAME runs this with -autoboot_script. Each frame it looks for the next
-- command file, ctl/cmd.NNNNNN, in the directory A2GS_CTL names, runs it,
-- and answers into ctl/rsp.NNNNNN (written as .tmp, then renamed). A
-- command's arguments are hex-encoded, one a line. A failure is answered
-- `err`, never left without an answer.

local ctl = os.getenv("A2GS_CTL")
if not ctl then
  print("a2gs: A2GS_CTL is not set; the harness is idle")
  return
end

local machine = manager.machine
local space = machine.devices[":maincpu"].spaces["program"]
local next_seq = 1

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

local verbs = {}

function verbs.time()
  return ""
end

function verbs.peek(args)
  local addr, n = tonumber(args[1], 16), tonumber(args[2])
  if not addr or not n or n < 1 or n > 65536 then error("peek wants ADDR LEN") end
  local out = {}
  for i = 0, n - 1 do out[#out + 1] = string.format("%02X", space:read_u8(addr + i)) end
  return table.concat(out)
end

function verbs.poke(args)
  local addr, bytes = tonumber(args[1], 16), unhex(args[2])
  if not addr then error("poke wants ADDR HEX") end
  for i = 1, #bytes do space:write_u8(addr + i - 1, bytes:byte(i)) end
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
  answer(seq, ok, body)
end

a2gs_frame_sub = emu.add_machine_frame_notifier(poll)
print("a2gs: harness ready, commands in " .. ctl)
