--!strict
-- The client half of Rally.luau, which is nearly all of it: the road, the car and the views are made on this screen.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local libraries = assert(ReplicatedStorage:WaitForChild("RallyLibraries", 30), "the Rally libraries did not arrive")
local RallyDrive = assert(libraries:WaitForChild("RallyDrive", 30), "RallyDrive did not arrive")
local Show = (require :: any)(RallyDrive:WaitForChild("Show", 30))

local mode = script:GetAttribute("Drive")
Show.Start(libraries, {
	Mode = mode,
	At = script:GetAttribute("StartAt"),
	View = script:GetAttribute("StartView"),
	-- The demo's own driver is there to be measured.
	Log = mode ~= "player",
})
