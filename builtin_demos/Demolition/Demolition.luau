--!strict
-- A yard of things that come apart, each for a different reason.
--
--   * the wall: a cannon knocks out the bricks its balls hit, and whatever those
--     held up falls too, while the rest stands
--   * the tower: a script cuts its foot away and the rest comes down in one block
--   * the shelf: crates pile up on it until it has carried too much for too long
--   * the lamp: it swings and grows heavier until its rope gives way
--
-- One authored part becomes a wall of welded bricks with `BakePieces`. Standing
-- bricks are anchored and cost the solver nothing. `DebrisLifetime`,
-- `MaximumDebris` and `SetDestructionLimits` bound what lies about afterwards.
-- Everything is built again every fifteen seconds.
--
-- Features exercised: `BreakGroup`, `BakePieces`, `BreakPiece`, `BreakImpulse`,
-- `BreakStress`, `Constraint.BreakForce`, and `PhysicsService`'s `PartStruck`,
-- `PartStressed`, `ConstraintBroke` and `SetDestructionLimits`.
--
-- Run it:
--
--     client --script Demolition.luau
--     SCENE=Demolition.luau scripts/demos/run-local-server.sh

local Lighting = game:GetService("Lighting")
local PhysicsService = game:GetService("PhysicsService")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 15
Lighting.Brightness = 2
Lighting.Ambient = Color3.fromRGB(44, 48, 56)
Lighting.OutdoorAmbient = Color3.fromRGB(80, 88, 104)

local sky = Instance.new("SkyboxCompute")
sky.Name = "YardSky"
sky.Seed = 9
sky.ZenithColor = Color3.fromRGB(60, 120, 210)
sky.HorizonColor = Color3.fromRGB(170, 195, 225)
sky.Parent = Lighting

-- No more than this many loose bricks in the world, whatever is knocked down.
PhysicsService:SetDestructionLimits({ PiecesPerTick = 128, FallenPieces = 300 })

local function Block(name: string, size: Vector3, at: Vector3, colour: Color3, parent: Instance?): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = at
	part.Color = colour
	part.Parent = parent or workspace
	return part
end

local yard = Block("Yard", Vector3.new(60, 2, 50), Vector3.new(0, -1, 0), Color3.fromRGB(66, 72, 82))
local scoreboard = Block("Scoreboard", Vector3.new(16, 7, 0.6), Vector3.new(0, 11, -20), Color3.fromRGB(16, 18, 22))
Block("ScoreboardPost", Vector3.new(1, 7.5, 0.6), Vector3.new(0, 3.75, -20), Color3.fromRGB(60, 62, 70))
Block("Cannon", Vector3.new(2, 2, 3), Vector3.new(-9, 2.4, 17), Color3.fromRGB(70, 110, 190))

local function Count(name: string): IntValue
	local value = Instance.new("IntValue")
	value.Name = name
	value.Parent = scoreboard
	return value
end

local rounds = Count("Rounds")
local struck = Count("Struck")
local felled = Count("Felled")
local overloaded = Count("Overloaded")
local snapped = Count("Snapped")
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
boardText.TextSize = 25
boardText.Parent = board

-- --- what stands in the yard -------------------------------------------------

local BRICK = Color3.fromRGB(178, 92, 66)
local STONE = Color3.fromRGB(150, 150, 158)
local CRATE = Color3.fromRGB(190, 140, 80)
local HOT = Color3.fromRGB(255, 120, 40)

-- Everything one round builds, so that the next one can clear it away.
local stage: Model? = nil

local function Structure(name: string, parent: Instance): BreakGroup
	local group = Instance.new("BreakGroup")
	group.Name = name
	group.DebrisLifetime = 9
	group.MaximumDebris = 120
	group.Parent = parent
	return group
end

local function Loose(name: string, size: Vector3, at: Vector3, colour: Color3, density: number): Part
	local part = Block(name, size, at, colour, stage)
	part.CustomPhysicalProperties = true
	part.Density = density
	part.Anchored = false
	return part
end

local tower: BreakGroup? = nil
local lamp: Part? = nil

local function Build()
	if stage ~= nil then
		stage:Destroy()
	end
	local model = Instance.new("Model")
	model.Name = "Stage"
	model.Parent = workspace
	stage = model
	rounds.Value += 1

	-- The limits sit on the part, and every brick made from it has them.
	local wall = Structure("Wall", model)
	local wallBlock = Block("Brick", Vector3.new(10, 6, 0.8), Vector3.new(-9, 3, 0), BRICK, model)
	wallBlock.BreakImpulse = 6
	wall:BakePieces(wallBlock, Vector3.new(10, 8, 1), yard)
	for index, piece in wall:GetChildren() do
		if piece:IsA("BasePart") then
			(piece :: Part).Color = BRICK:Lerp(STONE, (index * 7 % 5) * 0.12)
		end
	end

	local made = Structure("Tower", model)
	local towerBlock = Block("Stone", Vector3.new(2, 8, 2), Vector3.new(6, 4, -6), STONE, model)
	made:BakePieces(towerBlock, Vector3.new(2, 8, 2), yard)
	tower = made

	-- A shelf is one piece, held by one weld to a post that is not in its group.
	local post = Block("Post", Vector3.new(0.6, 5, 3), Vector3.new(14.5, 2.5, 4), STONE, model)
	local rack = Structure("Rack", model)
	local shelf = Block("Shelf", Vector3.new(4, 0.4, 3), Vector3.new(12.2, 4, 4), BRICK, rack)
	shelf.BreakStress = 60
	shelf.BreakStressTime = 0.5
	local bracket = Instance.new("WeldConstraint")
	bracket.Part0 = shelf
	bracket.Part1 = post
	bracket.Parent = rack

	local beam = Block("Beam", Vector3.new(1, 0.5, 6), Vector3.new(21, 8, 0), STONE, model)
	local hanging = Loose("Lamp", Vector3.new(1.4, 1.4, 1.4), Vector3.new(21, 4, 0), HOT, 1)
	local rope = Instance.new("RopeConstraint")
	rope.Name = "Rope"
	local top, bottom = Instance.new("Attachment"), Instance.new("Attachment")
	top.Position = Vector3.new(0, -0.25, 0)
	top.Parent = beam
	bottom.Position = Vector3.new(0, 0.7, 0)
	bottom.Parent = hanging
	rope.Attachment0 = top
	rope.Attachment1 = bottom
	-- Exactly as long as the lamp hangs, so that it does not start with a jerk.
	rope.UpperLimit = 3.05
	rope.BreakForce = 90
	rope.Parent = model
	lamp = hanging
end

local function Shoot()
	local ball = Loose("Ball", Vector3.new(1.4, 1.4, 1.4), Vector3.new(-9, 3.2, 14), Color3.fromRGB(30, 32, 36), 8)
	ball.Shape = Enum.PartType.Ball
	ball.CollisionDetection = Enum.CollisionDetection.Swept
	ball:SetLinearVelocity(Vector3.new(math.random(-40, 40) / 10, 3, -30))
end

local function CutTower()
	local standing = tower
	if standing == nil then
		return
	end
	-- The lowest layer goes. What stood on it has nothing left under it.
	for _, piece in standing:GetChildren() do
		if piece:IsA("BasePart") and (piece :: Part).Position.Y < 1 then
			felled.Value += standing:BreakPiece(piece)
		end
	end
end

-- --- who hears of it ---------------------------------------------------------

PhysicsService.PartStruck:Connect(function(news)
	struck.Value += 1
	hardest.Value = math.max(hardest.Value, news.Impulse)
	local part = news.Part
	if part ~= nil and part:IsA("BasePart") then
		(part :: Part).Color = HOT
	end
end)

PhysicsService.PartStressed:Connect(function(news)
	overloaded.Value += 1
end)

PhysicsService.ConstraintBroke:Connect(function(news)
	snapped.Value += 1
end)

-- --- the clock ---------------------------------------------------------------

type Step = { At: number, Run: () -> () }
local ROUND = 15
local steps: { Step } = {
	{ At = 0, Run = Build },
	{ At = 1.5, Run = Shoot },
	{ At = 3, Run = Shoot },
	{ At = 4.5, Run = Shoot },
	{ At = 6, Run = CutTower },
}
for crate = 1, 5 do
	table.insert(steps, {
		At = 1 + crate * 0.8,
		Run = function()
			Loose("Crate", Vector3.new(1.2, 1.2, 1.2), Vector3.new(12.2 + (crate % 2) * 1.3 - 0.6, 5.5 + crate * 0.6, 4), CRATE, 1.2)
		end,
	})
	table.insert(steps, {
		At = 2 + crate,
		Run = function()
			if lamp ~= nil then
				lamp.Density += 0.8
				lamp:SetLinearVelocity(Vector3.new(0, 0, if crate % 2 == 0 then 2 else -2))
			end
		end,
	})
end
table.sort(steps, function(a: Step, b: Step)
	return a.At < b.At
end)

local elapsed, nextStep = 0, 1
RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += deltaTime
	if elapsed >= ROUND then
		elapsed, nextStep = 0, 1
	end
	while nextStep <= #steps and steps[nextStep].At <= elapsed do
		steps[nextStep].Run()
		nextStep += 1
	end
	boardText.Text = `WALL {struck.Value} bricks hit, hardest {string.format("%.0f", hardest.Value)} Ns`
		.. `\nTOWER {felled.Value} pieces cut loose`
		.. `\nSHELF overloaded {overloaded.Value} times`
		.. `\nROPE snapped {snapped.Value} times`
end)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "YardCamera")
eye:SetAttribute("FieldOfView", 60)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(4, 13, 30), Vector3.new(3, 4, -2)))
