--!strict
-- What is built: the deck with the tank on it, the roof of trusses, the wall of light, the towers and the field, and the
-- night over all of it.

local Lighting = game:GetService("Lighting")

local Look = require(script.Parent.ConcertKit.Look)
local Mesh = require(script.Parent.ConcertKit.Mesh)
local Swarm = require(script.Parent.ConcertKit.Swarm)
local Places = require(script.Parent.ConcertShow.Places)
local Sheet = require(script.Parent.ConcertShow.Sheet)
local Types = require(script.Parent.ConcertShow.Types)
local Shaders = require(script.Shaders)
local Tank = require(script.Tank)

local Stage = {}

local V = Vector3.new
local DECK, WIDE, DEEP, ROOF = Places.Deck, Places.Wide, Places.Deep, Places.Roof

local looks: { [string]: Material } = {}
local screens: { Material } = {}
local root: Instance

local function show(name: string, b: Mesh.Builder, look: string, colour: Color3?, shade: boolean?): MeshPart
	local part = Mesh.Part(name, Mesh.Finish(b, name), looks[look], CFrame.identity, root)
	part.CastShadow = shade ~= false
	if colour then
		part.Color = colour
	end
	return part
end

local function night()
	Lighting.ClockTime = 0
	Lighting.Brightness = 0
	Lighting.Ambient = Color3.new(0.010, 0.012, 0.018)
	Lighting.OutdoorAmbient = Lighting.Ambient
	local sky = Instance.new("SkyboxCompute")
	sky.Name = "ConcertSky"
	sky.Shader = Enum.SkyboxComputeShader.Gradient
	sky.ZenithColor = Color3.new(0.0015, 0.0022, 0.006)
	sky.HorizonColor = Color3.new(0.010, 0.012, 0.020)
	sky.GroundColor = Color3.new(0.002, 0.002, 0.003)
	sky.SunSize = 0
	sky.Parent = Lighting
	local stars = Instance.new("StarsEffect")
	stars.Name = "ConcertStars"
	stars.Density = 0.03
	stars.Size = 0.8
	stars.Brightness = 0.16
	stars.HorizonFade = 0.4
	stars.Seed = 7
	stars.Parent = Lighting
	local bloom = Instance.new("BloomEffect")
	bloom.Name = "ConcertBloom"
	bloom.Threshold = 1.6
	bloom.Intensity = 0.55
	bloom.Radius = 14
	bloom.Parent = Lighting
end

local function deck(pause: () -> ())
	local b = Mesh.New()
	Mesh.Box(b, CFrame.new(0, DECK - 0.06, -DEEP / 2), V(WIDE, 0.12, DEEP))
	show("Deck", b, "Deck")
	b = Mesh.New()
	-- The front hangs in folds.
	local folds = 160
	for row = 0, 1 do
		for step = 0, folds do
			local x = (step / folds - 0.5) * WIDE
			local deep = 0.05 * math.sin(step * 1.9) + 0.03 * math.sin(step * 0.7)
			Mesh.Point(b, V(x, row * (DECK - 0.12), deep), V(-0.6 * math.cos(step * 1.9), 0, 1).Unit, step / folds, row)
		end
	end
	Mesh.Grid(b, 0, folds + 1, 2)
	Mesh.Box(b, CFrame.new(-WIDE / 2 - 0.05, DECK / 2, -DEEP / 2), V(0.1, DECK, DEEP))
	Mesh.Box(b, CFrame.new(WIDE / 2 + 0.05, DECK / 2, -DEEP / 2), V(0.1, DECK, DEEP))
	-- The risers of the choir, and the long one at the back that fire comes out of.
	for side = -1, 1, 2 do
		Mesh.Box(b, CFrame.new(side * 6.9, DECK + Places.Choir / 2, -10.9), V(6.6, Places.Choir, 1.9))
	end
	Mesh.Box(b, CFrame.new(0, DECK + 0.7, -13.2), V(35, 1.4, 1.5))
	show("Cloth", b, "Camo")
	pause()

	-- The metal lip and the row of wedges and stands.
	b = Mesh.New()
	Mesh.Box(b, CFrame.new(0, DECK - 0.03, 0.04), V(WIDE + 0.2, 0.07, 0.08))
	for index = 1, 10 do
		local at = Places.Fires.Front.At[index]
		Mesh.Box(b, CFrame.new(at.X, DECK + 0.09, at.Z), V(0.36, 0.18, 0.30))
		Mesh.Bar(b, V(at.X, DECK + 0.18, at.Z), V(at.X, DECK + 0.30, at.Z), 0.05, 10, true)
	end
	for _, at in Places.Fires.Back.At do
		Mesh.Box(b, CFrame.new(at.X, at.Y - 0.06, at.Z + 0.1), V(0.4, 0.2, 0.34))
	end
	for _, at in Places.Fires.Wings.At do
		Mesh.Box(b, CFrame.new(at.X, at.Y - 0.12, at.Z), V(0.6, 0.24, 0.5))
	end
	show("Jets", b, "Metal", Color3.new(0.16, 0.16, 0.17))
	b = Mesh.New()
	for _, x in { -7.6, -5.4, -1.2, 1.2, 5.4, 7.6, -11.6 } do
		local at = CFrame.new(x, DECK, -0.95) * CFrame.Angles(0, math.rad(x * -0.8), 0)
		Mesh.Plate(b, at * CFrame.Angles(0, math.rad(-90), 0), { Vector2.new(-0.26, 0), Vector2.new(0.26, 0), Vector2.new(0.26, 0.12), Vector2.new(-0.14, 0.38), Vector2.new(-0.26, 0.30) }, Vector2.new(-0.02, 0.12), 0.62, 0.02)
	end
	-- Crates of ammunition that hide the amplifiers.
	for _, spot in { { -9.4, 0, -8.2 }, { -9.4, 0.62, -8.2 }, { -8.3, 0, -8.3 }, { 9.4, 0, -8.2 }, { 9.4, 0.62, -8.2 }, { 8.3, 0, -8.3 }, { 10.6, 0, -8.1 }, { -10.6, 0, -8.1 } } do
		Mesh.Box(b, CFrame.new(spot[1], DECK + 0.3 + spot[2], spot[3]) * CFrame.Angles(0, spot[1] * 0.02 + spot[2] * 0.1, 0), V(1.0, 0.58, 0.6))
	end
	show("Wedges", b, "Plain", Color3.new(0.02, 0.021, 0.018))
end

local function bags(pause: () -> ())
	-- One sack, sagging in the middle and pinched at its ends.
	local b = Mesh.New()
	local rows, sides = 9, 12
	for row = 0, rows - 1 do
		local t = row / (rows - 1) * 2 - 1
		local fat = (1 - math.abs(t) ^ 3.5) ^ 0.5
		for step = 0, sides do
			local a = step / sides * 2 * math.pi
			local out = V(0, math.sin(a) * 0.095, math.cos(a) * 0.17) * math.max(fat, 0.10)
			Mesh.Point(b, V(t * 0.31, out.Y, out.Z), V(t * 0.5, math.sin(a), math.cos(a) * 0.6).Unit, t, step / sides)
		end
	end
	Mesh.Grid(b, 0, sides + 1, rows, true)
	local sack = Mesh.Finish(b, "ConcertSack", true)
	local spots: { CFrame } = {}
	local function wall(from: Vector3, to: Vector3, high: number)
		local way = to - from
		local count = math.floor(way.Magnitude / 0.56)
		for row = 0, high - 1 do
			for index = 0, count - 1 - row % 2 do
				local at = from + way * ((index + 0.5 + (row % 2) * 0.5) / count)
				local n = #spots
				table.insert(spots, CFrame.lookAt(at, at + way:Cross(Vector3.yAxis)) * CFrame.new(0, 0.09 + row * 0.155, 0) * CFrame.Angles((Mesh.Chance(1, n) - 0.5) * 0.2, (Mesh.Chance(2, n) - 0.5) * 0.25, (Mesh.Chance(3, n) - 0.5) * 0.12))
			end
		end
	end
	for side = -1, 1, 2 do
		wall(V(side * 3.7, DECK, -9.75), V(side * 10.3, DECK, -9.75), 7)
		wall(V(side * 13.2, DECK, -6.4), V(side * 16.8, DECK, -5.2), 6)
		wall(V(side * 14.2, DECK, -1.4), V(side * 18.2, DECK, -1.1), 4)
	end
	wall(V(-2.6, DECK, -5.35), V(2.6, DECK, -5.35), 2)
	local swarm = Swarm.new("ConcertSacks", #spots, { { Shape = sack, Material = looks.Sack, Shade = true } }, root)
	for index, at in spots do
		swarm:Put(index, 1, at, Vector3.one * (0.94 + 0.12 * Mesh.Chance(4, index)))
	end
	swarm:Show()
	pause()

	-- Crossed beams against tanks at the corners of the stage.
	b = Mesh.New()
	for _, spot in { V(-16.6, DECK, -3.2), V(16.6, DECK, -3.2), V(-12.6, DECK, -8.2), V(12.6, DECK, -8.2) } do
		local at = CFrame.new(spot + V(0, 0.62, 0)) * CFrame.Angles(0, spot.X, 0)
		for _, way in { V(1, 0.9, 0.35), V(-0.9, 0.9, 0.55), V(0.1, 0.8, -1.1) } do
			local d = at:VectorToWorldSpace(way.Unit)
			local side = d:Cross(Vector3.yAxis).Unit
			local frame = CFrame.fromMatrix(at.Position, side, d, side:Cross(d))
			for _, plate in { { V(0.18, 1.9, 0.02), V(0, 0, 0.08) }, { V(0.18, 1.9, 0.02), V(0, 0, -0.08) }, { V(0.02, 1.9, 0.16), V(0, 0, 0) } } do
				Mesh.Box(b, frame * CFrame.new(plate[2]), plate[1])
			end
		end
	end
	show("Hedgehogs", b, "Steel")
end

local function roof(pause: () -> ())
	local b = Mesh.New(65536)
	local half = 19.2
	for _, z in { -0.8, -6.0 } do
		Mesh.Truss(b, V(-half, ROOF, z), V(half, ROOF, z), 0.62, 0.03, 0.75)
	end
	Mesh.Truss(b, V(-half, ROOF - 0.9, -12.2), V(half, ROOF - 0.9, -12.2), 0.5, 0.026, 0.7)
	Mesh.Truss(b, V(-half, ROOF, -10.8), V(half, ROOF, -10.8), 0.45, 0.026, 0.7)
	pause()
	for _, x in { -half, -6.4, 6.4, half } do
		Mesh.Truss(b, V(x, ROOF + 0.55, 0.4), V(x, ROOF + 0.55, -14.4), 0.62, 0.03, 0.75)
	end
	for side = -1, 1, 2 do
		for _, z in { 0.1, -7.2, -14.2 } do
			Mesh.Truss(b, V(side * half, 0, z), V(side * half, ROOF + 1.6, z), 0.62, 0.035, 0.75)
		end
		-- The masts that the loudspeakers hang on, the towers of the wings, and those out in the field.
		Mesh.Truss(b, V(side * 21.6, 0, -0.4), V(side * 21.6, ROOF + 0.4, -0.4), 0.7, 0.035, 0.8)
		Mesh.Truss(b, V(side * 21, 0, 34), V(side * 21, 9, 34), 0.9, 0.035, 0.9)
		Mesh.Truss(b, V(side * 18.7, DECK, -2.6), V(side * 18.7, ROOF - 2, -2.6), 0.32, 0.02, 0.5)
		for _, x in { 23.5, 27 } do
			Mesh.Truss(b, V(side * x, 0, -1), V(side * x, 4.2, -1), 0.6, 0.03, 0.7)
		end
		pause()
	end
	show("Trusses", b, "Metal", Color3.new(0.30, 0.30, 0.31))
	b = Mesh.New()
	-- Tarpaulin on the roof with its edge hanging at the front.
	Mesh.Box(b, CFrame.new(0, ROOF + 1.15, -7) * CFrame.Angles(math.rad(-3), 0, 0), V(half * 2 + 1.4, 0.08, 15.6))
	Mesh.Box(b, CFrame.new(0, ROOF + 1.0, 0.85), V(half * 2 + 1.4, 1.1, 0.06))
	Mesh.Box(b, CFrame.new(0, 7.6, -14.9), V(half * 2 + 1, 13.6, 0.1))
	for side = -1, 1, 2 do
		Mesh.Box(b, CFrame.new(side * (half + 0.5), 7.6, -9.5), V(0.06, 13, 10.5))
		-- Loudspeakers in a bent line.
		local at = V(side * 21.6, ROOF - 0.6, 0.55)
		local tilt = 0
		for box = 1, 14 do
			tilt += 0.16 + box * 0.11
			local frame = CFrame.new(at) * CFrame.Angles(0, side * math.rad(-7), 0) * CFrame.Angles(math.rad(tilt), 0, 0)
			Mesh.Plate(b, frame * CFrame.Angles(0, math.rad(90), 0), { Vector2.new(-0.42, -0.19), Vector2.new(0.4, -0.15), Vector2.new(0.4, 0.15), Vector2.new(-0.42, 0.19) }, Vector2.zero, 1.32, 0.02)
			at = (frame * CFrame.new(0, -0.37, 0)).Position
		end
		for _, x in { 20.6, 22, 23.4 } do
			for row = 0, 1 do
				Mesh.Box(b, CFrame.new(side * x, 0.62 + row * 1.2, 1.7), V(1.3, 1.14, 1.1))
			end
		end
		for box = 0, 7 do
			Mesh.Box(b, CFrame.new(side * 21, 7.9 - box * 0.36, 34.75) * CFrame.Angles(math.rad(box * 1.6), 0, 0), V(1.1, 0.33, 0.6))
		end
	end
	show("Black", b, "Plain", Color3.new(0.012, 0.012, 0.013))
end

local function field(pause: () -> ())
	local b = Mesh.New()
	Mesh.Box(b, CFrame.new(0, -0.1, 60), V(420, 0.2, 420))
	show("Field", b, "Field", nil, false)
	-- The barrier: bent plates with a step for those who catch the ones that are carried over it.
	b = Mesh.New()
	for index = -21, 21 do
		local at = CFrame.new(index * 1.02, 0, Places.Rail)
		Mesh.Box(b, at * CFrame.new(0, 0.6, 0), V(1.0, 1.2, 0.03))
		Mesh.Bar(b, at:PointToWorldSpace(V(-0.5, 1.21, 0)), at:PointToWorldSpace(V(0.5, 1.21, 0)), 0.03, 8)
		Mesh.Box(b, at * CFrame.new(0, 0.32, -0.32), V(1.0, 0.04, 0.42))
		Mesh.Bar(b, at:PointToWorldSpace(V(-0.45, 1.1, 0)), at:PointToWorldSpace(V(-0.45, 0.02, -0.95)), 0.025, 6)
	end
	show("Barrier", b, "Metal", Color3.new(0.22, 0.22, 0.23))
	pause()
	-- The mixing desk under its roof, and a line of trees at the end of the field.
	b = Mesh.New()
	Mesh.Box(b, CFrame.new(0, 0.6, 46.6), V(7.6, 1.2, 4.6))
	Mesh.Box(b, CFrame.new(0, 5.2, 46.6), V(8.4, 0.12, 5.4))
	for x = -1, 1, 2 do
		for z = -1, 1, 2 do
			Mesh.Bar(b, V(x * 3.8, 0, 46.6 + z * 2.4), V(x * 3.8, 5.2, 46.6 + z * 2.4), 0.06, 8)
		end
	end
	local steps = 900
	local first = b.Count
	for step = 0, steps do
		local a = step / steps * 2 * math.pi
		local out = V(math.sin(a), 0, math.cos(a)) * 190 + V(0, 0, 60)
		local high = 9 + 5 * math.noise(a * 9, 1) + 4 * math.noise(a * 40, 2) + 2.5 * Mesh.Chance(5, step)
		Mesh.Point(b, out, -out.Unit, 0, 0)
		Mesh.Point(b, out + V(0, high, 0), -out.Unit, 0, 1)
		if step > 0 then
			local k = first + step * 2
			Mesh.Triangle(b, k - 2, k - 1, k)
			Mesh.Triangle(b, k, k - 1, k + 1)
		end
	end
	show("Far", b, "Plain", Color3.new(0.006, 0.007, 0.008), false)
	-- Lights of the camp behind the field.
	b = Mesh.New()
	for index = 1, 150 do
		local a = Mesh.Chance(21, index) * 2 * math.pi
		local out = V(math.sin(a), 0, math.cos(a)) * (150 + 35 * Mesh.Chance(22, index)) + V(0, 1.5 + 4 * Mesh.Chance(23, index) ^ 3, 60)
		if out.Z > -10 then
			Mesh.Box(b, CFrame.new(out), Vector3.one * (0.14 + 0.2 * Mesh.Chance(24, index)))
		end
	end
	local lamps = show("CampLights", b, "Plain", Color3.new(1, 0.72, 0.42), false)
	lamps.EmissiveTint = Color3.new(1, 0.66, 0.36)
	lamps.EmissiveStrength = 7
end

local function screen(name: string, at: CFrame, wide: number, tall: number, glow: number): MeshPart
	local b = Mesh.New()
	for _, corner in { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } } do
		Mesh.Point(b, V(corner[1] * wide / 2, corner[2] * tall / 2, 0), Vector3.zAxis, corner[1] / 2 + 0.5, corner[2] / 2 + 0.5)
	end
	Mesh.Triangle(b, 0, 1, 2)
	Mesh.Triangle(b, 0, 2, 3)
	local material = Look.Material(`{name}Look`, "ConcertWall", { Values = { Aspect = wide / tall, Glow = glow } })
	table.insert(screens, material)
	local part = Mesh.Part(name, Mesh.Finish(b, name), material, at, root)
	part.CastShadow = false
	return part
end

function Stage.Build(stage: Types.Stage)
	root = stage.Root
	for name, source in {
		ConcertDeck = Shaders.Deck,
		ConcertCamo = Shaders.Camo,
		ConcertSteel = Shaders.Steel,
		ConcertMetal = Shaders.Metal,
		ConcertPlain = Shaders.Plain,
		ConcertSack = Shaders.Sack,
		ConcertField = Shaders.Field,
		ConcertWall = Shaders.Wall,
		ConcertBanner = Shaders.Banner,
	} :: { [string]: string } do
		Look.Shader(name, source)
	end
	for _, name in { "Deck", "Camo", "Steel", "Metal", "Plain", "Sack", "Field", "Banner" } do
		looks[name] = Look.Material(`Concert{name}Look`, `Concert{name}`)
	end
	night()
	deck(stage.Pause)
	bags(stage.Pause)
	roof(stage.Pause)
	field(stage.Pause)
	local at = CFrame.new(Places.Tank)
	Mesh.Part("Tank", Tank.Hull(), looks.Steel, at, root)
	stage.Pause()
	local metal = Mesh.Part("TankMetal", Tank.Metal(), looks.Metal, at, root)
	metal.Color = Color3.new(0.17, 0.155, 0.14)

	screen("Wall", CFrame.new(0, DECK + 6.3, -14.6), 27, 8.4, 0.34)
	for side = -1, 1, 2 do
		screen("SideWall", CFrame.new(side * 27.2, 9.4, -2.6) * CFrame.Angles(0, math.rad(side * -9), 0), 8.6, 4.9, 0.34)
		local b = Mesh.New()
		local rows, columns = 24, 8
		for row = 0, rows do
			for column = 0, columns do
				Mesh.Point(b, V((column / columns - 0.5) * 2.9, (row / rows - 1) * 8.6, 0), Vector3.zAxis, column / columns, row / rows)
			end
		end
		Mesh.Grid(b, 0, columns + 1, rows + 1)
		Mesh.Part("Banner", Mesh.Finish(b, `ConcertBanner{side}`), looks.Banner, CFrame.new(side * 16.6, ROOF - 0.7, -12.9), root)
	end
end

local SCENES: { [string]: number } = { Intro = 0, Riff = 1, Solo = 1, Verse = 2, Build = 3, Chorus = 4, Finale = 4, Outro = 4, Break = 5 }

function Stage.Step(_: number, _: CFrame, now: Sheet.Now)
	for _, material in screens do
		material:SetMaterialParameter("Scene", SCENES[now.Section.Kind])
		material:SetMaterialParameter("Beat", now.Beat)
		material:SetMaterialParameter("Now", Rect.new(now.Kick, now.Snare, now.Level, now.Crash))
	end
end

return Stage
