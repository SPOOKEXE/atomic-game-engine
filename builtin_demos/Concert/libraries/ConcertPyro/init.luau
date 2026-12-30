--!native
--!strict
-- Fire, sparks, smoke, paper and rockets, each where the clock says it is: nothing here remembers the second before, so
-- the song can be stopped and searched. Flames and fireballs are pictures of burning gas from `source/fire/fire.py`,
-- eight by eight in a sheet. Sparks and paper fly in their vertex shader.

local Look = require(script.Parent.ConcertKit.Look)
local Mesh = require(script.Parent.ConcertKit.Mesh)
local Swarm = require(script.Parent.ConcertKit.Swarm)
local Cues = require(script.Parent.ConcertShow.Cues)
local Sheet = require(script.Parent.ConcertShow.Sheet)
local Types = require(script.Parent.ConcertShow.Types)
local Shaders = require(script.Shaders)

local Pyro = {}

-- What the rest of the stage sees of the fire at this second: how bright each lamp of it is.
Pyro.Glow = 0
Pyro.Flash = 0

-- One picture that a point shows, as the seconds that point lives and where in the sheet it is.
type Kind = {
	Swarm: Swarm.Swarm,
	Lives: number,
	-- Puts copy `slot` of a cue there, `age` seconds after it went off.
	Put: (swarm: Swarm.Swarm, slot: number, cue: Cues.Cue, age: number) -> (),
}

local kinds: { [string]: Kind } = {}
local cues: { Cues.Cue } = {}
local longest = 16
type Lamp = { Light: PointLight, Holder: BasePart, Colour: Color3 }
local lamps: { [string]: Lamp } = {}
local smoke: Material, paper: Material

-- A square from -0.5 to 0.5 across and 0 to 1 up, with room for it to turn.
local function card(): Mesh.Shape
	local b = Mesh.New(8)
	for _, corner in { { -0.5, 0 }, { 0.5, 0 }, { 0.5, 1 }, { -0.5, 1 } } do
		Mesh.Point(b, Vector3.new(corner[1], corner[2], 0), Vector3.zAxis, corner[1] + 0.5, corner[2])
	end
	Mesh.Triangle(b, 0, 1, 2)
	Mesh.Triangle(b, 0, 2, 3)
	Mesh.Point(b, Vector3.new(-0.5, 0, -0.5), Vector3.yAxis)
	Mesh.Point(b, Vector3.new(0.5, 1, 0.5), Vector3.yAxis)
	return Mesh.Finish(b, "ConcertCard")
end

-- `count` loose quads with their chances, that a shader takes anywhere within `reach` metres.
local function motes(name: string, count: number, reach: number): Mesh.Shape
	local b = Mesh.New(count * 4 + 2)
	for index = 0, count - 1 do
		for corner = 0, 3 do
			local x, y = if corner == 1 or corner == 2 then 1 else 0, if corner >= 2 then 1 else 0
			Mesh.Point(b, Vector3.new(x - 0.5, y - 0.5, 0) * 0.1, Vector3.zAxis, x, y)
			Mesh.Row(b, 0, Mesh.Chance(3, index, 1), Mesh.Chance(5, index, 2), (index + 0.5) / count, Mesh.Chance(7, index, 3))
		end
		local first = index * 4
		Mesh.Triangle(b, first, first + 1, first + 2)
		Mesh.Triangle(b, first, first + 2, first + 3)
	end
	return Mesh.Finish(b, name, false, reach)
end

-- The frame of a flame's sheet: 0 to 15 light it, 16 to 31 burn on, 32 to 63 let it go.
local function jetFrame(age: number, hold: number): number
	local lit = 16 / 46
	local fed = math.max(hold, lit)
	if age < lit then
		return age * 46
	elseif age < fed then
		-- Counted back from the end, where the loop has to come out at the frame that lets go.
		return 16 + ((age - fed) * 32) % 16
	end
	return 32 + (age - fed) * 34
end
local JET_LIVES = 0.95

function Pyro.Build(stage: Types.Stage)
	cues = stage.Cues
	local sheet = card()
	local function add(name: string, count: number, shape: Mesh.Shape, material: Material, lives: number, put: any)
		kinds[name] = { Swarm = Swarm.new(`Concert{name}`, count, { { Shape = shape, Material = material, Clear = true } }, stage.Root), Lives = lives, Put = put }
	end
	Look.Shader("ConcertFire", Shaders.Fire)
	Look.Shader("ConcertSmoke", Shaders.Smoke)
	Look.Shader("ConcertSparks", Shaders.Sparks)
	Look.Shader("ConcertRocket", Shaders.Rocket)
	Look.Shader("ConcertPaper", Shaders.Paper)

	local jet = Look.Material("ConcertJet", "ConcertFire", { Eye = true, Values = { Stands = 1 }, Pictures = { sheet = "fire/jet" } })
	add("Jet", 64, sheet, jet, 6, function(swarm: Swarm.Swarm, slot: number, cue: Cues.Cue, age: number)
		local frame = jetFrame(age, cue.Hold)
		if frame > 63 then
			swarm:Hide(slot)
			return
		end
		local tall = 9.6 * cue.Size * (0.93 + 0.14 * Mesh.Chance(11, cue.Seed))
		-- Wings lean out over the crowd.
		local lean = if cue.Row == "Wings" then CFrame.Angles(math.rad(14), 0, 0) else CFrame.identity
		swarm:Put(slot, 1, CFrame.new(cue.Where) * lean, Vector3.new(tall / 2, tall, tall / 2), nil, frame / 63)
	end)

	local ball = Look.Material("ConcertBall", "ConcertFire", { Eye = true, Values = { Glow = 6 }, Pictures = { sheet = "fire/blast" } })
	local function putBall(swarm: Swarm.Swarm, slot: number, cue: Cues.Cue, age: number)
		local frame = age * 34
		if frame > 63 then
			swarm:Hide(slot)
			return
		end
		local at, wide = cue.Where, 8.5 * cue.Size
		if cue.Kind == "Cannon" then
			-- Out of the muzzle towards the crowd, slower and slower.
			at += Vector3.new(0, 0.5, 4.2) * (1 - math.exp(-age * 7))
			wide = 4.2 * cue.Size
		end
		swarm:Put(slot, 1, CFrame.new(at - Vector3.yAxis * wide * 0.4), Vector3.one * wide, nil, frame / 63)
	end
	add("Ball", 16, sheet, ball, 2, putBall)
	add("Cannon", 4, sheet, ball, 2, putBall)

	smoke = Look.Material("ConcertFog", "ConcertSmoke", { Eye = true, Values = { Stands = 1 }, Pictures = { sheet = "fire/jet" } })
	add("Smoke", 16, sheet, smoke, 4, function(swarm: Swarm.Swarm, slot: number, cue: Cues.Cue, age: number)
		local frame = jetFrame(age, cue.Hold)
		if frame > 63 then
			swarm:Hide(slot)
			return
		end
		swarm:Put(slot, 1, CFrame.new(cue.Where), Vector3.new(6, 7.5, 6), nil, frame / 63)
	end)

	local function age16(swarm: Swarm.Swarm, slot: number, cue: Cues.Cue, age: number)
		swarm:Put(slot, 1, CFrame.new(cue.Where), nil, nil, age / 16)
	end
	local hold = stage.Song.Bar
	local fountain = Look.Material("ConcertFountain", "ConcertSparks", { Eye = true, Values = { Up = 9.5, Side = 1.5, Life = 1.15, Hold = hold } })
	add("Fountain", 36, motes("ConcertFountainMotes", 260, 9), fountain, hold + 1.3, age16)
	local falls = Look.Material("ConcertFalls", "ConcertSparks", { Eye = true, Values = { Up = -2, Side = 0.9, Life = 1.5, Hold = hold, Shine = 10, Gold = 0 } })
	add("Fall", 42, motes("ConcertFallMotes", 300, 12), falls, hold + 1.6, age16)
	paper = Look.Material("ConcertPaper", "ConcertPaper", { Eye = true })
	add("Paper", 16, motes("ConcertPaperMotes", 900, 40), paper, 16, age16)
	local rocket = Look.Material("ConcertRockets", "ConcertRocket", { Eye = true })
	add("Rocket", 27, motes("ConcertRocketMotes", 420, 60), rocket, 3.4, function(swarm: Swarm.Swarm, slot: number, cue: Cues.Cue, age: number)
		swarm:Put(slot, 1, CFrame.new(cue.Where), nil, nil, age / 8)
	end)

	for name, at in ({
		Left = Vector3.new(-11, 5.2, 0.6),
		Right = Vector3.new(11, 5.2, 0.6),
		Back = Vector3.new(0, 8, -12),
		Far = Vector3.new(0, 13, 34),
	} :: { [string]: Vector3 }) do
		local holder = Mesh.Holder(at, stage.Root)
		local light = Instance.new("PointLight")
		light.Color = Color3.fromRGB(255, 140, 50)
		light.Range = 34
		light.Brightness = 0
		light.Shadows = false
		light.Parent = holder
		lamps[name] = { Light = light, Holder = holder, Colour = light.Color }
	end
end

-- How much light a flame gives at a second of its life.
local function shine(cue: Cues.Cue, age: number): number
	if cue.Kind == "Jet" then
		local fed = math.max(cue.Hold, 0.35)
		return math.clamp(age / 0.18, 0, 1) * math.exp(-math.max(0, age - fed) / 0.28) * cue.Size
	elseif cue.Kind == "Ball" or cue.Kind == "Cannon" then
		return math.clamp(age / 0.05, 0, 1) * math.exp(-math.max(0, age - 0.25) / 0.4) * 2.2
	elseif cue.Kind == "Bang" then
		return math.exp(-age / 0.07) * 3
	end
	return 0
end

function Pyro.Step(clock: number, _: CFrame, _: Sheet.Now)
	local used: { [string]: number } = {}
	local bright = { Left = 0, Right = 0, Back = 0, Far = 0 } :: { [string]: number }
	Pyro.Flash = 0
	for index = Pyro.First(clock - longest), #cues do
		local cue = cues[index]
		local age = clock - cue.At
		if age < 0 then
			break
		end
		local light = shine(cue, age)
		if light > 0.002 then
			local lamp = if cue.Row == "Far" then "Far" elseif cue.Row == "Back" or cue.Row == "Balls" then "Back" elseif cue.Where.X < 0 then "Left" else "Right"
			bright[lamp] += light
			if cue.Kind == "Bang" then
				Pyro.Flash = math.max(Pyro.Flash, light / 3)
			end
		end
		local kind = kinds[cue.Kind]
		if kind == nil or age > kind.Lives then
			continue
		end
		local slot = (used[cue.Kind] or 0) + 1
		if slot <= kind.Swarm.Count then
			used[cue.Kind] = slot
			kind.Put(kind.Swarm, slot, cue, age)
		end
	end
	for name, kind in kinds do
		for slot = (used[name] or 0) + 1, kind.Swarm.Count do
			kind.Swarm:Hide(slot)
		end
		kind.Swarm:Show()
	end
	local flicker = 1 + 0.10 * math.sin(clock * 47) + 0.07 * math.sin(clock * 71 + 1)
	local whole = 0
	for name, lamp in lamps do
		local value = math.min(bright[name], 9) * flicker
		lamp.Light.Brightness = value * (if name == "Far" then 5 else 3.2)
		lamp.Light.Enabled = value > 0.01
		whole += value
	end
	Pyro.Glow = whole
end

-- The first cue that is not older than a second of the clock.
function Pyro.First(clock: number): number
	local low, high = 1, #cues + 1
	while low < high do
		local middle = (low + high) // 2
		if cues[middle].At < clock then
			low = middle + 1
		else
			high = middle
		end
	end
	return low
end

-- The colour of the show, for smoke and paper that hang in it.
function Pyro.Tint(colour: Color3, strength: number)
	local glow = Color3.fromRGB(255, 150, 60)
	local fire = math.min(Pyro.Glow * 0.12, 1.5)
	local value = Rect.new(colour.R * strength + glow.R * fire, colour.G * strength + glow.G * fire, colour.B * strength + glow.B * fire, 1)
	smoke:SetMaterialParameter("Lit", value)
	paper:SetMaterialParameter("Lit", value)
end

return Pyro
