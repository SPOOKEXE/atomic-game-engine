--!strict
-- The Image Composer taken as far as it goes: eight image graphs, every flat node
-- kind, and one picture. No texture is loaded and no shader is written here; the nebula,
-- the planet, the fractal, the black hole, the rocks and the camera are all nodes.
--
--   nebula   a sky, smeared along its own flow field            painted once
--   giant    a gas planet's surface, carried down its wind      painted once
--   julia    a galaxy: z * z + c, one lookup node a step        live
--   lens     sky and galaxy as the hole bends them, the jets    live
--   hole     the disc, seen over, under and through the hole    live
--   world    the planet, its rings and its weather              live
--   belt     a thousand rocks circling the planet               live
--   finish   all of it in one frame, then the camera            live
--
-- A graph reads another through `imagegraph-instance://key#output`. The planet
-- turns once in three minutes and the belt goes round it in twelve.
--
-- This server half makes none of it. It hands out `ImageComposerScene`, which builds and moves
-- the graphs on each client, and says on `Workspace.ImageComposer` which scene it is and when:
--
-- | Attribute | What it is |
-- |---|---|
-- | `Speed` | scene seconds a second, and the one to change: at 60 the planet turns in three seconds |
-- | `Seed` | lays out the rocks of the belt; read when a player joins |
-- | `Start`, `From`, `Rate` | at server time `Start` the scene stood at `From`, and runs at `Rate` since |
--
-- Studio's Run, where nobody plays, shows an empty world.
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

-- The world is one picture with no ground, where a character would fall for ever.
game:GetService("Players").CharacterAutoLoads = false

local library = assert(script:FindFirstChild("ImageComposerScene"), "the scene's library is not mounted")
local Motion = (require :: any)(library:FindFirstChild("Motion"))
library:SetAttribute("Modules", #library:GetDescendants())
library.Parent = ReplicatedStorage

local scene = Instance.new("Folder")
scene.Name = "ImageComposer"
scene:SetAttribute("Speed", 1)
scene:SetAttribute("Seed", 11)

local clock = { Start = workspace:GetServerTimeNow(), From = 0, Rate = 1 }
local function Publish()
	scene:SetAttribute("Start", clock.Start)
	scene:SetAttribute("From", clock.From)
	scene:SetAttribute("Rate", clock.Rate)
end
Publish()
scene.Parent = workspace

-- A new speed starts a new stretch of the clock where the old one is now, so the scene goes on
-- from the same moment. Nothing is written while the speed stays.
RunService.Heartbeat:Connect(function()
	local speed = scene:GetAttribute("Speed")
	local rate = if typeof(speed) == "number" and speed == speed then speed else 1
	if rate == clock.Rate then
		return
	end
	local now = workspace:GetServerTimeNow()
	clock = { Start = now, From = Motion.At(clock, now), Rate = rate }
	Publish()
end)
