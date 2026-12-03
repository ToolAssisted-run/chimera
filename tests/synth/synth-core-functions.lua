-- Level B: a core's own Lua functions (issue 711, user-decided 2026-12-02).
--
-- The synthetic core's package declares seven functions (waterbox.config,
-- "luaFunctions"), and the core answers them through miniBox's kit
-- (package-box/synth_wbx.c). Chimera knows none of them: a script finds
-- them in the core table.
--
-- mode=calls: their names; one value of every type given and returned;
-- read_stirred reading what memory's "Bus" domain reads; nil past the end;
-- a refusal in the package's words; a call part way through a frame refused;
-- set_ram's write seen in memory.
-- mode=hang: hang never comes back. With the time limit low, the call is
-- stopped and the script told why; the run then ends with the core stopped.
--
-- Job description is read from the file named by the CHIMERA_JOB env var:
--   meta=<path for result metadata>
--   mode=calls | hang

local function writeAll(path, data)
	local f = assert(io.open(path, "wb"))
	f:write(data)
	f:close()
end

local metaPath, mode
local finished = false
local function finish(status, detail)
	if finished then return end
	finished = true
	if metaPath then
		writeAll(metaPath, "status=" .. status .. "\ndetail=" .. (detail or "") .. "\n")
	end
	client.exit()
end

local jobPath = os.getenv("CHIMERA_JOB")
if jobPath == nil then error("CHIMERA_JOB env var not set") end
for line in io.lines(jobPath) do
	local k, v = line:match("^([^=]+)=(.*)$")
	if k == "meta" then metaPath = v end
	if k == "mode" then mode = v end
end

local function check(ok, detail)
	if not ok then finish("FAIL", detail) end
	return ok
end

if mode == "hang" then
	writeAll(metaPath, "status=CALLING\ndetail=hang was called and did not come back\n")
	local ok, why = pcall(core.hang)
	if check(not ok and tostring(why):find("did not finish hang", 1, true) ~= nil,
		"hang came back, or was stopped with another reason: " .. tostring(why)) then
		finish("OK", tostring(why))
	end
	return
end

-- the names, in order
local names = {}
for n in pairs(core) do names[#names + 1] = n end
check(table.concat(names, ",") == "bad_answer,dirty_read,hang,mixed,read_stirred,refuse,set_ram",
	"the core table's functions were " .. table.concat(names, ","))
check(core.no_such_function == nil and type(core.mixed) == "function", "a name the core lacks was not nil, or one it has no function")

-- one value of each type, a whole number given as one
local twice, half, odd, text, bytes = core.mixed(5, "n=")
check(twice == 10 and math.type(twice) == "integer" and half == 2.5 and odd == true and text == "n=5"
	and bytes == "\5\0\0\255", "mixed(5, 'n=') gave " .. tostring(twice) .. ", " .. tostring(half) .. ", "
	.. tostring(odd) .. ", " .. tostring(text) .. ", " .. #tostring(bytes) .. " bytes")
check(select("#", core.mixed(2.0)) == 5, "mixed(2.0) did not give five values")

-- what it reads is what the domain reads, and nil past the bus's end
check(core.read_stirred(0x1000, 32) == memory.read_bytes_as_binary_string(0x1000, 32, "Bus"),
	"read_stirred did not read what the Bus domain reads")
check(core.read_stirred(0x30000 - 4, 8) == nil, "read_stirred past the end of the bus was not nil")

-- refused, in the package's words, with its argument
local ok, why = pcall(core.refuse, 7)
check(not ok and tostring(why):find("Refused, as asked, with 7", 1, true) ~= nil, "refuse(7) said " .. tostring(why))
ok, why = pcall(core.mixed, "five")
check(not ok and tostring(why):find("must be of type int", 1, true) ~= nil, "mixed('five') said " .. tostring(why))

-- part way through a frame, no core function is called (user-decided, 2026-12-02)
local inFrame, inFrameWhy = nil, nil
local id = event.on_bus_exec(function()
	if inFrame == nil then inFrame, inFrameWhy = pcall(core.mixed, 1) end
end, 0, "a core function inside the frame", "Code")
emu.frameadvance()
event.unregisterbyid(id)
check(inFrame == false and tostring(inFrameWhy):find("part way through a frame", 1, true) ~= nil,
	"a core function called inside a frame said " .. tostring(inFrame) .. ", " .. tostring(inFrameWhy))

-- a function that changes the machine: its write is in memory
local old = memory.read_bytes_as_binary_string(0xE00, 3, "RAM")
check(core.set_ram(0xE00, "\1\2\3") == old, "set_ram did not give back what was there")
check(memory.read_bytes_as_binary_string(0xE00, 3, "RAM") == "\1\2\3", "set_ram's bytes are not in RAM")
core.set_ram(0xE00, old)

finish("OK", "")
