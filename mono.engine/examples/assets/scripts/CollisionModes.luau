--!strict
-- Three ranges side by side, one for each `CollisionDetection`, with the same
-- shots fired into each.
--
-- Every second each range throws a small ball, a spinning plank or a can at a
-- pane ten centimetres thick, at 300 metres a second. That is five metres a
-- step, so no pose on the way ever touches the pane.
--
--   * Discrete looks only at where a step ends: the shots are through the pane
--   * Swept finds the pane on the way, stops the shot there, and bounces it in
--     the step after. That is all most things need; one that tumbles as fast as
--     the plank after its bounce can still slip past the next wall it touches
--   * Continuous bounces it there and then, and it flies on for the rest of the
--     step
--
-- In front of each pane a ball rallies along the ground between two walls and
-- crosses the gap twice a step. Discrete loses it at once, Swept spends a step
-- at every wall, and Continuous keeps the beat. Under both the ball stays on
-- the ground: a wall turning it back neither lifts it nor sinks it.
--
-- Features exercised: `BasePart.CollisionDetection`, `PhysicsService` surfaces.
--
-- Run it:
--
--     client --script CollisionModes.luau
--     SCENE=CollisionModes.luau scripts/demos/run-local-server.sh

local Lighting = game:GetService("Lighting")
local PhysicsService = game:GetService("PhysicsService")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 14
Lighting.Brightness = 2
Lighting.Ambient = Color3.fromRGB(44, 48, 56)
Lighting.OutdoorAmbient = Color3.fromRGB(80, 88, 104)

-- Nothing rubs and nothing is lost at a bounce, so what a shot does after the
-- pane is the mode's doing.
PhysicsService:SetSurface("Lossless", {
	Friction = 0,
	FrictionCombine = "Minimum",
	Restitution = 1,
	RestitutionCombine = "Maximum",
})
PhysicsService:SetSurface("Slick", { Friction = 0, FrictionCombine = "Minimum" })

local SHOT_SPEED = 300
local RALLY_SPEED = 240
-- A shot is judged after its first bounce, before a ricochet off the ground can
-- bring it back.
local SHOT_SECONDS = 0.16
local PANE_Z = -6
local GUN_Z = 22
local RALLY_Z = 2
local RALLY_HALF = 1.25
-- The rally ball's radius: the height it rolls at.
local RALLY_Y = 0.2
-- Off the ground by more than this, the rally is lost.
local RALLY_LIFT = 0.05

local function Block(name: string, parent: Instance, size: Vector3, at: Vector3, colour: Color3, surface: string?): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = at
	part.Color = colour
	if surface ~= nil then
		part.SurfaceName = surface
	end
	part.Parent = parent
	return part
end

Block("Ground", workspace, Vector3.new(60, 2, 80), Vector3.new(0, -1, 0), Color3.fromRGB(52, 56, 64), "Slick")

type Range = {
	Mode: Enum.CollisionDetection,
	X: number,
	Folder: Folder,
	Rally: Part,
	Text: TextLabel,
	-- What became of the shots, and whether the rally is still on.
	Through: IntValue,
	Held: IntValue,
	Rallying: BoolValue,
}

type Shot = { Part: Part, Range: Range, Passed: boolean, Dies: number }

local function BuildRange(mode: Enum.CollisionDetection, x: number, colour: Color3): Range
	local folder = Instance.new("Folder")
	folder.Name = mode.Name
	folder.Parent = workspace

	local pane = Block("Pane", folder, Vector3.new(10, 8, 0.1), Vector3.new(x, 4, PANE_Z), colour, "Lossless")
	pane.Transparency = 0.5
	-- Low enough that a shot coming back flies over it.
	Block("Gun", folder, Vector3.new(1.4, 1.4, 3), Vector3.new(x, 1.5, GUN_Z), Color3.fromRGB(70, 76, 88))
	for _, side in { -1, 1 } do
		local at = Vector3.new(x - 3.5 + side * RALLY_HALF, 0.5, RALLY_Z)
		Block("Wall", folder, Vector3.new(0.1, 1, 2), at, colour, "Lossless")
	end

	local rally = Instance.new("Part")
	rally.Name = "Rally"
	rally.Shape = Enum.PartType.Ball
	rally.Size = Vector3.new(0.4, 0.4, 0.4)
	rally.Position = Vector3.new(x - 3.5, RALLY_Y, RALLY_Z)
	rally.Color = Color3.fromRGB(250, 210, 70)
	rally.SurfaceName = "Lossless"
	rally.CollisionDetection = mode
	rally.Anchored = false
	rally.Parent = folder

	local board = Block("Board", folder, Vector3.new(10, 3.4, 0.2), Vector3.new(x, 10.5, PANE_Z), Color3.fromRGB(0, 0, 0))
	local surface = Instance.new("SurfaceGui")
	surface.Name = "BoardSurface"
	surface.Adornee = board
	surface.Face = Enum.NormalId.Back
	surface.SizingMode = Enum.SurfaceSizingMode.PixelsPerStud
	surface.PixelsPerStud = 24
	surface.Parent = board
	local text = Instance.new("TextLabel")
	text.Name = "BoardText"
	text.Size = UDim2.new(1, 0, 1, 0)
	text.BackgroundTransparency = 1
	text.TextColor3 = Color3.new(1, 1, 1)
	text.TextSize = 26
	text.Parent = surface

	local function Value(class: string, name: string): any
		local value: any = Instance.new(class :: any)
		value.Name = name
		value.Parent = folder
		return value
	end
	local rallying: BoolValue = Value("BoolValue", "Rallying")
	rallying.Value = true
	return {
		Mode = mode,
		X = x,
		Folder = folder,
		Rally = rally,
		Text = text,
		Through = Value("IntValue", "Through"),
		Held = Value("IntValue", "Held"),
		Rallying = rallying,
	}
end

local ranges: { Range } = {
	BuildRange(Enum.CollisionDetection.Discrete, -16, Color3.fromRGB(230, 90, 80)),
	BuildRange(Enum.CollisionDetection.Swept, 0, Color3.fromRGB(90, 150, 240)),
	BuildRange(Enum.CollisionDetection.Continuous, 16, Color3.fromRGB(90, 220, 130)),
}

-- --- the shots ---------------------------------------------------------------

type Kind = { Name: string, Shape: Enum.PartType, Size: Vector3, Spin: Vector3 }
local kinds: { Kind } = {
	{ Name = "Ball", Shape = Enum.PartType.Ball, Size = Vector3.new(0.5, 0.5, 0.5), Spin = Vector3.zero },
	{ Name = "Plank", Shape = Enum.PartType.Block, Size = Vector3.new(1.6, 0.08, 0.5), Spin = Vector3.new(15, 8, 40) },
	{ Name = "Can", Shape = Enum.PartType.Cylinder, Size = Vector3.new(0.8, 0.5, 0.5), Spin = Vector3.new(0, 30, 0) },
}

local shots: { Shot } = {}
local elapsed = 0
local fired = 0

local function Fire()
	local kind = kinds[fired % #kinds + 1]
	fired += 1
	for _, range in ranges do
		local part = Instance.new("Part")
		part.Name = kind.Name
		part.Shape = kind.Shape
		part.Size = kind.Size
		part.Position = Vector3.new(range.X, 3.5, GUN_Z)
		part.Color = Color3.fromRGB(235, 235, 240)
		part.SurfaceName = "Lossless"
		part.CollisionDetection = range.Mode
		part.Anchored = false
		part.Parent = range.Folder
		part:SetLinearVelocity(Vector3.new(0, 0, -SHOT_SPEED))
		part:SetAngularVelocity(kind.Spin)
		table.insert(shots, { Part = part, Range = range, Passed = false, Dies = elapsed + SHOT_SECONDS })
	end
end

-- The rallies are served once the walls stand in the physics world: a world's
-- first step has nothing yet to check a fast body against.
local served = false

local untilShot = 0.5
RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += deltaTime
	if not served and elapsed > 0.25 then
		served = true
		for _, range in ranges do
			range.Rally:SetLinearVelocity(Vector3.new(RALLY_SPEED, 0, 0))
		end
	end
	for index = #shots, 1, -1 do
		local shot = shots[index]
		shot.Passed = shot.Passed or shot.Part.Position.Z < PANE_Z
		if shot.Dies <= elapsed then
			local count = if shot.Passed then shot.Range.Through else shot.Range.Held
			count.Value += 1
			shot.Part:Destroy()
			table.remove(shots, index)
		end
	end
	untilShot -= deltaTime
	if untilShot <= 0 then
		untilShot += 1
		Fire()
	end
	for _, range in ranges do
		local at = range.Rally.Position
		local out = math.abs(at.X - (range.X - 3.5)) > RALLY_HALF or math.abs(at.Y - RALLY_Y) > RALLY_LIFT
		if range.Rallying.Value and out then
			range.Rallying.Value = false
		end
		range.Text.Text = `{range.Mode.Name}`
			.. `\n{range.Through.Value} through, {range.Held.Value} held`
			.. `\nrally {if range.Rallying.Value then "on" else "lost"}`
	end
end)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "RangeCamera")
eye:SetAttribute("FieldOfView", 38)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 17, 34), Vector3.new(0, 4.5, -4)))
