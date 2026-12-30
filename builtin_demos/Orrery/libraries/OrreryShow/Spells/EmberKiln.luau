--!strict
-- 3: Ember Kiln. One ember on her palm. She breathes on it and sends it over the floor; it runs once round the target and
-- the ring it draws closes to a kiln of fire that stands higher than the ruins.

local Show = (script.Parent :: any).Parent
local Acting = require(Show.Acting)
local Stage = require(script.Parent.Parent.Stage)
local Fx, Shapes = Stage.Fx, Stage.Shapes

local v = Vector3.new
local WHITE, GOLD, ORANGE, RED = Color3.new(1, 0.90, 0.66), Color3.new(1, 0.62, 0.20), Color3.new(1, 0.30, 0.05), Color3.new(0.55, 0.05, 0.01)
local LIT, SEND, ROUND, CLOSED, KILN, OUT = 0.7, 2.75, 3.75, 5.05, 5.55, 9.0
local LONG = 11.8
local WIDE = 3.3 -- of the ring
local SITES = 16

local function Make(stage: Stage.Stage)
	local folder, mage, place = stage.Folder, stage.Mage, stage.AimFrame
	local ember = Shapes.Part("Ball", Vector3.one * 0.035, CFrame.identity, "Sun", folder, true)
	Stage.Tune(ember, { size = 0.05, power = 2.4, hot = v(1, 0.62, 0.22), warm = v(1, 0.20, 0.03) })
	local light = Fx.Light(ember, GOLD, 0, 7, true)
	local crumbs = Fx.Emit(ember, "Mote", { Rate = 0, Color = Fx.Hues(WHITE, GOLD, RED), Scale = 0.014, Lifetime = NumberRange.new(0.5, 1.3), Speed = NumberRange.new(0.05, 0.35), Acceleration = v(0, 0.5, 0), Brightness = 3, Flicker = 0.5 })
	local lick = Fx.Emit(ember, "Fire", { Rate = 0, Color = Fx.Hues(GOLD, ORANGE, RED), Scale = 0.12, Speed = NumberRange.new(0.05, 0.15), Lifetime = NumberRange.new(0.3, 0.55), Brightness = 1.1 })
	local breath = Fx.Emit(ember, "Spark", { Rate = 0, Color = Fx.Hues(WHITE, GOLD, RED), Scale = 0.028, Speed = NumberRange.new(1, 3.2), SpreadAngle = Vector2.new(16, 16), Lifetime = NumberRange.new(0.4, 1.1), Acceleration = v(0, 0.6, 0), Brightness = 3 })
	local run = Fx.Streak(ember, 0.22, 0.5, Fx.Hues(WHITE, GOLD, RED))
	local wake = Fx.Emit(ember, "Spark", { Rate = 0, Color = Fx.Hues(WHITE, GOLD, RED), Scale = 0.07, Speed = NumberRange.new(1, 5), SpreadAngle = Vector2.new(70, 70), Brightness = 3 })
	local trail = Fx.Emit(ember, "Fire", { Rate = 0, Color = Fx.Hues(GOLD, ORANGE, RED), Scale = 0.62, Speed = NumberRange.new(0.3, 0.9), Lifetime = NumberRange.new(0.5, 1.4), Brightness = 0.6 })

	-- Fires that stand where it has passed.
	local sites: { { Fire: ParticleEmitter, Spark: ParticleEmitter, Born: number, Lamp: PointLight? } } = {}
	for index = 1, SITES do
		local turn = (index - 0.5) / SITES * math.pi * 2
		local mount = Shapes.Mount(place * CFrame.Angles(0, turn + math.pi, 0) * CFrame.new(0, 0.12, WIDE), folder)
		mount.Size = v(0.7, 0.05, 0.4)
		local fire = Fx.Emit(mount, "Fire", { Rate = 0, Color = Fx.Hues(GOLD, ORANGE, RED), Scale = 1.5, Speed = NumberRange.new(0.8, 2.2), Lifetime = NumberRange.new(0.45, 0.95), Brightness = 0.55 })
		local spark = Fx.Emit(mount, "Spark", { Rate = 0, Color = Fx.Hues(WHITE, GOLD, RED), Scale = 0.05, Speed = NumberRange.new(1, 5), Acceleration = v(0, 1.5, 0), Lifetime = NumberRange.new(0.7, 2), Brightness = 3, TangentialAcceleration = 2 })
		sites[index] = { Fire = fire, Spark = spark, Born = ROUND + (CLOSED - ROUND) * index / SITES, Lamp = if index % 4 == 0 then Fx.Light(mount, ORANGE, 0, 11) else nil }
	end
	local sigil = Stage.Sigil(folder, place * CFrame.new(0, 0.05, 0), WIDE * 1.02, 3, v(1, 0.24, 0.03), 0.6, true)

	-- The kiln itself: a white core, a body, and a mantle that turns against it.
	local core = Shapes.Mesh("tube", place, folder, 1, "Flame", true)
	local body = Shapes.Mesh("tube", place, folder, 1, "Flame", true)
	local mantle = Shapes.Mesh("tube", place, folder, 1, "Flame", true)
	Stage.Tune(core[1].Part, { power = 2.4, rows = 6, speed = 4.6, twist = 0.35, tear = 0.75, taper = 0.5, hot = v(1, 0.86, 0.55), warm = v(1, 0.42, 0.08) })
	Stage.Tune(body[1].Part, { power = 1.5, rows = 5, speed = 3.8, twist = 0.55, tear = 1.0, swell = 0.34, taper = 0.55, hot = v(1, 0.60, 0.16), warm = v(1, 0.17, 0.02) })
	Stage.Tune(mantle[1].Part, { power = 1.1, rows = 4, speed = 3.0, twist = 0.8, tear = 1.25, swell = 0.5, taper = 0.5, hot = v(1, 0.40, 0.07), warm = v(0.75, 0.07, 0.01) })
	local lip = Shapes.Mesh("horn", place, folder, 1, "Flame", true)
	Stage.Tune(lip[1].Part, { power = 1.5, rows = 4, speed = -1.6, twist = 0.8, tear = 0.7, hot = v(1, 0.60, 0.16), warm = v(1, 0.17, 0.02) })
	local blaze = Shapes.Mount(place * CFrame.new(0, 3.2, 0), folder)
	local glow = Fx.Light(blaze, Color3.new(1, 0.50, 0.17), 0, 48, true)
	local bed = Shapes.Mount(place * CFrame.new(0, 0.3, 0), folder)
	bed.Size = v(4.5, 0.3, 4.5)
	local rise = Fx.Emit(bed, "Spark", { Rate = 0, Color = Fx.Hues(WHITE, GOLD, ORANGE, RED), Scale = 0.09, Speed = NumberRange.new(5, 14), SpreadAngle = Vector2.new(14, 14), Acceleration = v(0, 4, 0), TangentialAcceleration = 11, RadialAcceleration = -4, Lifetime = NumberRange.new(1, 2.6), Drag = 0.4, Brightness = 3 })
	local tongues = Fx.Emit(bed, "Fire", { Rate = 0, Color = Fx.Hues(GOLD, ORANGE, RED), Scale = 3.0, Speed = NumberRange.new(4, 9), Lifetime = NumberRange.new(0.5, 1.1), Brightness = 0.35 })
	local soot = Fx.Emit(blaze, "Smoke", { Rate = 0, Scale = 5, Color = Fx.Hues(Color3.new(0.30, 0.10, 0.04), Color3.new(0.05, 0.05, 0.06)), Clear = { 0, 1, 0.2, 0.6, 1, 1 }, Speed = NumberRange.new(5, 9), SpreadAngle = Vector2.new(25, 25), Lifetime = NumberRange.new(2, 4), Drag = 0.4, ZOffset = -1 })
	local flare = Fx.Emit(blaze, "Glow", { Scale = 14, Color = Fx.Hues(WHITE, GOLD, RED), Lifetime = NumberRange.new(0.5), Brightness = 2 })
	local shock = Shapes.Part("Ball", Vector3.one, place, "Shock", folder, true)
	Stage.Tune(shock, { colour = v(1, 0.42, 0.14), power = 1, thin = 8 })

	local scorch = Shapes.Part("Block", v(11, 0.012, 11), place * CFrame.new(0, 0.018, 0), "Scorch", folder, true)
	Stage.Tune(scorch, { radius = 5.5, reach = 0, seed = 4 })
	-- Ash and embers that come down when it is over.
	local sky = Shapes.Mount(place * CFrame.new(0, 7, 0), folder)
	sky.Size = v(16, 3, 30)
	local ash = Fx.Emit(sky, "Mote", { Rate = 0, EmissionDirection = Enum.NormalId.Bottom, Color = Fx.Hues(GOLD, ORANGE, RED), Scale = 0.045, Speed = NumberRange.new(0.6, 1.8), SpreadAngle = Vector2.new(40, 40), NoiseStrength = 1.6, Lifetime = NumberRange.new(3, 5), Flicker = 0.6, FlickerRate = 5, Brightness = 3 })

	local events = {
		{ LIT, function()
			crumbs.Rate, lick.Rate = 34, 22
			stage.Sound("flame", 0.4)
		end },
		{ 1.9, function()
			breath.Rate = 150
			stage.Sound("breath")
		end },
		{ SEND, function()
			breath.Rate, crumbs.Rate, lick.Rate = 0, 0, 0
			for _, ribbon in run do
				ribbon.Enabled = true
			end
			wake.Rate, trail.Rate = 260, 90
			stage.Sound("launch", 0.6, 1.3)
			stage.Sound("flame", 0.8)
		end },
		{ CLOSED, function()
			for _, ribbon in run do
				ribbon.Enabled = false
			end
			wake.Rate, trail.Rate = 0, 0
			stage.Sound("charge", 0.7)
		end },
		{ KILN, function()
			rise.Rate, tongues.Rate, soot.Rate, ash.Rate = 420, 60, 9, 60
			rise:Emit(260)
			tongues:Emit(24)
			flare:Emit(2)
			stage.Flash(Color3.new(1, 0.72, 0.4), 0.6)
			stage.Trauma = 1
			stage.Sound("impact", 0.9, 0.8)
			stage.Sound("roar")
		end },
		{ OUT, function()
			rise.Rate, tongues.Rate, soot.Rate = 0, 0, 3
			ash.Rate = 170
		end },
	}

	local palm0: Vector3 = v(0, 0, 0)
	local function Step(now: number, _: number)
		-- On her palm, then low over the floor, then round.
		local hand = mage:Joint("LeftHand") :: CFrame
		local palm = hand:PointToWorldSpace(v(0, -0.075, 0)) + v(0, 0.085 + 0.012 * math.sin(now * 2.3), 0)
		local at = palm
		if now >= SEND then
			if palm0.Magnitude == 0 then
				palm0 = palm
			end
			local first = place:PointToWorldSpace(v(0, 0.35, -WIDE))
			if now < ROUND then
				local t = ((now - SEND) / (ROUND - SEND)) ^ 1.25
				at = Stage.Bow(palm0, stage.Frame:PointToWorldSpace(v(-2.4, 0.0, 4)), first, t)
				at = v(at.X, math.max(at.Y, 0.30), at.Z)
			else
				local t = math.clamp((now - ROUND) / (CLOSED - ROUND), 0, 1)
				at = (place * CFrame.Angles(0, math.pi + t * math.pi * 2, 0)):PointToWorldSpace(v(0, 0.35, WIDE))
			end
		end
		local lit = Stage.Step(LIT, LIT + 0.7, now) * (1 - Stage.Step(CLOSED, CLOSED + 0.1, now))
		local blown = Stage.Hump(1.85, 2.2, 2.5, 2.7, now)
		local wide = if now < SEND then 0.030 + 0.016 * blown else 0.2
		ember.CFrame = stage.Frame.Rotation + at
		ember.Size = Vector3.one * wide * math.max(lit, 0.01)
		ember.Transparency = if lit <= 0 then 1 else 0
		light.Brightness = lit * (if now < SEND then 0.75 + 0.9 * blown + 0.12 * math.sin(now * 23) else 1.6 + 5.4 * Stage.Step(SEND + 0.1, SEND + 0.35, now))
		light.Range = if now < SEND then 5 else 14
		mage.Glow = 1 - 0.7 * Stage.Hump(0.2, 0.9, 5, 6, now)

		for _, site in sites do
			local on = Stage.Step(site.Born, site.Born + 0.15, now) * (1 - Stage.Step(OUT - 0.3, OUT + 0.5, now))
			site.Fire.Rate = 26 * on
			site.Spark.Rate = 16 * on
			if site.Lamp then
				site.Lamp.Brightness = 3.2 * on * (1 + 0.2 * math.sin(now * 19 + site.Born * 40)) * (1 - 0.6 * Stage.Step(KILN, KILN + 0.3, now))
			end
		end
		Stage.Write(sigil, (now - ROUND) / (CLOSED - ROUND + 0.3), 1 - Stage.Step(OUT, OUT + 0.6, now), 0.55 + 0.35 * Stage.Step(CLOSED, KILN, now))

		local since = now - KILN
		local up = 1 - math.exp(-math.max(since, 0) * 3.2)
		local out = Stage.Step(OUT - 0.2, OUT + 0.9, now)
		local seen = since > 0 and out < 1
		local beat = 1 + 0.04 * math.sin(now * 13) + 0.03 * math.sin(now * 21 + 1)
		for index, pipe in { core, body, mantle } do
			local wide_ = ({ 0.85, 1.45, 2.05 })[index] * beat * (0.35 + 0.65 * up) * (1 - 0.7 * out)
			local tall = ({ 13.5, 12.5, 10.5 })[index] * up * (1 + 0.15 * out)
			Shapes.Move(pipe, place * CFrame.Angles(0, now * ({ 1.2, 0.7, -0.5 })[index], 0), v(wide_, tall + 0.01, wide_))
			pipe[1].Part.Transparency = if seen then 0.02 else 1
			Stage.Tune(pipe[1].Part, { burn = (1 - out) * Stage.Step(0, 0.3, since) })
		end
		Shapes.Move(lip, place, v(1.15 * beat, 0.9 * up, 1.15 * beat))
		lip[1].Part.Transparency = if seen then 0.02 else 1
		Stage.Tune(lip[1].Part, { burn = 0.9 * (1 - out) })
		glow.Brightness = (17 * up * (1 + 0.12 * math.sin(now * 17) + 0.08 * math.sin(now * 29)) + 24 * Stage.Fall(since, 0.25)) * (1 - out) * (if since > 0 then 1 else 0)
		shock.Transparency = if since > 0 and since < 0.8 then 0.02 else 1
		shock.Size = Vector3.one * (2 + 22 * (1 - math.exp(-math.max(since, 0) * 4)))
		Stage.Tune(shock, { fade = math.max(1 - since / 0.8, 0) ^ 1.6 })

		scorch.Transparency = if now > ROUND then 0.02 else 1
		Stage.Tune(scorch, { reach = 0.45 * Stage.Step(ROUND, CLOSED, now) + 0.55 * up, heat = 0.35 * Stage.Step(ROUND, CLOSED, now) + 1.1 * up * (0.25 + 0.75 * Stage.Fall(math.max(now - OUT, 0), 1.6)) })
		-- Its light drowns the night.
		stage.Light(1 - 0.35 * Stage.Hump(0.2, 1.4, OUT, OUT + 1.5, now), Color3.new(1, 0.92, 0.86))
		local blast = stage.Frame:VectorToWorldSpace(v(0, 2.5, -13))
		stage.Wind = v(0.5, 0, 0.2) + blast * (Stage.Hump(KILN + 0.1, KILN + 0.3, KILN + 0.8, KILN + 1.4, now) + 0.35 * Stage.Hump(KILN + 0.6, KILN + 1, OUT - 0.4, OUT + 0.4, now))
	end
	return Step, events
end

local DIM = { v(1.1, 2.0, -0.6), Color3.new(0.5, 0.65, 1), 0.9 }
local FIRE = { v(0.5, 1.5, 2.6), Color3.new(1, 0.52, 0.22), 2.6 }
local PALM = Acting.With(Acting.Offer, { LeftAt = v(0.10, 1.30, 0.30), LeftElbow = v(0.9, -0.7, 0), Neck = v(10, 5, 0), Head = v(10, 6, 0) })

return {
	Name = "Ember Kiln",
	Aimed = true,
	Long = LONG,
	Shots = {
		{ At = 0, Eye = { v(0.34, 1.60, 1.12), v(0.30, 1.58, 0.92) }, Look = { v(0.04, 1.50, 0.15), v(0.05, 1.50, 0.15) }, Lens = { 42, 38 }, Ease = "Linear", Sharp = 0.95, Key = DIM },
		{ At = SEND + 0.18, Eye = { v(-1.7, 0.42, 1.2), v(-1.2, 0.5, 2.4) }, Look = { v(-0.6, 0.6, 3), v(0, 0.8, 9) }, Lens = { 58, 50 }, Ease = "In", Key = DIM },
		{ At = ROUND + 0.05, Eye = { v(4.8, 3.9, -5.6), v(5.4, 4.6, -4.2) }, Look = { v(0, 0.3, 0) }, Space = "Aim", Lens = { 52, 48 }, Ease = "Linear" },
		{ At = CLOSED - 0.05, Eye = { v(-1.1, 1.0, -2.6), v(-1.0, 0.95, -2.9) }, Look = { v(0.2, 2.0, 5), v(0.2, 4.0, 8) }, Lens = { 52, 60 }, Ease = "Both", Key = FIRE },
		{ At = 7.0, Eye = { v(0.60, 1.62, 1.25), v(0.42, 1.62, 1.05) }, Look = { v(-0.02, 1.62, 0), v(0, 1.62, 0) }, Lens = { 34, 32 }, Ease = "Linear", Sharp = 1.15, Key = FIRE },
		{ At = 8.2, Eye = { v(-7.5, 0.7, 5.6), v(-6.6, 0.6, 6.6) }, Look = { v(0.2, 4.6, 0), v(0.2, 1.0, -1.5) }, Space = "Aim", Lens = { 66, 50 }, Ease = "Both" },
		{ At = 10.0, Eye = { v(-0.95, 1.30, 2.0), v(-0.75, 1.42, 1.75) }, Look = { v(0.02, 1.46, 0), v(0.02, 1.55, 0) }, Lens = { 40 }, Ease = "Linear", Sharp = 1.95, Key = { v(0.4, 1.0, 2.4), Color3.new(1, 0.48, 0.2), 1.3 } },
	},
	Moves = {
		{ At = 0, Pose = PALM },
		{ At = 1.75, Pose = PALM },
		{ At = 2.1, Pose = Acting.With(PALM, { Neck = v(14, 5, 0), Head = v(10, 6, 0), Jaw = 5, Lids = 0.45, Chest = v(4, 0, 0) }) },
		{ At = 2.6, Pose = Acting.With(PALM, { Neck = v(12, 5, 0), Head = v(8, 6, 0), Jaw = 4, Lids = 0.4, Chest = v(4, 0, 0) }) },
		{ At = SEND + 0.2, Pose = Acting.With(Acting.Push, { LeftFingers = v(-0.1, 0.35, 1), LeftPalm = v(0, 1, -0.3), LeftAt = v(0.10, 1.30, 0.52) }), Ease = "Out" },
		{ At = ROUND + 0.3, Pose = Acting.Push },
		{ At = CLOSED, Pose = Acting.Grip },
		{ At = KILN - 0.1, Pose = Acting.With(Acting.Grip, { LeftAt = v(0.24, 1.18, 0.34), Hips = v(0, -0.07, 0) }) },
		{ At = KILN + 0.1, Pose = Acting.With(Acting.Raise, { StaffAt = v(-0.30, 1.07, 0.20), StaffUp = v(0.03, 1, -0.05), StaffReach = v(-0.35, 0.10, 1), LeftAt = v(0.34, 1.86, 0.18), LeftFingers = v(0.1, 1, 0.1), LeftPalm = v(-0.3, 0, 1) }), Ease = "Out" },
		{ At = OUT - 0.5, Pose = Acting.With(Acting.Raise, { StaffAt = v(-0.30, 1.07, 0.20), StaffUp = v(0.03, 1, -0.05), StaffReach = v(-0.35, 0.10, 1), LeftAt = v(0.34, 1.80, 0.20), LeftFingers = v(0.1, 1, 0.1), LeftPalm = v(-0.3, 0, 1) }) },
		{ At = OUT + 0.4, Pose = Acting.Grip, Ease = "Out" },
		{ At = LONG - 0.8, Pose = Acting.Rest },
	},
	Make = Make,
} :: Stage.Spell
