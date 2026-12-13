--!strict
-- A yard where parts decide what they touch, how it feels and who hears of it.
--
-- Five stations run at once, and a scoreboard counts what each one reports:
--
--   * the belt: a still part whose surface moves, so crates ride along it
--   * the hazard: a glowing slab across the belt that pushes nothing and burns
--     what passes through it until it leaves
--   * the launcher: balls that start inside the launcher and fly out, because
--     the two were told not to collide, then hit a target that reports how hard
--   * the grate: a platform that lets green balls up and holds them when they
--     come down, and stops red ones from below
--   * the scanner: one batch of rays, one of balls and one of overlaps over the
--     whole yard, drawn as a small relief of what they found
--
-- Features exercised: `PhysicsService` surfaces, contact rules, pair exclusions,
-- contact events and query pass-through, `Touched` and `TouchEnded`,
-- `RaycastBatch`, `SpherecastBatch`, `OverlapSphereBatch` and `RaycastParams`.
--
-- Run it:
--
--     client --script ContactRules.luau
--     SCENE=ContactRules.luau scripts/demos/run-local-server.sh

local Lighting = game:GetService("Lighting")
local PhysicsService = game:GetService("PhysicsService")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 14
Lighting.Brightness = 2
Lighting.Ambient = Color3.fromRGB(44, 48, 56)
Lighting.OutdoorAmbient = Color3.fromRGB(80, 88, 104)

local sky = Instance.new("SkyboxCompute")
sky.Name = "YardSky"
sky.Seed = 5
sky.ZenithColor = Color3.fromRGB(60, 120, 210)
sky.HorizonColor = Color3.fromRGB(170, 195, 225)
sky.Parent = Lighting

-- --- what things feel like ---------------------------------------------------

local BELT_SPEED = 4

-- The belt stands still and its surface does not. What lies on it is dragged to
-- this speed by friction, along the belt's own X axis.
PhysicsService:SetSurface("Belt", { Friction = 1, SurfaceVelocity = Vector3.new(BELT_SPEED, 0, 0) })

-- Balls roll to a stop on the yard. The larger of the two resistances counts.
PhysicsService:SetSurface("Yard", {
	Friction = 0.7,
	RollingResistance = 0.06,
	RollingResistanceCombine = "Maximum",
})

-- A lively ball. `Maximum` lets it bounce off anything it meets.
PhysicsService:SetSurface("Rubber", { Friction = 0.6, Restitution = 0.5, RestitutionCombine = "Maximum" })

-- Passes up through the grate and lands on it.
PhysicsService:SetSurface("Climber", { Friction = 0.8 })
PhysicsService:SetContactRule({ First = "Climber", Second = "Grate", OneWay = true })

-- --- the yard ----------------------------------------------------------------

local function Block(name: string, size: Vector3, at: Vector3, colour: Color3, surface: string?): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = at
	part.Color = colour
	if surface ~= nil then
		part.SurfaceName = surface
	end
	part.Parent = workspace
	return part
end

Block("Yard", Vector3.new(60, 2, 50), Vector3.new(0, -1, 0), Color3.fromRGB(66, 72, 82), "Yard")

local scoreboard = Block("Scoreboard", Vector3.new(16, 9, 0.6), Vector3.new(0, 9, -22), Color3.fromRGB(16, 18, 22))
Block("ScoreboardPost", Vector3.new(1, 4.5, 0.6), Vector3.new(0, 2.25, -22), Color3.fromRGB(60, 62, 70))

local function Count(name: string): IntValue
	local value = Instance.new("IntValue")
	value.Name = name
	value.Parent = scoreboard
	return value
end

local delivered = Count("Delivered")
local burning = Count("Burning")
local burned = Count("Burned")
local shots = Count("Shots")
local hits = Count("Hits")
local climbed = Count("Climbed")
local blocked = Count("Blocked")
local rayHits = Count("RayHits")
local ballHits = Count("BallHits")
local occupied = Count("Occupied")
local hardest = Instance.new("NumberValue")
hardest.Name = "HardestHit"
hardest.Parent = scoreboard

local board = Instance.new("SurfaceGui")
board.Name = "ScoreSurface"
board.Adornee = scoreboard
board.Face = Enum.NormalId.Back
board.SizingMode = Enum.SurfaceSizingMode.PixelsPerStud
board.PixelsPerStud = 24
board.Parent = scoreboard

local boardText = Instance.new("TextLabel")
boardText.Name = "ScoreText"
boardText.Size = UDim2.new(1, 0, 1, 0)
boardText.BackgroundTransparency = 1
boardText.TextColor3 = Color3.new(1, 1, 1)
boardText.TextSize = 30
boardText.Parent = board

-- Everything that moves, oldest first, so the yard stays bounded.
type Moving = { Part: Part, Dies: number }
local moving: { Moving } = {}
local elapsed = 0

local function Loose(name: string, size: number, at: Vector3, colour: Color3, surface: string?, seconds: number): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = false
	part.Size = Vector3.new(size, size, size)
	part.Position = at
	part.Color = colour
	if surface ~= nil then
		part.SurfaceName = surface
	end
	part.Parent = workspace
	table.insert(moving, { Part = part, Dies = elapsed + seconds })
	return part
end

-- --- the belt and the hazard -------------------------------------------------

local CRATE_COLOUR = Color3.fromRGB(190, 140, 80)
local BURNING_COLOUR = Color3.fromRGB(255, 70, 20)
local CHARRED_COLOUR = Color3.fromRGB(60, 52, 48)

Block("Belt", Vector3.new(24, 1, 4), Vector3.new(0, 1.5, 0), Color3.fromRGB(38, 40, 46), "Belt")

-- `CanCollide = false` makes a trigger: contacts are reported and push nothing.
local hazard = Block("Hazard", Vector3.new(3, 3, 4), Vector3.new(0, 3.5, 0), BURNING_COLOUR)
hazard.CanCollide = false
hazard.Transparency = 0.6

hazard.Touched:Connect(function(other: Instance)
	if other.Name == "Crate" then
		(other :: Part).Color = BURNING_COLOUR
		burning.Value += 1
		burned.Value += 1
	end
end)

-- Fires once for every `Touched`, also when the crate was destroyed inside.
hazard.TouchEnded:Connect(function(other: Instance)
	if other.Name == "Crate" then
		burning.Value -= 1
		if other.Parent ~= nil then
			(other :: Part).Color = CHARRED_COLOUR
		end
	end
end)

-- The far end of the belt: a crate that arrives here was carried, not thrown.
local gate = Block("Gate", Vector3.new(0.5, 3, 4), Vector3.new(11.5, 3.5, 0), Color3.fromRGB(80, 220, 140))
gate.CanCollide = false
gate.Transparency = 0.7
gate.Touched:Connect(function(other: Instance)
	if other.Name == "Crate" then
		delivered.Value += 1
	end
end)

-- --- the launcher and its target ---------------------------------------------

local launcher = Block("Launcher", Vector3.new(4, 3, 3), Vector3.new(-18, 2.5, 12), Color3.fromRGB(70, 110, 190))
-- `target` and `grate` are typed as `Instance`, which is what a contact names.
local TARGET_AT = Vector3.new(14, 3.5, 12)
local target: Instance = Block("Target", Vector3.new(1, 7, 7), TARGET_AT, Color3.fromRGB(230, 230, 235))

-- Only pushes past ten newton seconds are worth a report.
PhysicsService:SetContactEvents(target, { ImpulseThreshold = 10 })

local dent = Block("Dent", Vector3.new(0.2, 0.8, 0.8), TARGET_AT, Color3.fromRGB(230, 60, 60))
dent.CanCollide = false

PhysicsService.ContactImpact:Connect(function(contact)
	if contact.Part0 ~= target and contact.Part1 ~= target then
		return
	end
	hits.Value += 1
	hardest.Value = math.max(hardest.Value, contact.NormalImpulse or 0)
	if contact.Position ~= nil then
		dent.Position = contact.Position
	end
end)

local function Shoot()
	-- The ball starts inside the launcher. Every other ball still hits it.
	local shot = Loose("Shot", 1.2, launcher.Position, Color3.fromRGB(250, 210, 70), "Rubber", 6)
	shot.Shape = Enum.PartType.Ball
	PhysicsService:SetPartsCollidable(launcher, shot, false)
	shot:SetLinearVelocity(Vector3.new(34, 5, 0))
	shots.Value += 1
end

-- --- the grate ---------------------------------------------------------------

local GRATE_TOP = 5.25
local grate: Instance = Block("Grate", Vector3.new(9, 0.5, 5), Vector3.new(-12, GRATE_TOP - 0.25, -12), Color3.fromRGB(150, 155, 165), "Grate")

PhysicsService.ContactBegan:Connect(function(contact)
	local other = if contact.Part0 == grate then contact.Part1 elseif contact.Part1 == grate then contact.Part0 else nil
	if other == nil then
		return
	end
	if other.Name == "Climber" then
		climbed.Value += 1
	elseif other.Name == "Blocked" then
		blocked.Value += 1
	end
end)

-- Enough speed to rise two and a half metres above the grate.
local function Jump()
	local speed = math.sqrt(2 * workspace.Gravity * (GRATE_TOP + 1.5))
	for _, ball in {
		{ Name = "Climber", X = -14, Surface = "Climber", Colour = Color3.fromRGB(90, 220, 120) },
		{ Name = "Blocked", X = -10, Surface = "Rubber", Colour = Color3.fromRGB(230, 80, 80) },
	} do
		local part = Loose(ball.Name, 1, Vector3.new(ball.X, 1, -12), ball.Colour, ball.Surface, 3.5)
		part.Shape = Enum.PartType.Ball
		part:SetLinearVelocity(Vector3.new(0, speed, 0))
	end
end

-- --- the scanner -------------------------------------------------------------

-- A glass roof over part of the yard. A camera sees through it, and so does a
-- query that says it is for a camera.
local roof = Block("Roof", Vector3.new(26, 0.3, 14), Vector3.new(0, 11, 0), Color3.fromRGB(150, 200, 255))
roof.Transparency = 0.8
PhysicsService:SetQueryPassThrough(roof, { Camera = true })

local relief = Instance.new("Folder")
relief.Name = "Relief"
relief.Parent = workspace

local COLUMNS, ROWS = 32, 24
local SCAN_HEIGHT = 20
local CELL = 1.5
local RELIEF_AT = Vector3.new(20, 0, -14)

local origins = table.create(COLUMNS * ROWS) :: { Vector3 }
local downs = table.create(COLUMNS * ROWS) :: { Vector3 }
local low = table.create(COLUMNS * ROWS) :: { Vector3 }
local tiles = table.create(COLUMNS * ROWS) :: { Part }
for row = 1, ROWS do
	for column = 1, COLUMNS do
		local x, z = (column - (COLUMNS + 1) / 2) * CELL, (row - (ROWS + 1) / 2) * CELL
		table.insert(origins, Vector3.new(x, SCAN_HEIGHT, z))
		table.insert(downs, Vector3.new(0, -SCAN_HEIGHT - 1, 0))
		table.insert(low, Vector3.new(x, 1.2, z))
		local tile = Instance.new("Part")
		tile.Name = "Tile"
		tile.Anchored = true
		tile.CanCollide = false
		tile.Size = Vector3.new(0.3, 0.1, 0.3)
		tile.Position = RELIEF_AT + Vector3.new(x * 0.2, 0.2, z * 0.2)
		tile.Parent = relief
		table.insert(tiles, tile)
	end
end

-- Solid parts only, through the glass, and never the relief itself.
local scan = RaycastParams.new()
scan.Triggers = "Exclude"
scan.Purpose = "Camera"
scan.FilterDescendantsInstances = { relief, scoreboard }
scan.MaxParts = 8

local function Scan()
	-- One call a batch, whatever its size. Every answer is the one a single
	-- `Raycast`, `Spherecast` or `OverlapSphere` gives.
	local rays = workspace:RaycastBatch(origins, downs, scan)
	local balls = workspace:SpherecastBatch(origins, CELL / 2, downs, scan)
	local near = workspace:OverlapSphereBatch(low, 1, scan)

	local raised, swept, full = 0, 0, 0
	for index, tile in tiles do
		local ray = rays[index]
		local height = if ray then ray.Position.Y else 0
		if height > 0.1 then
			raised += 1
		end
		local ball = balls[index]
		if ball and ball.Position.Y > 0.1 then
			swept += 1
		end
		if #near[index] > 0 then
			full += 1
		end
		tile.Size = Vector3.new(0.3, 0.1 + height * 0.2, 0.3)
		tile.Position = Vector3.new(tile.Position.X, 0.05 + height * 0.1, tile.Position.Z)
		tile.Color = Color3.new(0.2 + height * 0.1, 0.4 + height * 0.05, 0.7)
	end
	rayHits.Value = raised
	ballHits.Value = swept
	occupied.Value = full
end

-- --- the clock ---------------------------------------------------------------

type Every = { Seconds: number, Left: number, Run: () -> () }
local schedule: { Every } = {
	{
		Seconds = 2,
		Left = 0,
		Run = function()
			Loose("Crate", 1.4, Vector3.new(-10.5, 3, 0), CRATE_COLOUR, nil, 9)
		end,
	},
	{ Seconds = 1.5, Left = 0.5, Run = Shoot },
	{ Seconds = 4, Left = 0.25, Run = Jump },
	{ Seconds = 0.25, Left = 0.25, Run = Scan },
}

RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += deltaTime
	for index = #moving, 1, -1 do
		if moving[index].Dies <= elapsed then
			moving[index].Part:Destroy()
			table.remove(moving, index)
		end
	end
	for _, every in schedule do
		every.Left -= deltaTime
		if every.Left <= 0 then
			every.Left += every.Seconds
			every.Run()
		end
	end
	boardText.Text = `BELT {delivered.Value} delivered, {burned.Value} burned`
		.. `\nTARGET {hits.Value} of {shots.Value}, hardest {string.format("%.0f", hardest.Value)} Ns`
		.. `\nGRATE {climbed.Value} up, {blocked.Value} stopped`
		.. `\nSCAN {rayHits.Value} of {#origins} rays above ground`
end)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "YardCamera")
eye:SetAttribute("FieldOfView", 60)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(2, 20, 36), Vector3.new(0, 3, -2)))
