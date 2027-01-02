--!strict
-- 2: Tidecall. She strikes the floor and it turns to still water. A small moon rises over the target and draws the sea up to
-- it in a turning column; she shuts her hand, and all of it falls.

local Show = (script.Parent :: any).Parent
local Acting = require(Show.Acting)
local Stage = require(script.Parent.Parent.Stage)
local Fx, Shapes = Stage.Fx, Stage.Shapes

local v = Vector3.new
local PALE, SEA, DEEP = Color3.new(0.72, 0.95, 1), Color3.new(0.16, 0.66, 0.90), Color3.new(0.03, 0.24, 0.62)
local STRIKE, DRAW, FULL, SHUT, LAND = 1.25, 3.0, 5.6, 7.55, 8.15
local LONG = 11.4
local HIGH = 10.5 -- metres to the small moon

local function Make(stage: Stage.Stage)
	local folder, mage, place = stage.Folder, stage.Mage, stage.AimFrame
	local dial = stage.Set.Dial :: Material
	dial:SetMaterialParameter("light", v(0.15, 0.65, 0.95))

	local foot = Shapes.Mount(stage.Frame * CFrame.new(-0.2, 0.06, 0.33), folder)
	local tap = Fx.Light(foot, SEA, 0, 9)
	local splash = Fx.Emit(foot, "Spark", { Rate = 0, Color = Fx.Hues(PALE, SEA), Speed = NumberRange.new(1, 4.5), SpreadAngle = Vector2.new(55, 55), Scale = 0.045, Brightness = 2 })
	local ripple = Fx.Emit(foot, "Ring", { Scale = 5, Lifetime = NumberRange.new(1.1), Color = SEA, Orientation = Enum.ParticleOrientation.VelocityPerpendicular, Speed = NumberRange.new(0.01), SpreadAngle = Vector2.zero, Brightness = 1.5 })

	-- Drops that leave the floor and rise.
	local floor = Shapes.Mount(place * CFrame.new(0, 0.1, 0), folder)
	floor.Size = v(13, 0.1, 13)
	local drops = Fx.Emit(floor, "Mote", { Texture = "flare", Rate = 0, Color = Fx.Hues(PALE, SEA), Scale = 0.075, Lifetime = NumberRange.new(2.4, 4.2), Speed = NumberRange.new(0.3, 1.5), SpreadAngle = Vector2.new(6, 6), Acceleration = v(0, 0.8, 0), NoiseStrength = 0.15, Brightness = 2, RadialAcceleration = -0.5 })

	-- The moon that calls it.
	local crown = place * CFrame.new(0, HIGH, 0)
	local moon = Shapes.Part("Ball", Vector3.one * 2.2, crown, "Moon", folder, true)
	local moonLook = moon.MaterialInstance :: Material
	moonLook:SetMaterialParameter("size", 1.1)
	local halo = Shapes.Part("Ball", Vector3.one * 2.75, crown, "Shock", folder, true)
	Stage.Tune(halo, { colour = v(0.45, 0.8, 1), thin = 2.2, power = 1.2 })
	local moonlight = Fx.Light(moon, Color3.new(0.6, 0.85, 1), 0, 26, true)
	local sigil = Stage.Sigil(folder, place * CFrame.new(0, 0.05, 0), 3.8, 2, v(0.10, 0.55, 0.95), 0.35, true)
	local upper = Stage.Sigil(folder, crown * CFrame.new(0, -0.2, 0), 3.0, 2, v(0.10, 0.55, 0.95), -0.5, true)

	-- The column: a skin of water inside another that turns the other way, and four ropes of water round them.
	local inner = Shapes.Mesh("tube", place, folder, 1, "Tide", true)
	local outer = Shapes.Mesh("tube", place, folder, 1, "Tide", true)
	Stage.Tune(inner[1].Part, { speed = 1.5, twist = 1.1, swell = 0.30, glow = 0.6, flare = 1.1, deep = v(0.010, 0.09, 0.19) })
	Stage.Tune(outer[1].Part, { speed = 2.2, twist = 1.9, swell = 0.50, glow = 0.16, fade = 0.42, flare = 1.7, deep = v(0.02, 0.16, 0.30) })
	local spray = Shapes.Mount(place * CFrame.new(0, 0.5, 0), folder)
	spray.Size = v(3.5, 0.4, 3.5)
	local mist = Fx.Emit(spray, "Smoke", { Rate = 0, Scale = 2.6, Color = Color3.new(0.45, 0.66, 0.80), Clear = { 0, 1, 0.2, 0.80, 1, 1 }, Lifetime = NumberRange.new(1.2, 2.6), Speed = NumberRange.new(1, 4), SpreadAngle = Vector2.new(80, 80) })
	local flecks = Fx.Emit(spray, "Spark", { Rate = 0, Color = Fx.Hues(PALE, SEA), Speed = NumberRange.new(4, 9), Acceleration = v(0, -4, 0), TangentialAcceleration = 16, RadialAcceleration = -5, Scale = 0.06, SpreadAngle = Vector2.new(35, 35), Lifetime = NumberRange.new(0.8, 1.8), Brightness = 1.6 })

	-- When it comes down.
	local ground = Shapes.Mount(place * CFrame.new(0, 0.3, 0), folder)
	ground.Size = v(4, 0.4, 4)
	local burst = Fx.Emit(ground, "Spark", { Rate = 0, Color = Fx.Hues(PALE, SEA), Speed = NumberRange.new(5, 17), SpreadAngle = Vector2.new(62, 62), Scale = 0.12, Lifetime = NumberRange.new(0.8, 2.2), Acceleration = v(0, -13, 0), Brightness = 3 })
	local billow = Fx.Emit(ground, "Smoke", { Rate = 0, Scale = 4.6, Color = Color3.new(0.75, 0.95, 1), Clear = { 0, 1, 0.08, 0.5, 1, 1 }, Speed = NumberRange.new(4, 11), SpreadAngle = Vector2.new(86, 86), Drag = 2.4, Lifetime = NumberRange.new(1.4, 3) })
	local wave = Shapes.Mesh("horn", place, folder, 1, "Tide", true)
	Stage.Tune(wave[1].Part, { speed = 0.7, twist = 0.2, swell = 0.06, glow = 0.12, rise = 1.4, hem = 0.45 })
	local cloud = Shapes.Mount(place * CFrame.new(0, 11, -stage.Far / 2), folder)
	cloud.Size = v(20, 0.2, 26)
	local rain = Fx.Emit(cloud, "Spark", { Rate = 0, EmissionDirection = Enum.NormalId.Bottom, Color = PALE, Speed = NumberRange.new(5, 8), SpreadAngle = Vector2.new(2, 2), Scale = 0.10, Squash = { 0, 2, 1, 2 }, Acceleration = v(0, -9, 0), Lifetime = NumberRange.new(0.95, 1.15), Drag = 0, Brightness = 2 })

	local events = {
		{ STRIKE, function()
			splash:Emit(60)
			ripple:Emit(2)
			stage.Trauma = 0.45
			stage.Sound("knock")
			stage.Sound("tide")
		end },
		{ 2.1, function()
			drops.Rate = 130
		end },
		{ DRAW + 0.5, function()
			mist.Rate, flecks.Rate = 16, 210
			drops.Rate = 260
			stage.Sound("water")
		end },
		{ SHUT, function()
			drops.Rate, flecks.Rate = 0, 0
			stage.Trauma = 0.3
			stage.Sound("chime", 0.6)
		end },
		{ LAND, function()
			burst:Emit(420)
			billow:Emit(46)
			mist.Rate = 6
			rain.Rate = 900
			stage.Flash(PALE, 0.22)
			stage.Trauma = 0.95
			stage.Sound("splash")
		end },
		{ 10.2, function()
			rain.Rate = 200
		end },
	}

	local function Step(now: number, _: number)
		local struck = now - STRIKE
		dial:SetMaterialParameter("wet", Stage.Step(0, 1.6, struck) * (1 - 0.35 * Stage.Step(9.6, LONG, now)))
		dial:SetMaterialParameter("ring", if now < LAND then (if struck < 0 then -9 else struck * 9) else (now - LAND) * 12)
		dial:SetMaterialParameter("heart", if now < LAND then stage.Frame:PointToWorldSpace(v(-0.2, 0, 0.33)) else stage.Aim)
		dial:SetMaterialParameter("wake", 21 * Stage.Step(0, 2.4, struck) * (1 - Stage.Step(LAND, LAND + 2.5, now)))
		dial:SetMaterialParameter("power", 0.75)
		tap.Brightness = 9 * Stage.Fall(struck, 0.5)
		mage.Glow = 1 + 2.6 * Stage.Hump(STRIKE - 0.1, STRIKE + 0.1, LAND, LAND + 0.8, now)

		-- The moon comes up through the floor.
		local up = Stage.Step(2.2, 4.4, now)
		local gone = Stage.Step(LAND + 0.3, LAND + 1.6, now)
		local moonAt = place * CFrame.new(0, -1.4 + (HIGH + 1.4) * up, 0) * CFrame.Angles(0.2, now * 0.25, 0)
		moon.CFrame, halo.CFrame = moonAt, moonAt
		local shown = Stage.Step(2.0, 3.0, now) * (1 - gone)
		moonLook:SetMaterialParameter("bright", 1.1 * shown)
		moon.Transparency = if shown <= 0 then 1 else 0
		halo.Transparency = if shown <= 0 then 1 else 0.02
		Stage.Tune(halo, { fade = 0.8 * shown })
		moonlight.Brightness = 3.4 * shown

		Stage.Write(sigil, (now - 1.9) / 1.3, 1 - Stage.Step(LAND, LAND + 0.7, now), 0.7)
		Stage.Write(upper, (now - 4.0) / 1.2, 1 - Stage.Step(SHUT, SHUT + 0.4, now), 0.7)

		-- Up to the moon, and down.
		local rise = Stage.Step(DRAW, FULL - 0.5, now)
		local fall = math.clamp((now - SHUT) / (LAND - SHUT), 0, 1)
		local tall = HIGH * rise * (1 - fall * fall) + 0.01
		local seen = now > DRAW and now < LAND + 0.04
		local breath = 1 + 0.05 * math.sin(now * 2.1)
		local squeeze = 1 - 0.35 * Stage.Step(SHUT - 0.25, SHUT + 0.1, now) + 1.5 * fall ^ 3
		for index, skin in { inner, outer } do
			local wide = (if index == 1 then 1.25 else 1.75) * breath * squeeze * (0.5 + 0.5 * rise)
			Shapes.Move(skin, place * CFrame.Angles(0, now * (if index == 1 then 0.9 else -0.6), 0), v(wide, tall, wide))
			skin[1].Part.Transparency = if seen then 0.02 else 1
		end
		Stage.Tune(inner[1].Part, { rise = 0.9 + 0.3 * rise })
		Stage.Tune(outer[1].Part, { rise = 0.75 + 0.4 * rise })

		-- The ring of water that runs out over the floor.
		local since = now - LAND
		local out = 1.2 + 5.2 * (1 - math.exp(-math.max(since, 0) * 1.5))
		Shapes.Move(wave, place, v(out, 1.9 * math.max(1 - since / 1.9, 0) ^ 1.2 + 0.01, out))
		wave[1].Part.Transparency = if since > 0 and since < 1.9 then 0.02 else 1
		Stage.Tune(wave[1].Part, { fade = math.clamp(1.9 - since, 0, 1) })

		stage.Light(1 - 0.3 * Stage.Hump(2.2, 4, LAND, LAND + 1.5, now), Color3.new(0.85, 1, 1))
		stage.Wind = v(0.6, 0, 0.3) + stage.Frame:VectorToWorldSpace(v(2, 1, 3)) * Stage.Hump(3.4, 4.6, SHUT, SHUT + 0.3, now) + stage.Frame:VectorToWorldSpace(v(0, 2, -15)) * Stage.Hump(LAND + 0.25, LAND + 0.4, LAND + 0.7, LAND + 1.9, now)
	end
	return Step, events
end

local SOFT = { v(1.2, 1.9, 1.6), Color3.new(0.62, 0.88, 1), 1.8 }
local RAISED = Acting.With(Acting.Offer, { LeftAt = v(0.45, 1.47, 0.30), LeftFingers = v(0.2, 0.5, 0.8), LeftPalm = v(0, 0.9, -0.5), LeftElbow = v(0.9, -0.5, 0), Neck = v(-3, 4, 0), Head = v(-8, 4, 0), Lids = 0.12, Chest = v(-5, 2, 0) })

return {
	Name = "Tidecall",
	Aimed = true,
	Long = LONG,
	Shots = {
		{ At = 0, Eye = { v(-1.5, 0.28, 1.9), v(-1.25, 0.24, 1.6) }, Look = { v(-0.1, 0.75, 0.2), v(-0.15, 0.30, 0.3) }, Lens = { 48, 44 }, Key = SOFT },
		{ At = 1.95, Eye = { v(0.55, 1.25, 1.75), v(0.75, 1.45, 1.55) }, Look = { v(0.1, 1.30, 0.1), v(0.08, 1.52, 0.1) }, Lens = { 42, 38 }, Ease = "Linear", Sharp = 1.7, Key = SOFT },
		{ At = 3.35, Eye = { v(7.6, 0.45, 3.4), v(6.6, 0.55, 5.0) }, Look = { v(0, 2.6, 0), v(0, 5.4, 0) }, Space = "Aim", Lens = { 62, 70 }, Ease = "Both" },
		{ At = 5.55, Eye = { v(1.15, 1.70, -2.5), v(0.95, 1.65, -2.1) }, Look = { v(0, 2.7, 6), v(0, 3.2, 6) }, Lens = { 56, 52 }, Ease = "Linear", Key = SOFT },
		{ At = SHUT - 0.35, Eye = { v(-0.62, 1.55, 1.5), v(-0.52, 1.56, 1.35) }, Look = { v(0.10, 1.52, 0.1) }, Lens = { 36 }, Ease = "Linear", Sharp = 1.45, Key = SOFT },
		{ At = LAND - 0.22, Eye = { v(-8.0, 2.6, 6.5), v(-9.2, 3.0, 7.4) }, Look = { v(0.6, 2.4, 0), v(0.6, 1.5, -1.5) }, Space = "Aim", Lens = { 58, 54 }, Ease = "Out" },
		{ At = 9.45, Eye = { v(0.9, 1.35, 2.1), v(0.75, 1.42, 1.9) }, Look = { v(0.02, 1.42, 0), v(0.02, 1.52, 0) }, Lens = { 40 }, Ease = "Linear", Sharp = 2.1, Key = SOFT },
	},
	Moves = {
		{ At = 0, Pose = Acting.Rest },
		{ At = 0.95, Pose = Acting.Lift, Over = 0.7 },
		{ At = STRIKE + 0.02, Pose = Acting.Strike, Over = 0.16, Ease = "In" },
		{ At = 1.7, Pose = Acting.Strike },
		{ At = 3.2, Pose = RAISED, Over = 1.4 },
		{ At = 6.9, Pose = Acting.With(RAISED, { LeftAt = v(0.46, 1.56, 0.30) }) },
		{ At = SHUT, Pose = Acting.Grip, Over = 0.3, Ease = "Out" },
		{ At = LAND, Pose = Acting.With(Acting.Grip, { LeftAt = v(0.24, 1.12, 0.38), Hips = v(0, -0.05, 0.02) }), Over = 0.2, Ease = "In" },
		{ At = 9.2, Pose = Acting.With(Acting.Grip, { LeftAt = v(0.24, 1.12, 0.38), Hips = v(0, -0.05, 0.02) }) },
		{ At = 10.8, Pose = Acting.Rest },
	},
	Make = Make,
} :: Stage.Spell
