--!strict
-- 4: Glasswood. A crack of light runs from her staff toward the target, and out of it, one after another, trees of glass
-- shoot up and keep the light. When the wood stands she makes it ring, and it rings itself to dust.

local Show = (script.Parent :: any).Parent
local Acting = require(Show.Acting)
local Stage = require(script.Parent.Parent.Stage)
local Fx, Shapes = Stage.Fx, Stage.Shapes

local v = Vector3.new
local MINT, VIOLET, PALE = Color3.new(0.30, 1, 0.80), Color3.new(0.66, 0.34, 1), Color3.new(0.85, 1, 0.97)
local STRIKE, GROW, GROWN, RING, BREAK = 1.2, 1.75, 5.2, 7.5, 9.1
local LONG = 11.6
local TREES, SPIKES = 15, 34

type Growth = { Mesh: any, At: CFrame, Big: number, Born: number, Tall: number, Sprung: boolean, Burst: ParticleEmitter? }

local function Make(stage: Stage.Stage)
	local folder, mage = stage.Folder, stage.Mage
	local random = Random.new(31)
	local far = stage.Far
	local dial = stage.Set.Dial :: Material
	dial:SetMaterialParameter("light", v(0.20, 0.95, 0.70))

	-- One Material for all the wood, so its light is one light.
	local growths: { Growth } = {}
	local looks: { Material } = {}
	local function Plant(name: string, at: Vector3, big: number, born: number, tall: number, burst: boolean)
		local lean = CFrame.Angles(random:NextNumber(-0.12, 0.12), random:NextNumber(0, math.pi * 2), random:NextNumber(-0.12, 0.12))
		local place = stage.Frame * CFrame.new(at.X, at.Y, at.Z) * lean
		local mesh = Shapes.Mesh(name, place * CFrame.new(0, -30, 0), folder, 0.01, "Glass")
		local spray: ParticleEmitter? = nil
		if burst then
			local mount = Shapes.Mount(stage.Frame * CFrame.new(at.X, 0.1, at.Z), folder)
			spray = Fx.Emit(mount, "Spark", { Rate = 0, Color = Fx.Hues(PALE, MINT, VIOLET), Speed = NumberRange.new(2, 9), SpreadAngle = Vector2.new(48, 48), Scale = 0.07, Lifetime = NumberRange.new(0.4, 1.3), Brightness = 2.5 })
		end
		looks[1] = mesh[1].Part.MaterialInstance :: Material
		table.insert(growths, { Mesh = mesh, At = place, Big = big, Born = born, Tall = tall, Sprung = false, Burst = spray })
	end
	-- The line of trees, left and right by turns, taller toward the end, and the great one on the target.
	for index = 1, TREES do
		local t = (index - 0.5) / TREES
		local side = if index % 2 == 0 then 1 else -1
		local at = v(side * (0.75 + random:NextNumber(0, 1.5) + t * 0.8), -0.06, 2.2 + (far - 2.6) * t)
		Plant(`glass{index % 3 + 1}`, at, 2.0 + 2.4 * t + random:NextNumber(-0.3, 0.5), GROW + 2.2 * t, 0.85, true)
	end
	Plant("glass2", v(0, -0.08, far), 8.2, GROW + 2.55, 0.85, true)
	for index = 1, SPIKES do
		local t = (index - 0.5) / SPIKES
		local wide = 0.35 + t * 1.5 + random:NextNumber(0, 0.9)
		local at = v((if random:NextNumber() < 0.5 then -1 else 1) * wide, -0.05, 1.5 + (far - 0.4) * t)
		Plant("spike", at, random:NextNumber(0.35, 1.0), GROW + 2.2 * t + random:NextNumber(0, 0.25), 0.4, false)
	end
	local glass = looks[1]
	glass:SetMaterialParameter("tall", 7)
	glass:SetMaterialParameter("root", 0)

	-- What runs along the floor before them.
	local runner = Shapes.Mount(stage.Frame, folder)
	local lead = Fx.Light(runner, MINT, 0, 9)
	local fizz = Fx.Emit(runner, "Spark", { Rate = 0, Color = Fx.Hues(PALE, MINT), Speed = NumberRange.new(1, 5), Scale = 0.06, SpreadAngle = Vector2.new(60, 60), Brightness = 2.5 })
	local cracks: { { Part: BasePart, Born: number } } = {}
	for index = 1, 5 do
		local t = (index - 0.5) / 5
		local part = Shapes.Part("Block", v(4.6, 0.012, 4.6), stage.Frame * CFrame.new(0, 0.014 + index * 0.0015, 1.4 + (far - 1) * t), "Scorch", folder, true)
		Stage.Tune(part, { radius = 2.3, reach = 0, soot = 0.35, heat = 0, seed = index * 3.7, colour = v(0.10, 1, 0.60) })
		cracks[index] = { Part = part, Born = GROW + 2.2 * t - 0.35 }
	end
	local foot = Shapes.Mount(stage.Frame * CFrame.new(-0.2, 0.06, 0.36), folder)
	local tap = Fx.Light(foot, MINT, 0, 9)
	local chip = Fx.Emit(foot, "Spark", { Rate = 0, Color = Fx.Hues(PALE, MINT), Speed = NumberRange.new(2, 6), SpreadAngle = Vector2.new(60, 60), Scale = 0.05, Brightness = 2.5 })
	-- Light among the trees.
	local lamps: { PointLight } = {}
	for index = 1, 4 do
		local t = index / 4
		local mount = Shapes.Mount(stage.Frame * CFrame.new(if index % 2 == 0 then 0.9 else -0.9, 1.4 + t * 1.4, 1.6 + (far - 1.6) * t), folder)
		lamps[index] = Fx.Light(mount, if index % 2 == 0 then VIOLET else MINT, 0, 12, index == 4)
	end
	local wood = Shapes.Mount(stage.Frame * CFrame.new(0, 2.2, far * 0.55), folder)
	wood.Size = v(6, 4, far)
	local leaves = Fx.Emit(wood, "Mote", { Rate = 0, Texture = "shard", Color = Fx.Hues(PALE, MINT, VIOLET), Scale = 0.06, Speed = NumberRange.new(0.05, 0.3), Acceleration = v(0, -0.12, 0), Rotation = NumberRange.new(0, 360), RotSpeed = NumberRange.new(-90, 90), Lifetime = NumberRange.new(2, 4.5), Flicker = 0.7, FlickerRate = 4, Brightness = 2.2 })
	local dust = Fx.Emit(wood, "Mote", { Rate = 0, Texture = "shard", Color = Fx.Hues(PALE, MINT, VIOLET), Scale = 0.10, Speed = NumberRange.new(0.2, 2.2), Acceleration = v(0, 0.9, 0), Rotation = NumberRange.new(0, 360), RotSpeed = NumberRange.new(-200, 200), Lifetime = NumberRange.new(1.4, 3.6), NoiseStrength = 1.4, Flicker = 0.7, FlickerRate = 7, Brightness = 2.6 })

	local events = {
		{ STRIKE, function()
			chip:Emit(60)
			stage.Trauma = 0.4
			stage.Sound("knock")
		end },
		{ GROW - 0.3, function()
			fizz.Rate = 240
		end },
		{ GROW + 2.6, function()
			fizz.Rate = 0
			stage.Trauma = 0.5
			stage.Sound("chime", 1, 0.7)
		end },
		{ GROWN, function()
			leaves.Rate = 60
			stage.Sound("shimmer")
		end },
		{ RING, function()
			stage.Sound("chime", 1.2)
			stage.Sound("shimmer", 1.2, 1.2)
		end },
		{ BREAK, function()
			dust:Emit(900)
			dust.Rate = 120
			leaves.Rate = 0
			stage.Flash(MINT, 0.3)
			stage.Trauma = 0.35
			stage.Sound("shatter")
		end },
		{ BREAK + 0.9, function()
			dust.Rate = 0
		end },
	}

	local function Step(now: number, _: number)
		tap.Brightness = 10 * Stage.Fall(now - STRIKE, 0.4)
		mage.Glow = 1 + 2.4 * Stage.Hump(STRIKE - 0.1, STRIKE, GROWN, GROWN + 1, now) + 4 * Stage.Fall(now - RING, 0.5)
		local ran = math.clamp((now - (GROW - 0.35)) / 2.85, 0, 1)
		runner.CFrame = stage.Frame * CFrame.new(0, 0.2, 0.4 + (far - 0.4) * ran)
		lead.Brightness = 7 * Stage.Hump(GROW - 0.4, GROW - 0.2, GROW + 2.4, GROW + 2.7, now)
		for _, crack in cracks do
			local t = now - crack.Born
			crack.Part.Transparency = if t > 0 then 0.02 else 1
			Stage.Tune(crack.Part, { reach = Stage.Step(0, 0.7, t), heat = (0.6 + 1.6 * Stage.Fall(t, 0.6)) * (1 - 0.9 * Stage.Step(BREAK, BREAK + 1.4, now)) })
		end

		local broken = Stage.Step(BREAK - 0.05, BREAK + 0.10, now)
		for _, growth in growths do
			local t = now - growth.Born
			if t > 0 and not growth.Sprung then
				growth.Sprung = true
				if growth.Burst then
					growth.Burst:Emit(34)
					stage.Sound("grow", 0.5, 0.8 + (growth.Born % 0.5))
				end
			end
			if t > 0 and broken < 1 then
				-- Up past its size and back, thin first.
				local s = math.clamp(t / growth.Tall, 0, 1)
				local up = 1 + 1.9 * (s - 1) ^ 3 + 0.9 * (s - 1) ^ 2
				local wide = 1 - (1 - s) ^ 2 * 0.65
				Shapes.Move(growth.Mesh, growth.At, v(wide * up, up, wide * up) * growth.Big * (1 + 0.06 * broken))
			elseif broken >= 1 then
				Shapes.Move(growth.Mesh, growth.At * CFrame.new(0, -40, 0))
			end
		end
		local ring = now - RING
		local power = 0.45 + 0.35 * Stage.Step(GROWN - 1, GROWN + 0.6, now) + 0.10 * math.sin(now * 2.2)
		if ring > 0 then
			power += (0.35 + 0.30 * math.sin(ring * (18 + ring * 12))) * Stage.Step(0, 1.5, ring) * 2.6 + 0.8 * Stage.Fall(ring, 0.3)
		end
		glass:SetMaterialParameter("power", power)
		dial:SetMaterialParameter("ring", if ring > 0 then ring * 11 else -9)
		dial:SetMaterialParameter("wake", 12 * Stage.Step(GROW, GROWN, now) * (1 - Stage.Step(BREAK, BREAK + 1.4, now)))
		dial:SetMaterialParameter("power", 0.7)
		for index, lamp in lamps do
			lamp.Brightness = (1.6 + 2.2 * power) * Stage.Step(GROW + 2.2 * index / 4, GROW + 2.2 * index / 4 + 0.5, now) * (1 - Stage.Step(BREAK, BREAK + 1.2, now)) + 7 * Stage.Fall(now - BREAK, 0.4)
		end
		stage.Light(1 - 0.35 * Stage.Hump(1.4, 3, BREAK + 0.5, BREAK + 2, now), Color3.new(0.88, 1, 0.98))
		stage.Wind = v(0.7, 0, 0.3) + stage.Frame:VectorToWorldSpace(v(0, 1.5, -10)) * Stage.Hump(BREAK, BREAK + 0.15, BREAK + 0.4, BREAK + 1.2, now)
	end
	return Step, events
end

local COOL = { v(1.0, 1.5, 2.0), Color3.new(0.55, 1, 0.88), 1.6 }
local TOUCH = Acting.With(Acting.Push, { LeftAt = v(0.20, 1.34, 0.48), LeftFingers = v(-0.1, 0.7, 0.8), LeftPalm = v(0, -0.8, 0.6), LeftPoint = 1, LeftCurl = 0.7, LeftSpread = 0, Brow = 0.1, Lids = 0.2 })

return {
	Name = "Glasswood",
	Aimed = true,
	Long = LONG,
	Shots = {
		{ At = 0, Eye = { v(1.5, 0.75, 2.5), v(1.15, 0.5, 2.2) }, Look = { v(-0.05, 1.05, 0), v(-0.12, 0.75, 0.2) }, Lens = { 48, 46 }, Key = COOL },
		{ At = GROW - 0.12, Eye = { v(-3.7, 0.9, 1.0), v(-5.2, 1.7, 8.6) }, Look = { v(0.2, 0.7, 3.4), v(0.4, 2.2, 10.6) }, Lens = { 56, 62 }, Ease = "Both", Long = 2.9, Key = COOL },
		{ At = GROWN, Eye = { v(0.5, 0.7, -5.4), v(0.15, 1.2, -3.4) }, Look = { v(0, 1.7, -9.5), v(0, 1.6, -11) }, Space = "Aim", Lens = { 46, 40 }, Ease = "Linear", Key = COOL },
		{ At = RING - 0.65, Eye = { v(0.95, 1.55, 1.75), v(0.80, 1.55, 1.55) }, Look = { v(0.08, 1.52, 0.1) }, Lens = { 38 }, Ease = "Linear", Sharp = 1.7, Key = COOL },
		{ At = RING + 0.55, Eye = { v(-0.95, 1.85, -2.6), v(-0.85, 1.8, -2.2) }, Look = { v(0.1, 2.4, 6) }, Lens = { 60, 55 }, Ease = "Linear", Key = COOL },
		{ At = 10.0, Eye = { v(1.5, 1.2, 3.2), v(1.25, 1.35, 2.7) }, Look = { v(0, 1.45, 0), v(0, 1.55, 0) }, Lens = { 40 }, Ease = "Linear", Key = COOL },
	},
	Moves = {
		{ At = 0, Pose = Acting.Rest },
		{ At = 0.9, Pose = Acting.Lift, Over = 0.65 },
		{ At = STRIKE + 0.02, Pose = Acting.Strike, Over = 0.16, Ease = "In" },
		{ At = 3.6, Pose = Acting.Strike },
		{ At = 5.0, Pose = Acting.Rest },
		{ At = RING - 0.6, Pose = Acting.With(TOUCH, { LeftAt = v(0.22, 1.26, 0.36) }) },
		{ At = RING, Pose = TOUCH, Over = 0.35, Ease = "Out" },
		{ At = BREAK - 0.2, Pose = TOUCH },
		{ At = BREAK + 0.3, Pose = Acting.With(TOUCH, { LeftPoint = 0, LeftCurl = 0.05, LeftSpread = 0.9, LeftPalm = v(0, 0.6, 0.8) }), Ease = "Out" },
		{ At = 11, Pose = Acting.Rest, Over = 0.9 },
	},
	Make = Make,
} :: Stage.Spell
