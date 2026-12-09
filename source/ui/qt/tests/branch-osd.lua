-- A branch's screenshot with what the window draws over the picture (issue
-- 766), for branch-osd.py, which runs the window twice. The frame counter is
-- shown in cyan (Config > Messages' colour) and a script writes magenta text
-- with gui.text every frame; TAStudio is open, a branch is made, and its
-- picture is shown as when the pointer is over the branch. The window is
-- shot with that picture open when the run ends.
--   BRANCH_OSD=on: TAStudio Settings' "branch screenshots show the OSD" on
--   BRANCH_OSD=off: off, as it is at first
chimera.customize.neverAskSave = true
local function say(t) io.stderr:write("branch osd: " .. t .. "\n") end
local function draw() gui.text(8, 40, "MMMMMM", 0xFFFF00FF) end
chimera.messages.messagesColor = "#FF00FFFF"
chimera.session.showFrameCounter = true
chimera.branches.previewWithOsd = os.getenv("BRANCH_OSD") == "on"
client.opentasstudio()
for _ = 1, 30 do
	draw()
	emu.frameadvance()
end
chimera.branches.create("")
for _ = 1, 600 do
	if chimera.branches.made >= 1 then break end
	draw()
	emu.frameadvance()
end
-- the window's picture comes a frame or so after the branch is made
for _ = 1, 10 do
	draw()
	emu.frameadvance()
end
local shown = chimera.branches.preview(0)
say(string.format("option %s, %d branch made, its picture shown: %s, %dx%d", tostring(chimera.branches.previewWithOsd),
	chimera.branches.made, tostring(shown), chimera.branches.previewWidth, chimera.branches.previewHeight))
while true do
	draw()
	emu.frameadvance()
end
