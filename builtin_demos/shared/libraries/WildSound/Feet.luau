--!strict
-- Steps and brushed plants of whoever walks: a step for every stride, on what the foot stands on, a thud for a fall, and
-- leaves for every plant the body pushes through. The feet are the local character's, or those a script tells of.
local Players = game:GetService("Players")
local VegetationService = game:GetService("VegetationService")

local Choose = require("./Choose")
local Senses = require("./Senses")
local Voices = require("./Voices")

local Feet = {}

-- Where the feet are, or nil when nobody walks, and whether they stand on something.
export type Source = () -> (Vector3?, boolean)

-- Metres of fall that are heard as a landing.
local LANDS = 0.6

local walked = 0
local brushed = 0
local before: Vector3? = nil
-- The highest the feet have been since they left the ground.
local top: number? = nil
local params = RaycastParams.new()
local excluded: Instance? = nil
local random = Random.new(41)

function Feet.Reset()
	walked, brushed, before, top, excluded = 0, 0, nil, nil, nil
end

-- The feet of the local character.
function Feet.OfCharacter(): (Vector3?, boolean)
	local player = Players.LocalPlayer :: Player?
	local character = if player ~= nil then player.Character else nil
	local body = if character ~= nil then character:FindFirstChildWhichIsA("Humanoid") :: Humanoid? else nil
	local root = if body ~= nil then body.RootPart :: BasePart? else nil
	if character == nil or body == nil or root == nil then
		return nil, false
	end
	if excluded ~= character then
		excluded = character
		params.FilterDescendantsInstances = { character }
	end
	return root.Position - Vector3.new(0, body.HipHeight + root.Size.Y / 2, 0), body.Grounded
end

local function brush(feet: Vector3, speed: number, ear: Vector3)
	local layer = Senses.Layer()
	if layer == nil then
		return
	end
	local tallest, clip = 0, nil :: string?
	local at = feet
	for _, plant in VegetationService:GetPlantsNear(feet, 0.9, layer, { Ground = true, MaxPlants = 10, Standing = true }) do
		local answer = Choose.Brush(Senses.Form(plant.Species).Form, plant.Height, speed)
		if answer ~= nil and plant.Height > tallest then
			tallest, clip, at = plant.Height, answer, plant.Position + plant.Up * math.min(plant.Height * 0.6, 1.2)
		end
	end
	if clip ~= nil then
		Voices.Shoot(clip, at, math.clamp(0.4 + speed * 0.12, 0.4, 1.2) * math.clamp(tallest, 0.45, 1), 1, ear)
	end
end

-- What is under the feet: the clip of a step there, and the place.
local function underfoot(feet: Vector3, crowns: number): (string?, Vector3)
	local hit = workspace:Raycast(feet + Vector3.new(0, 0.6, 0), Vector3.new(0, -1.6, 0), params)
	local place = if hit ~= nil then hit.Position else feet
	local water = workspace:GetWaterAt(place + Vector3.new(0, 1.2, 0))
	local depth = 0
	if water ~= nil then
		local body = water.Body :: WaterBody
		-- An ocean's height is that of the open sea, whose waves have broken where one can stand: only their wash is left.
		local open = body.Shape == Enum.WaterShape.Ocean and body.WaveModel ~= Enum.WaterWaveModel.Calm
		depth = (if open then water.RestHeight + 0.15 * body.WaveHeight else water.Height) - place.Y
	end
	return Choose.Step(if hit ~= nil then Senses.Ground(hit) else nil, crowns, depth), place
end

-- Every frame.
--
-- @param feet Where they are, from `Source`.
-- @param crowns How closed the wood is, 0 to 1.
function Feet.Step(seconds: number, ear: Vector3, feet: Vector3?, stands: boolean, crowns: number, rain: number)
	local last = before
	before = feet
	if feet == nil or last == nil or seconds <= 0 then
		top = nil
		return
	end
	local moved = feet - last
	local way = Vector3.new(moved.X, 0, moved.Z).Magnitude
	-- Carried a long way at once is a spawn or another view, not a step.
	if way > 5 or math.abs(moved.Y) > 8 then
		walked, top = 0, nil
		return
	end
	local speed = way / seconds
	if way > 0 then
		brushed += way
		if brushed > 1.1 then
			brushed = 0
			brush(feet, speed, ear)
		end
	end
	if not stands then
		top = math.max(top or feet.Y, feet.Y)
		return
	end
	if top ~= nil then
		local fall = top - feet.Y
		top = nil
		if fall > LANDS then
			local step, place = underfoot(feet, crowns)
			local force = math.clamp(0.5 + 0.18 * fall, 0.6, 1.5)
			if step ~= nil then
				Voices.Shoot(step, place, force * 1.3, 0.88, ear)
			end
			if step ~= "wade" and step ~= nil then
				Voices.Shoot("land", place, force, 1, ear)
			end
			walked = 0
			return
		end
	end
	if speed < 0.25 then
		-- The first step after a stand comes soon.
		walked = math.max(walked, 0.35)
		return
	end
	walked += way / Choose.Stride(speed)
	if walked < 1 then
		return
	end
	walked = 0
	local step, place = underfoot(feet, crowns)
	if step == nil then
		return
	end
	local force = math.clamp(0.3 + speed * 0.16, 0.35, 1.15)
	Voices.Shoot(step, place, force, 1.03 - 0.01 * math.min(speed, 8), ear)
	-- Wet ground gives a little of the puddle with every step.
	if rain > 0.15 and step ~= "step-water" and step ~= "wade" and step ~= "step-boards" then
		Voices.Shoot("step-water", place, force * 0.35 * math.min(rain * 2, 1), 1.25, ear)
	end
	if step == "step-litter" and random:NextNumber() < 0.035 then
		Voices.Shoot("twig", place, random:NextNumber(0.4, 1), 1, ear)
	end
end

function Feet.Shift(delta: Vector3)
	if before then
		before += delta
	end
	if top then
		top += delta.Y
	end
end

return Feet
