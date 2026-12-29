--!strict
-- Steps and brushed plants of the local character: a step for every stride, on what the foot stands on, and leaves for
-- every plant the body pushes through.
local Players = game:GetService("Players")
local VegetationService = game:GetService("VegetationService")

local Choose = require("./Choose")
local Senses = require("./Senses")
local Voices = require("./Voices")

local Feet = {}

local walked = 0
local before: Vector3? = nil
local brushed = 0
local random = Random.new(41)
local params = RaycastParams.new()
local excluded: Instance? = nil

function Feet.Reset()
	walked, before, brushed, excluded = 0, nil, 0, nil
end

local function brush(root: Vector3, speed: number, ear: Vector3)
	local layer = Senses.Layer()
	if layer == nil then
		return
	end
	local tallest, clip = 0, nil :: string?
	local at = root
	for _, plant in VegetationService:GetPlantsNear(root - Vector3.new(0, 0.9, 0), 0.9, layer, { Ground = true, MaxPlants = 10 }) do
		local form = Senses.Form(plant.Species).Form
		local answer = Choose.Brush(form, plant.Height, speed)
		if answer ~= nil and plant.Height > tallest then
			tallest, clip, at = plant.Height, answer, plant.Position + plant.Up * math.min(plant.Height * 0.6, 1.2)
		end
	end
	if clip ~= nil then
		Voices.Shoot(clip, at, math.clamp(0.5 + speed * 0.09, 0.5, 1.2) * math.clamp(tallest, 0.45, 1), 1, ear)
	end
end

-- Every frame.
function Feet.Step(seconds: number, ear: Vector3, crowns: number, rain: number)
	local player = Players.LocalPlayer :: Player?
	local character = if player ~= nil then player.Character else nil
	local body = if character ~= nil then character:FindFirstChildWhichIsA("Humanoid") :: Humanoid? else nil
	local root = if body ~= nil then body.RootPart :: BasePart? else nil
	if character == nil or body == nil or root == nil then
		before = nil
		return
	end
	local here = root.Position
	local moved = if before ~= nil then here - before else Vector3.zero
	before = here
	local way = Vector3.new(moved.X, 0, moved.Z).Magnitude
	-- Carried a long way at once is a spawn or a shifted zero, not a step.
	if seconds <= 0 or way > 5 then
		return
	end
	local speed = way / seconds
	if speed < 0.4 then
		-- The first step after a stand comes soon.
		walked = math.max(walked, 0.35)
		return
	end
	brushed += way
	if brushed > 1.1 then
		brushed = 0
		brush(here, speed, ear)
	end
	if not body.Grounded then
		walked = 1
		return
	end
	walked += way / Choose.Stride(speed)
	if walked < 1 then
		return
	end
	walked = 0
	if excluded ~= character then
		excluded = character
		params.FilterDescendantsInstances = { character }
	end
	local hit = workspace:Raycast(here, Vector3.new(0, -4, 0), params)
	if hit == nil then
		return
	end
	local water = workspace:GetWaterAt(hit.Position + Vector3.new(0, 1.2, 0))
	local depth = if water ~= nil then water.Height - hit.Position.Y else 0
	local step = Choose.Step(Senses.Ground(hit), crowns, depth)
	if step == nil then
		return
	end
	local force = math.clamp(0.45 + speed * 0.075, 0.5, 1.15)
	Voices.Shoot(step, hit.Position, force, 1.03 - 0.01 * math.min(speed, 8), ear)
	-- Wet ground gives a little of the puddle with every step.
	if rain > 0.15 and step ~= "step-water" then
		Voices.Shoot("step-water", hit.Position, force * 0.35 * math.min(rain * 2, 1), 1.25, ear)
	end
	if step == "step-litter" and random:NextNumber() < 0.035 then
		Voices.Shoot("twig", hit.Position, random:NextNumber(0.4, 1), 1, ear)
	end
end

function Feet.Shift(delta: Vector3)
	if before then
		before += delta
	end
end

return Feet
