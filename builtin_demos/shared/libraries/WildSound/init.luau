--!strict
-- What the forest and the islands sound like where one stands. For a client script:
--
--   local WildSound = require(script.WildSound)
--   WildSound.Start({ Layer = wood, Wind = function() return 4 end, Hour = function() return Lighting.ClockTime end })
--   WildSound.Play("axe", trunk.Position)
--   WildSound.Play("campfire", fire.Position, { Looped = true })
--
-- Several times a second it looks round the camera: trees, grass and flowers from the vegetation layers, water from
-- every `WaterBody`, how high and how open the place is, whether a roof is overhead. Beds and placed loops fade to what
-- `Choose` makes of that, birds sing from real crowns, and the steps of whoever walks and the plants pushed aside
-- are heard. `SoundService.WildSound` and the groups `Beds`, `Life` and `Body` in it are the mix.
--
-- `source/audio/wild` makes the files, `assets/audio/wild/README.md` lists them.
local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")
local WorldStreamingService = game:GetService("WorldStreamingService")

local Birds = require("@self/Birds")
local Choose = require("@self/Choose")
local Clips = require("@self/Clips")
local Feet = require("@self/Feet")
local Senses = require("@self/Senses")
local Voices = require("@self/Voices")

local WildSound = {}

export type Options = {
	-- The plants to ask for. Without it the first layer in the world.
	Layer: VegetationLayer?,
	-- Whose ear it is. Without it the camera of now.
	Camera: Camera?,
	-- Metres a second. Without it a light breeze of 3.
	Wind: (() -> number)?,
	-- 0 to 24. Without it the `Clock` that `WildSky` keeps on `Lighting`, or `Lighting.ClockTime`.
	Hour: (() -> number)?,
	-- 0 dry to 1 a downpour. Without it dry.
	Rain: (() -> number)?,
	-- Where the feet are and whether they stand on something, for a game that walks without a `Humanoid`. Without it
	-- the feet are the local character's.
	Feet: Feet.Source?,
	-- False leaves out steps and brushed plants.
	Steps: boolean?,
}

export type PlayOptions = {
	-- Times the clip's own place in the mix, 1 by default.
	Volume: number?,
	-- Times its own pitch, 1 by default.
	Pitch: number?,
	-- Sounds until the function that `Play` returned is called.
	Looped: boolean?,
}

-- Seconds between two turns of the look, and between two answers to it.
local LOOK = 0.09
local ANSWER = 0.25

local options: Options? = nil
local connections: { RBXScriptConnection } = {}
local ear = Vector3.zero
local place: Choose.Place? = nil
local looked, answered, clock = 0, 0, 0
local nextWave, nextHiss, nextGust, nextCreak = 0, 0, 0, 0
local hissAt = Vector3.zero
local held: { [string]: { Name: string, Volume: number, Pitch: number, At: Vector3? } } = {}
local holds = 0
local random = Random.new(7)
local params = RaycastParams.new()

local function read(ask: (() -> number)?, otherwise: number): number
	local value = if ask ~= nil then ask() else otherwise
	return if value == value then value else otherwise
end

-- The wind as it is this moment: the mean one, breathing over ten seconds and more.
local function gusts(mean: number): number
	local breath = math.noise(clock * 0.11, 3.7) + 0.5 * math.noise(clock * 0.31, 9.1)
	return math.max(mean * (1 + 0.55 * breath), 0)
end

local function placeNow(from: Options): Choose.Place
	local sensed = Senses.Now()
	return {
		Wind = gusts(math.max(read(from.Wind, 3), 0)),
		Hour = read(from.Hour, (Lighting:GetAttribute("Clock") :: number?) or Lighting.ClockTime) % 24,
		Rain = math.clamp(read(from.Rain, 0), 0, 1),
		Roof = sensed.Roof,
		Broadleaf = sensed.Broadleaf,
		Needle = sensed.Needle,
		Grass = sensed.Grass,
		Exposed = sensed.Exposed,
		Temperature = sensed.Temperature,
		Sea = if sensed.Sea then (sensed.Sea.Position - ear).Magnitude else math.huge,
	}
end

-- One breaker after another along the nearest shore, and the hiss of each as it runs back.
local function surf(sea: Senses.Water?, outside: number)
	if sea == nil or sea.Waves < 0.12 then
		return
	end
	local far = (sea.Position - ear).Magnitude
	if clock >= nextWave then
		nextWave = clock + sea.Period * random:NextNumber(0.75, 1.3)
		if far < 220 then
			-- Along the shore, which lies across the way to it.
			local out = Vector3.new(sea.Position.X - ear.X, 0, sea.Position.Z - ear.Z)
			local along = if out.Magnitude > 1 then Vector3.new(-out.Z, 0, out.X).Unit else Vector3.new(1, 0, 0)
			local at = sea.Position + along * random:NextNumber(-28, 28) + (if out.Magnitude > 1 then out.Unit * 9 else Vector3.zero)
			local strong = math.clamp(0.35 + 0.5 * sea.Waves, 0.35, 1.25)
			Voices.Shoot("surf-breaker", at, strong * outside, 1.12 - 0.12 * math.min(sea.Waves, 2.5), ear)
			nextHiss, hissAt = clock + 2.9, sea.Position + along * random:NextNumber(-10, 10)
		end
	end
	if nextHiss > 0 and clock >= nextHiss then
		nextHiss = 0
		Voices.Shoot("surf-hiss", hissAt, math.clamp(0.4 + 0.4 * sea.Waves, 0.4, 1) * outside, 1, ear)
	end
end

local function water(sensed: Senses.Sensed, outside: number)
	local keep: { [string]: any } = {}
	local function hold(key: string, name: string, level: number, at: Vector3, speed: number?)
		if level > 0.01 and (at - ear).Magnitude < Clips[name].Far then
			keep[key] = true
			Voices.Hold(key, name, level * outside, at, speed)
		end
	end
	local sea = sensed.Sea
	if sea ~= nil then
		local rough = math.clamp(sea.Waves / 1.2, 0, 1.3)
		-- Far off the sea is one place on the horizon. Near by it is all round.
		local wide = math.clamp((130 - (sea.Position - ear).Magnitude) / 100, 0, 1)
		hold("water.far", "surf-far", rough * math.cos(wide * math.pi / 2), sea.Position)
		if rough * wide > 0.01 then
			keep["water.wide"] = true
			Voices.Hold("water.wide", "surf-far", rough * math.sin(wide * math.pi / 2) * outside)
		end
		hold("water.wash", "surf-wash", 0.35 * math.min(rough * 3, 1) + 0.65 * rough, sea.Position)
		hold("water.pebbles", "surf-pebbles", 0.6 * rough, sea.Position)
		if rough < 0.3 then
			hold("water.sea", "lake", 1 - rough / 0.3, sea.Position)
		end
	end
	local lake = sensed.Lake
	if lake ~= nil then
		hold("water.lake", "lake", 0.8, lake.Position)
	end
	local creek = sensed.Creek
	if creek ~= nil then
		local name = Choose.Creek(creek.Depth, creek.Speed, creek.Rapids)
		hold(`water.{name}`, name, math.clamp(0.55 + 0.35 * creek.Speed + 0.3 * creek.Rapids, 0.5, 1.2), creek.Position, 0.94 + 0.05 * math.min(creek.Speed, 2))
	end
	local fall = sensed.Fall
	if fall ~= nil then
		-- The higher it is the lower and louder it roars.
		hold("water.fall", "waterfall", math.clamp(0.45 + 0.09 * sensed.FallHeight, 0.5, 1.25), fall, math.clamp(1.12 - 0.02 * sensed.FallHeight, 0.8, 1.1))
	end
	Voices.Release("water.", keep)
end

-- Changes levels to what the place asks for.
local function answer(seconds: number)
	local from = options :: Options
	local sensed = Senses.Now()
	local at = placeNow(from)
	place = at
	local outside = 1 - 0.75 * at.Roof
	local beds = Choose.Beds(at)
	local keep: { [string]: any } = {}
	for name, level in beds do
		keep["bed." .. name] = true
		-- Strong wind also sounds a little higher.
		local speed = if string.sub(name, 1, 5) == "wind-" then 0.92 + 0.012 * math.min(at.Wind, 14) else 1
		Voices.Hold("bed." .. name, name, level, nil, speed)
	end
	Voices.Release("bed.", keep)
	water(sensed, outside)
	surf(sensed.Sea, outside)

	local flowers = beds.meadow ~= nil and sensed.Flower ~= nil
	if flowers then
		Voices.Hold("life.bees", "bees", math.min(beds.meadow * 1.6, 1), sensed.Flower)
	else
		Voices.Release("life.", {})
	end

	local crowns = sensed.Crowns
	if #crowns > 0 then
		if clock >= nextGust then
			nextGust = clock + random:NextNumber(7, 20) * (if at.Wind > 7 then 0.6 else 1)
			if at.Wind > 4 then
				local crown = crowns[random:NextInteger(1, #crowns)]
				Voices.Shoot("gust", crown.Position, math.clamp(at.Wind / 11, 0.3, 1.2) * outside, if at.Broadleaf >= at.Needle then 1 else 0.75, ear)
			end
		end
		if clock >= nextCreak then
			nextCreak = clock + random:NextNumber(18, 55)
			if at.Wind > 5 then
				local crown = crowns[random:NextInteger(1, #crowns)]
				Voices.Shoot("tree-creak", crown.Position - Vector3.new(0, crown.Height * 0.4, 0), math.clamp(at.Wind / 12, 0.4, 1) * outside, 1, ear)
			end
		end
	end
	Birds.Step(seconds, ear, at)

	for key, each in held do
		Voices.Hold(key, each.Name, each.Volume, each.At, each.Pitch)
	end
end

local function earOf(from: Options): Vector3
	local camera = (from.Camera or workspace.CurrentCamera) :: Camera?
	return if camera ~= nil then camera.CFrame.Position else ear
end

local function step(seconds: number)
	local from = options :: Options
	seconds = math.min(seconds, 0.1)
	clock += seconds
	local before = ear
	ear = earOf(from)
	looked += seconds
	answered += seconds
	if (ear - before).Magnitude > 120 then
		-- Somewhere else at once, as a view that was switched: what was near is far.
		Senses.LookNow(ear, params)
		answered = ANSWER
	elseif looked >= LOOK then
		looked = 0
		Senses.Look(ear, params)
	end
	if answered >= ANSWER then
		answer(answered)
		answered = 0
	end
	if from.Steps ~= false then
		local sensed = Senses.Now()
		local feet, stands = (from.Feet or Feet.OfCharacter)()
		Feet.Step(seconds, ear, feet, stands, sensed.Broadleaf + sensed.Needle, if place then place.Rain else 0)
	end
	Voices.Step(seconds, ear)
end

-- Begins to listen and to sound. A second start ends the first.
function WildSound.Start(from: Options?)
	WildSound.Stop()
	local chosen: Options = from or {}
	options = chosen
	clock, looked, answered = 0, 0, 0
	nextWave, nextHiss, nextGust, nextCreak = 1, 0, 4, 12
	Voices.Open()
	Senses.Reset(chosen.Layer)
	Senses.ReadLayers()
	Birds.Reset()
	Feet.Reset()
	ear = earOf(chosen)
	Senses.LookNow(ear, params)
	table.insert(connections, RunService.RenderStepped:Connect(step))
	table.insert(connections, WorldStreamingService.OriginMoved:Connect(function(delta: Vector3)
		ear += delta
		hissAt += delta
		Senses.Shift(delta)
		Birds.Shift(delta)
		Feet.Shift(delta)
		Voices.Shift(delta)
		for _, each in held do
			if each.At then
				each.At += delta
			end
		end
	end))
	table.insert(connections, workspace.Terrain.ChildAdded:Connect(Senses.ReadLayers))
	table.insert(connections, workspace.Terrain.ChildRemoved:Connect(Senses.ReadLayers))
end

-- Ends every sound of this library.
function WildSound.Stop()
	for _, connection in connections do
		connection:Disconnect()
	end
	connections = {}
	held = {}
	options, place = nil, nil
	Voices.Close()
end

-- Plays a clip by name, such as "axe" or "tree-crash": any of its takes, at a place or everywhere alike. It is left out
-- when it is out of earshot or no voice is free.
--
-- @return With `Looped`, a function that lets it fade out. Without, one that cuts it short.
function WildSound.Play(name: string, position: Vector3?, how: PlayOptions?): () -> ()
	assert(Clips[name] ~= nil, `WildSound has no sound named '{name}'`)
	assert(options ~= nil, "WildSound.Start comes before WildSound.Play")
	local volume = if how and how.Volume then how.Volume else 1
	local pitch = if how and how.Pitch then how.Pitch else 1
	if how and how.Looped then
		assert(Clips[name].Takes == 0, `'{name}' is not a loop`)
		holds += 1
		local key = `held.{holds}`
		held[key] = { Name = name, Volume = volume, Pitch = pitch, At = position }
		Voices.Hold(key, name, volume, position, pitch)
		return function()
			held[key] = nil
			Voices.Hold(key, name, 0)
		end
	end
	local sound = Voices.Shoot(name, position, volume, pitch, ear)
	return function()
		if sound ~= nil then
			Voices.Hush(sound)
		end
	end
end

-- What is sensed and what sounds, for a log or a panel.
function WildSound.Describe(): { Place: Choose.Place?, Sounds: { string }, Birds: { string }, Voices: number }
	return { Place = place, Sounds = Voices.List(), Birds = Birds.List(ear), Voices = Voices.Count() }
end

return WildSound
