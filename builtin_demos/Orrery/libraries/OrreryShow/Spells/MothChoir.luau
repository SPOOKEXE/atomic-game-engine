--!strict
-- 9: Moth Choir. A spell for nobody and against nothing. One moth of light sits on her finger; it calls the others, out of
-- her hair and the cracks of the floor, until there are thousands, and together they are one.

local Show = (script.Parent :: any).Parent
local Acting = require(Show.Acting)
local Stage = require(script.Parent.Parent.Stage)
local Fx, Shapes = Stage.Fx, Stage.Shapes

local v = Vector3.new
local PEARL, SKY, ROSE, GOLD = Color3.new(0.92, 0.97, 1), Color3.new(0.40, 0.78, 1), Color3.new(1, 0.58, 0.86), Color3.new(1, 0.84, 0.52)
local WAKE, CALL, COLUMN, ONE, PASS = 0.9, 2.9, 4.8, 7.0, 10.2
local LONG = 13.0

type Moth = { Wings: { BasePart }, Body: BasePart, Feelers: { BasePart }, Size: number, Seed: number, Clear: number }

local function Make(stage: Stage.Stage)
	local folder, mage = stage.Folder, stage.Mage
	local dial = stage.Set.Dial :: Material
	dial:SetMaterialParameter("light", v(0.45, 0.72, 1))

	-- A moth is two wings that beat about its body. `Size` is one wing's length.
	local function Hatch(size: number, seed: number, look: string): Moth
		local wings: { BasePart }, feelers: { BasePart } = {}, {}
		for index = 1, 2 do
			local wing = Shapes.Part("Block", v(size, 0.002 * math.max(size, 1), size * 1.25), CFrame.new(0, -60, 0), look, folder, true)
			Stage.Tune(wing, { side = if index == 1 then 1 else -1, size = size, fade = 0 })
			wings[index] = wing
			feelers[index] = Shapes.Part("Cylinder", v(size * 0.30, size * 0.010, size * 0.010), CFrame.new(0, -60, 0), "Fur", folder)
		end
		local body = Shapes.Part("Ball", v(size * 0.065, size * 0.075, size * 0.50), CFrame.new(0, -60, 0), "Fur", folder)
		return { Wings = wings, Body = body, Feelers = feelers, Size = size, Seed = seed, Clear = if look == "Wing" then 0.02 else 0 }
	end
	-- Lays it at `frame`, whose +Z is where it flies and +Y its back. `beat` is the wings' angle over level, in degrees.
	local function Lay(moth: Moth, frame: CFrame, beat: number, shown: number, power: number)
		local size, there = moth.Size, shown > 0.001
		for index, wing in moth.Wings do
			local side = if index == 1 then 1 else -1
			wing.CFrame = frame * CFrame.Angles(0, 0, math.rad(beat) * side) * CFrame.new(side * size * 0.5, 0, 0)
			wing.Transparency = if there then moth.Clear else 1
			Stage.Tune(wing, { fade = shown, power = power })
			local feeler = moth.Feelers[index]
			feeler.CFrame = frame * CFrame.new(side * size * 0.03, size * 0.02, size * 0.22) * CFrame.Angles(0, -math.rad(90 - 28 * side), 0) * CFrame.Angles(0, 0, 0.35) * CFrame.new(size * 0.15, 0, 0)
			feeler.Transparency = if shown > 0.5 then 0 else 1
		end
		moth.Body.CFrame = frame * CFrame.new(0, 0, size * 0.02)
		moth.Body.Transparency = if shown > 0.5 then 0 else 1
	end
	local first = Hatch(0.075, 1, "DarkWing")
	local few: { Moth } = {}
	for index = 1, 9 do
		few[index] = Hatch(0.06 + 0.012 * (index % 4), index * 3.1, "DarkWing")
	end
	local great = Hatch(7.5, 2, "Wing")

	local perch = Shapes.Mount(CFrame.identity, folder)
	local gleam = Fx.Light(perch, SKY, 0, 4)
	local pollen = Fx.Emit(perch, "Mote", { Rate = 0, Color = Fx.Hues(PEARL, SKY), Scale = 0.010, Speed = NumberRange.new(0.02, 0.12), Acceleration = v(0, -0.12, 0), Lifetime = NumberRange.new(0.8, 1.8), Brightness = 2.4, Flicker = 0.5 })

	-- The many. They come out of the floor and her hair, then go round and up.
	local floor = Shapes.Mount(stage.Frame * CFrame.new(0, 0.1, 0), folder)
	floor.Size = v(11, 0.1, 11)
	local rise = Fx.Emit(floor, "Moth", { Rate = 0, Color = Fx.Hues(SKY, PEARL, ROSE), Scale = 0.20, Speed = NumberRange.new(0.5, 1.5), SpreadAngle = Vector2.new(35, 35), Acceleration = v(0, 1.0, 0), TangentialAcceleration = 2.6, RadialAcceleration = -0.9, Lifetime = NumberRange.new(3, 5), Brightness = 1.0 })
	local hair = Shapes.Mount(CFrame.identity, folder)
	hair.Size = v(0.3, 0.7, 0.2)
	local loose = Fx.Emit(hair, "Moth", { Rate = 0, Color = Fx.Hues(SKY, PEARL), Scale = 0.12, Speed = NumberRange.new(0.3, 0.9), SpreadAngle = Vector2.new(70, 70), Acceleration = v(0, 0.5, 0), Lifetime = NumberRange.new(2, 3.6), Brightness = 1.0 })
	local pillar = Shapes.Mount(stage.Frame * CFrame.new(0, 2.6, 0), folder)
	pillar.Size = v(6.5, 3, 6.5)
	local column = Fx.Emit(pillar, "Moth", { Rate = 0, Shape = Enum.ParticleEmitterShape.Cylinder, ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface, ShapeInOut = Enum.ParticleEmitterShapeInOut.Outward, Color = Fx.Hues(PEARL, SKY, ROSE, GOLD), Scale = 0.23, Speed = NumberRange.new(0.1, 0.6), Acceleration = v(0, 2.2, 0), TangentialAcceleration = 6.5, RadialAcceleration = -3.6, NoiseStrength = 1.4, Drag = 0.6, Lifetime = NumberRange.new(3.4, 5.4), Brightness = 1.0 })
	local dust = Fx.Emit(pillar, "Mote", { Rate = 0, Color = Fx.Hues(PEARL, SKY, ROSE), Scale = 0.035, Speed = NumberRange.new(0.1, 0.6), Acceleration = v(0, 0.7, 0), TangentialAcceleration = 3, RadialAcceleration = -1.6, Lifetime = NumberRange.new(2, 4), Brightness = 2, Flicker = 0.5 })
	local lamps: { PointLight } = {}
	for index = 1, 3 do
		local mount = Shapes.Mount(stage.Frame * CFrame.new(math.sin(index * 2.1) * 2.4, 1.6 + index * 0.9, math.cos(index * 2.1) * 2.4), folder)
		lamps[index] = Fx.Light(mount, if index == 2 then ROSE else SKY, 0, 11)
	end
	local sigil = Stage.Sigil(folder, stage.Frame * CFrame.new(0, 0.05, 0), 4.6, 2, v(0.28, 0.60, 1), 0.16, true)
	-- What falls off the great one.
	local body = Shapes.Mount(CFrame.identity, folder)
	body.Size = v(11, 0.4, 7)
	local shed = Fx.Emit(body, "Mote", { Rate = 0, Color = Fx.Hues(PEARL, SKY, ROSE), Scale = 0.075, Speed = NumberRange.new(0.1, 0.8), SpreadAngle = Vector2.new(180, 180), Acceleration = v(0, -0.55, 0), Lifetime = NumberRange.new(2.4, 4.6), Brightness = 2.4, Flicker = 0.5 })
	local escort = Fx.Emit(body, "Moth", { Rate = 0, Color = Fx.Hues(PEARL, SKY, GOLD), Scale = 0.2, Speed = NumberRange.new(0.5, 2), SpreadAngle = Vector2.new(180, 180), Lifetime = NumberRange.new(2, 4), Brightness = 1.0 })
	local glow = Fx.Light(body, SKY, 0, 26, true)

	local events = {
		{ WAKE, function()
			pollen.Rate = 26
			stage.Sound("chime", 0.5, 1.5)
		end },
		{ CALL, function()
			loose.Rate = 46
			stage.Sound("shimmer", 0.8)
		end },
		{ CALL + 0.5, function()
			rise.Rate = 110
			stage.Sound("wings", 0.7)
		end },
		{ COLUMN, function()
			column.Rate, dust.Rate = 620, 200
			pollen.Rate = 0
			loose.Rate = 20
			stage.Sound("wings")
		end },
		{ ONE - 0.2, function()
			column.Rate, rise.Rate, loose.Rate = 90, 20, 0
			stage.Sound("shimmer", 1.2, 0.7)
		end },
		{ ONE + 0.7, function()
			shed.Rate, escort.Rate = 320, 50
			column.Rate, dust.Rate = 0, 40
			stage.Sound("wings", 1.2, 0.6)
		end },
		{ PASS + 1.4, function()
			shed.Rate, escort.Rate = 30, 0
		end },
	}

	local function Step(now: number, _: number)
		-- The first sits, opens and shuts its wings, and leaves when the others are called.
		local finger = mage:Joint("LeftIndex3") :: CFrame
		local tip = finger:PointToWorldSpace(v(0, -0.020, 0)) + v(0, 0.012, 0)
		local here = Stage.Step(WAKE - 0.2, WAKE + 0.8, now)
		local away = Stage.Step(COLUMN - 0.9, COLUMN + 1.2, now)
		local off = stage.Frame:VectorToWorldSpace(v(math.sin(now * 3) * 0.5 * away, 2.6 * away, 0.6 * away + math.cos(now * 2.3) * 0.4 * away))
		local at = tip + off
		local slow = 38 + 34 * math.sin(now * 2.4) + 6 * math.sin(now * 7)
		local quick = 20 + 50 * math.sin(now * 46)
		Lay(first, CFrame.new(at.X, at.Y, at.Z) * stage.Frame.Rotation * CFrame.Angles(-0.5, -0.9 + away * now, 0), slow + (quick - slow) * math.min(away * 8, 1), here * (1 - Stage.Step(0.8, 1, away)), 1.5)
		perch.CFrame = CFrame.new(at.X, at.Y, at.Z)
		gleam.Brightness = 0.55 * here * (1 - away)

		-- Those that are near enough to be seen as moths fly round her head and shoulders.
		for index, moth in few do
			local t = now * (0.8 + 0.07 * index) + moth.Seed
			local come = Stage.Step(CALL + index * 0.14, CALL + index * 0.14 + 0.8, now) * (1 - Stage.Step(ONE - 0.6, ONE + 0.6, now))
			local function Way(u: number): Vector3
				local wide = 0.75 + 0.35 * math.sin(u * 0.7 + index)
				return stage.Frame:PointToWorldSpace(v(math.sin(u) * wide, 1.55 + 0.42 * math.sin(u * 1.3 + index) + 0.05 * math.sin(u * 6), math.cos(u) * wide))
			end
			local spot, next_ = Way(t), Way(t + 0.05)
			Lay(moth, CFrame.lookAt(spot, spot - (next_ - spot).Unit), 18 + 52 * math.sin(now * (38 + index) + index), come, 1.4)
		end

		hair.CFrame = (mage:Joint("Chest") :: CFrame) * CFrame.new(0, 0.12, -0.16)
		-- Together: it opens its wings over her, beats twice, and goes over the camera to the moon.
		local made = Stage.Step(ONE, ONE + 1.7, now)
		local go = math.max(now - PASS, 0)
		local beat = now * 2.0
		local lift = 6.6 + 0.55 * math.sin(beat - 1.2) + go * go * 1.5 - 1.6 * (1 - made)
		local ahead = 2.0 - go * go * 3.6
		local nose = stage.Frame * CFrame.new(0, lift, ahead) * CFrame.Angles(math.rad(-58 + 34 * math.min(go * 0.6, 1)), math.pi, 0)
		Lay(great, nose, 16 + 30 * math.sin(beat) * made + 40 * (1 - made), made * (1 - Stage.Step(1.9, 2.7, go)), 0.75 + 0.35 * made)
		body.CFrame = nose
		glow.Brightness = 5.5 * made * (1 - Stage.Step(1.6, 2.6, go))

		for index, lamp in lamps do
			lamp.Brightness = 1.9 * Stage.Hump(CALL + 0.4 * index, COLUMN + 0.6, PASS, PASS + 1.6, now) * (0.85 + 0.15 * math.sin(now * 2 + index))
		end
		Stage.Write(sigil, (now - CALL) / 1.8, 1 - Stage.Step(PASS + 0.4, PASS + 1.8, now), 0.45)
		dial:SetMaterialParameter("wake", 13 * Stage.Step(CALL, COLUMN + 1, now) * (1 - Stage.Step(PASS, PASS + 2, now)))
		dial:SetMaterialParameter("power", 0.55)
		mage.Glow = 1 + 1.4 * Stage.Hump(CALL, COLUMN, PASS, PASS + 1.5, now)
		stage.Light(1 - 0.32 * Stage.Hump(CALL, COLUMN, PASS + 0.5, PASS + 2, now), Color3.new(0.95, 0.96, 1))
		stage.Wind = v(0.6, 0, 0.3) + stage.Frame:VectorToWorldSpace(v(1.6 * math.sin(now * 1.7), 2.6, -1.5)) * Stage.Hump(COLUMN, COLUMN + 1, PASS, PASS + 1.8, now)
	end
	return Step, events
end

local PEARLY = { v(0.8, 1.7, 1.8), Color3.new(0.72, 0.86, 1), 1.5 }
local FINGER = Acting.With(Acting.Offer, { LeftAt = v(0.14, 1.40, 0.36), LeftFingers = v(-0.55, 0.62, 0.45), LeftPalm = v(-0.5, -0.6, 0), LeftElbow = v(0.9, -0.6, 0), LeftPoint = 1, LeftCurl = 0.62, LeftSpread = 0, Neck = v(4, 4, 0), Head = v(6, 6, 0), Lids = 0.28 })
local GIVE = Acting.With(Acting.Raise, { StaffAt = v(-0.30, 1.07, 0.20), StaffUp = v(0.03, 1, -0.05), StaffReach = v(-0.35, 0.10, 1), RightElbow = v(-0.55, -0.6, -0.75), LeftAt = v(0.36, 1.78, 0.26), LeftFingers = v(0.15, 0.95, 0.3), LeftPalm = v(-0.2, 0.3, 0.9), LeftSpread = 0.7, Brow = 0.5, Lids = 0.05 })

return {
	Name = "Moth Choir",
	Long = LONG,
	Shots = {
		{ At = 0, Eye = { v(0.62, 1.66, 1.25), v(0.48, 1.64, 1.02) }, Look = { v(0.06, 1.58, 0.2), v(0.05, 1.58, 0.22) }, Lens = { 38, 34 }, Ease = "Linear", Sharp = 0.9, Key = PEARLY },
		{ At = CALL + 0.1, Eye = { v(-1.7, 1.4, 2.4), v(-0.4, 1.5, 3.0) }, Look = { v(0, 1.5, 0) }, Lens = { 46, 50 }, Ease = "Linear", Key = PEARLY },
		{ At = COLUMN, Eye = { v(5.6, 0.7, 5.8), v(2.6, 0.9, 8.2) }, Look = { v(0, 2.0, 0), v(0, 3.8, 0) }, Lens = { 56, 62 }, Ease = "Both", Key = PEARLY },
		{ At = ONE + 0.45, Eye = { v(-2.0, 0.55, 8.8), v(-1.2, 0.5, 9.8) }, Look = { v(0, 4.4, 0.5), v(0, 4.8, 0.5) }, Lens = { 62, 60 }, Ease = "Linear", Key = PEARLY },
		{ At = 8.9, Eye = { v(0.80, 1.50, 1.45), v(0.66, 1.46, 1.28) }, Look = { v(0.02, 1.66, 0), v(0.02, 1.70, 0) }, Lens = { 40, 38 }, Ease = "Linear", Sharp = 1.45, Key = PEARLY },
		{ At = PASS - 0.25, Eye = { v(0.5, 0.9, 4.6), v(0.4, 1.0, 4.0) }, Look = { v(0, 3.6, 0), v(0, 4.6, -6) }, Lens = { 72, 60 }, Ease = "Both", Key = PEARLY },
	},
	Moves = {
		{ At = 0, Pose = FINGER },
		{ At = CALL - 0.1, Pose = FINGER },
		{ At = COLUMN - 0.6, Pose = Acting.With(FINGER, { LeftAt = v(0.24, 1.56, 0.36), Head = v(-3, 6, 0), Neck = v(-2, 4, 0), Lids = 0.12 }) },
		{ At = COLUMN + 0.7, Pose = GIVE },
		{ At = ONE + 1.4, Pose = Acting.Open },
		{ At = PASS, Pose = Acting.With(Acting.Open, { Lids = 0.05, Brow = 0.6 }) },
		{ At = LONG - 0.6, Pose = Acting.With(GIVE, { LeftAt = v(0.40, 1.60, 0.24) }) },
	},
	Make = Make,
} :: Stage.Spell
