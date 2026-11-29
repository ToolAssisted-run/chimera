-- The window's size after a branch is loaded in a project opened again
-- (issue 688), for branch-window-size.py, which runs the window twice. The
-- synthetic core draws a 128x120 picture shown at its declared 256x240, and
-- View > Window Size sizes the window by that. A branch of a project opened
-- again shows the picture its state's note kept, which said the picture's
-- shape and not its size: the window followed the picture's own pixels, and
-- a core drawing at three times its size grew the window to three times
-- what Window Size said.
--   BRANCH_STEP=make: a branch made, the project saved as BRANCH_PROJECT
--   BRANCH_STEP=load: the branch loaded; 0 when the picture's area is as
--   large after the load as before it, 1 when not
chimera.customize.neverAskSave = true
local function idle(n) for _ = 1, n do emu.yield() end end
local function say(t) io.stderr:write("branch window size: " .. t .. "\n") end
if os.getenv("BRANCH_STEP") == "make" then
	for _ = 1, 20 do emu.frameadvance() end
	chimera.session.saveProject(os.getenv("BRANCH_PROJECT"))
	idle(30)
	chimera.branches.create("")
	for _ = 1, 600 do
		if chimera.branches.made >= 1 then break end
		emu.frameadvance()
	end
	for _ = 1, 10 do emu.frameadvance() end
	chimera.session.saveProject()
	idle(30)
	say(string.format("%d branch made, the project saved", chimera.branches.made))
	chimera.toolWindows.exit(chimera.branches.made >= 1 and 0 or 1)
	return
end
for _ = 1, 30 do emu.frameadvance() end
idle(30)
local before = {client.screenwidth(), client.screenheight()}
local listed = chimera.branches.count
if listed >= 1 then chimera.branches.load(0) end
-- the load and the window's resize to the picture it shows, with no frame run after it
idle(120)
local after = {client.screenwidth(), client.screenheight()}
say(string.format("%d branches, one loaded; the picture's area %dx%d before the load, %dx%d after it",
	listed, before[1], before[2], after[1], after[2]))
local ok = listed >= 1 and before[1] > 0 and after[1] == before[1] and after[2] == before[2]
chimera.toolWindows.exit(ok and 0 or 1)
