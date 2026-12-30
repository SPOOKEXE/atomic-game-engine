--!strict
-- 0: Daybreak. The night has been long enough. She lights a small sun on the head of her staff, lets it go, and it flies
-- through the great orrery to the edge of the world, where it stays.

local Show = (script.Parent :: any).Parent
local Acting = require(Show.Acting)
local Stage = require(script.Parent.Parent.Stage)
local Fx, Shapes = Stage.Fx, Stage.Shapes

local v = Vector3.new
local WHITE, GOLD, AMBER, ROSE = Color3.new(1, 0.95, 0.84), Color3.new(1, 0.80, 0.44), Color3.new(1, 0.50, 0.14), Color3.new(1, 0.42, 0.34)
local WARM, LIFT, KINDLE, FREE, FLY, RISE, FACE, LAST = 0.7, 2.3, 3.1, 5.4, 6.7, 8.7, 11.0, 13.6
local LONG = 17.0
local FAR = 2900 -- metres to where the sun stays

local function Make(stage: Stage.Stage)
	local folder, mage = stage.Folder, stage.Mage
	local dial = stage.Set.Dial :: Material
	dial:SetMaterialParameter("light", v(1, 0.66, 0.24))

	local sun = Shapes.Part("Ball", Vector3.one * 0.05, CFrame.new(0, -60, 0), "Sun", folder, true)
	Stage.Tune(sun, { hot = v(1, 0.70, 0.30), warm = v(1, 0.30, 0.04) })
	local corona = Shapes.Part("Ball", Vector3.one, sun.CFrame, "Halo", folder, true)
	Stage.Tune(corona, { wide = 4.5 })
	local lamp = Fx.Light(sun, GOLD, 0, 40, true)
	local streaks = Fx.Streak(sun, 1.0, 0.8, Fx.Hues(WHITE, GOLD, AMBER, ROSE))
	for _, streak in streaks do
		streak.Enabled = false
	end

	-- Embers are drawn up to the stone while it warms, and stream off the sun once it burns.
	local stone = Shapes.Mount(CFrame.identity, folder)
	stone.Size = Vector3.one * 0.2
	local flare = Fx.Emit(stone, "Glow", { Scale = 2.6, Color = Fx.Hues(WHITE, GOLD, AMBER), Brightness = 1.2 })
	local corners = Fx.Emit(stone, "Spark", { Rate = 0, Color = Fx.Hues(WHITE, GOLD, AMBER), Speed = NumberRange.new(1.5, 6), SpreadAngle = Vector2.new(180, 180), Scale = 0.06, Lifetime = NumberRange.new(0.6, 1.6), Brightness = 2 })
	local floor = Shapes.Mount(stage.Frame * CFrame.new(0, 0.1, 0), folder)
	floor.Size = v(12, 0.1, 12)
	local embers = Fx.Emit(floor, "Mote", { Rate = 0, Color = Fx.Hues(WHITE, GOLD, AMBER), Scale = 0.045, Speed = NumberRange.new(0.4, 1.8), SpreadAngle = Vector2.new(10, 10), Acceleration = v(0, 1.3, 0), TangentialAcceleration = 1.6, RadialAcceleration = -1.3, Lifetime = NumberRange.new(2, 3.6), Brightness = 2 })
	local rings: { { Sigil: Stage.Sigil, High: number, Late: number, Wide: number } } = {
		{ Sigil = Stage.Sigil(folder, stage.Frame * CFrame.new(0, 0.05, 0), 5.2, 1, v(1, 0.55, 0.14), 0.12, true), High = 0.05, Late = 0, Wide = 1 },
		{ Sigil = Stage.Sigil(folder, stage.Frame * CFrame.new(0, 0.06, 0), 2.6, 3, v(1, 0.70, 0.30), -0.3, true), High = 0.06, Late = 0.5, Wide = 1 },
	}
	-- Dust that the first light finds.
	local air = Shapes.Mount(stage.Frame * CFrame.new(0, 3, 4), folder)
	air.Size = v(26, 6, 26)
	local dust = Fx.Emit(air, "Mote", { Rate = 0, Color = Fx.Hues(WHITE, GOLD), Scale = 0.030, Speed = NumberRange.new(0.05, 0.3), Lifetime = NumberRange.new(3, 6), Brightness = 1.4, Flicker = 0.3 })
	local wash = Shapes.Part("Ball", Vector3.one, CFrame.new(0, -60, 0), "Shock", folder, true)
	Stage.Tune(wash, { colour = v(1, 0.62, 0.28), thin = 6 })

	local away = stage.Frame:PointToWorldSpace((stage.Set :: any).DAWN * FAR)
	local orrery = stage.Frame:PointToWorldSpace(v(0, 9.6, 39))
	local from = Vector3.zero

	local events = {
		{ WARM, function()
			embers.Rate = 60
			stage.Sound("shimmer", 0.6, 0.6)
		end },
		{ LIFT, function()
			embers.Rate = 190
			stage.Sound("charge", 1, 0.7)
		end },
		{ KINDLE, function()
			flare:Emit(1)
			corners:Emit(60)
			corners.Rate = 70
			stage.Flash(GOLD, 0.15)
			stage.Trauma = 0.35
			stage.Sound("flame", 1.1, 0.8)
		end },
		{ FLY, function()
			corners:Emit(70)
			corners.Rate, embers.Rate = 0, 0
			for _, streak in streaks do
				streak.Enabled = true
			end
			stage.Trauma = 0.6
			stage.Sound("launch", 1.1, 0.7)
		end },
		{ RISE, function()
			stage.Flash(Color3.new(1, 0.88, 0.66), 0.95)
			stage.Trauma = 0.3
			dust.Rate = 240
			for _, streak in streaks do
				streak.Enabled = false
			end
			stage.Sound("daybreak", 1.2)
		end },
	}

	local function Step(now: number, _: number)
		local head: Vector3 = mage:Stone()
		stone.CFrame = CFrame.new(head.X, head.Y, head.Z)
		local grown = Stage.Step(KINDLE - 0.15, KINDLE + 0.9, now)
		local off = Stage.Step(FREE, FLY, now)
		local over = head + v(0, 0.10 + 0.50 * grown + 1.7 * off, 0)
		local at, size = over, 0.10 + 0.72 * grown + 0.5 * off
		if now < FLY then
			from = over
		else
			-- Slow to leave, then gone; it grows on its way, so it is seen all the way out.
			local t = math.clamp((now - FLY) / (RISE - FLY), 0, 1)
			local through = Stage.Step(0, 0.52, t)
			local out = math.max((t - 0.45) / 0.55, 0) ^ 3
			at = Stage.Bow(from, from:Lerp(orrery, 0.5) + v(0, 3, 0), orrery, through):Lerp(away, out)
			size = 1.32 + 1.6 * through + 190 * out
		end
		-- It sinks a little under the edge while the light comes, and climbs out of the cloud sea.
		local dawn = Stage.Step(RISE - 0.1, RISE + 2.6, now)
		if now >= RISE then
			-- Behind her in the last shot it stands lower, in the middle of the rings.
			at = away + v(0, if now < LAST then 290 * (dawn - 1) else -215 + 45 * Stage.Step(LAST, LONG, now), 0)
			size = 192 + 40 * dawn
		end
		-- The haze of so many miles takes most of it.
		local veil = 1 + 6 * math.clamp((at.Z - 100) / FAR, 0, 1)
		local lit = now > KINDLE - 0.15
		sun.CFrame = CFrame.new(at.X, at.Y, at.Z) * CFrame.Angles(0.3, now * 0.5, 0)
		sun.Size = Vector3.one * size
		sun.Transparency = if lit then 0 else 1
		Stage.Tune(sun, { size = size / 2, power = (2.2 + 1.6 * Stage.Fall(math.max(now - KINDLE, 0), 0.4)) * (1 + 0.5 * dawn) * veil })
		corona.CFrame = sun.CFrame
		corona.Size = Vector3.one * size * 4.5
		corona.Transparency = if lit then 0.02 else 1
		Stage.Tune(corona, { power = (1.1 + 0.05 * math.sin(now * 5) + 0.3 * dawn) * veil })
		lamp.Range = 40 + 30 * off
		lamp.Brightness = (if lit then 1.5 * grown + 7 * off + 9 * Stage.Fall(now - KINDLE, 0.25) else 0) * (1 - Stage.Step(RISE - 0.8, RISE, now))
		-- Before it burns, the stone itself is warm.
		mage.Warmth = Stage.Step(WARM, LIFT, now)
		mage.Glow = 1 + 0.7 * Stage.Step(WARM, KINDLE, now) * (1 - Stage.Step(KINDLE, KINDLE + 1, now))

		for _, ring in rings do
			Stage.Write(ring.Sigil, (now - LIFT + 0.3 - ring.Late) / 1.5, 1 - Stage.Step(FLY + 0.2, FLY + 1.6, now), 0.55)
		end
		dial:SetMaterialParameter("wake", 14 * Stage.Step(WARM, KINDLE + 1, now) * (1 - Stage.Step(RISE, RISE + 2, now)))
		dial:SetMaterialParameter("power", 0.6)

		wash.CFrame = CFrame.new(from.X, from.Y, from.Z)
		local blown = now - FLY
		wash.Transparency = if blown > 0 and blown < 0.9 then 0.02 else 1
		wash.Size = Vector3.one * (2 + 26 * (1 - math.exp(-math.max(blown, 0) * 4)))
		Stage.Tune(wash, { fade = math.max(1 - blown / 0.9, 0) ^ 1.6 })

		stage.Set.Pace = 1 + 26 * Stage.Hump(FLY + 0.3, FLY + 1.0, RISE + 0.4, LONG - 2, now) + 5 * Stage.Step(KINDLE, FLY, now)
		stage.Light(1 - 0.35 * Stage.Hump(0.2, 1.6, RISE - 0.2, RISE + 0.3, now), Color3.new(1, 1, 1):Lerp(Color3.new(1, 0.95, 0.90), grown), dawn)
		stage.Wind = v(0.5, 0, 0.2) + stage.Frame:VectorToWorldSpace(v(0.4, 0.3, -1)) * (2.2 * Stage.Hump(KINDLE, KINDLE + 0.4, KINDLE + 1, KINDLE + 2, now) + 7 * Stage.Hump(FLY, FLY + 0.2, FLY + 0.7, FLY + 1.8, now) + 3.4 * Stage.Step(RISE, RISE + 1, now) * (1 - 0.6 * Stage.Step(FACE, LONG, now)))
	end
	return Step, events
end

local HUSH = { v(0.9, 1.9, 1.9), Color3.new(0.70, 0.80, 1), 1.2 }
local FIRE = { v(-0.5, 2.7, 1.9), Color3.new(1, 0.78, 0.55), 0.6 }
local DAWN = { v(0.5, 1.7, 3.2), Color3.new(1, 0.72, 0.46), 0.5 }
local HIGH = Acting.With(Acting.Raise, { StaffAt = v(-0.22, 1.66, 0.20), Lids = 0.10 })
local SEND = Acting.With(Acting.Raise, { StaffAt = v(-0.24, 1.52, 0.42), StaffUp = v(0.02, 0.86, 0.50), StaffReach = v(0.1, 0.5, 1), LeftAt = v(0.30, 1.42, 0.44), LeftFingers = v(0.2, 0.5, 0.9), LeftPalm = v(0, -0.6, 0.8), LeftElbow = v(0.7, -0.6, -0.2), Chest = v(4, 6, 0), Neck = v(-3, 0, 0), Head = v(-5, 0, 0), Lids = 0.06, Brow = 0.1 })
local STAND = Acting.With(Acting.Rest, { StaffAt = v(-0.34, 1.09, 0.17), Chest = v(-4, 0, 0), Neck = v(-3, 0, 0), Head = v(-5, 0, 0), Lids = 0.30, Brow = 0.35 })

return {
	Name = "Daybreak",
	Long = LONG,
	Shots = {
		{ At = 0, Eye = { v(1.05, 1.60, 1.35), v(0.85, 1.58, 1.15) }, Look = { v(-0.02, 1.58, 0.12) }, Lens = { 38, 36 }, Ease = "Linear", Sharp = 1.45, Key = HUSH },
		{ At = LIFT, Eye = { v(1.5, 0.9, 2.5), v(1.3, 0.7, 3.4) }, Look = { v(-0.08, 1.5, 0), v(-0.12, 2.3, 0) }, Lens = { 46, 54 }, Ease = "Both", Key = FIRE },
		{ At = 4.45, Eye = { v(0.62, 1.55, 1.10), v(0.55, 1.52, 1.02) }, Look = { v(-0.02, 1.68, 0), v(-0.02, 1.70, 0) }, Lens = { 40, 38 }, Ease = "Linear", Sharp = 1.2, Key = FIRE },
		{ At = FREE + 0.45, Eye = { v(1.5, 1.2, -4.6), v(1.0, 1.7, -4.0) }, Look = { v(0, 2.7, 2), v(0, 5.0, 14) }, Lens = { 58, 62 }, Ease = "Both", Long = 1.9, Key = FIRE },
		{ At = RISE - 0.5, Eye = { v(-1.6, 1.0, 6), v(0, 1.3, 9.5) }, Look = { v(0, 8, 39), v(0, 9.2, 39) }, Lens = { 60, 48 }, Ease = "Both", Key = FIRE },
		{ At = FACE, Eye = { v(0.92, 1.50, 1.28), v(0.66, 1.56, 1.10) }, Look = { v(0.0, 1.62, 0), v(0.0, 1.64, 0) }, Lens = { 36, 34 }, Ease = "Linear", Sharp = 1.35, Key = DAWN },
		{ At = LAST, Eye = { v(0, 1.35, -4.4), v(0, 2.0, -10.5) }, Look = { v(0, 3.0, 6), v(0, 4.7, 10) }, Lens = { 50, 46 }, Ease = "Both", Key = DAWN },
	},
	Moves = {
		{ At = 0, Pose = Acting.Focus },
		{ At = LIFT - 0.35, Pose = Acting.Focus },
		{ At = LIFT + 0.75, Pose = HIGH, Ease = "Out" },
		{ At = FLY - 0.45, Pose = Acting.With(HIGH, { StaffAt = v(-0.26, 1.70, 0.08), Chest = v(-10, 4, 0) }) },
		{ At = FLY + 0.12, Pose = SEND, Ease = "Out" },
		{ At = RISE + 0.6, Pose = SEND },
		{ At = FACE - 0.2, Pose = STAND },
		{ At = LONG, Pose = STAND },
	},
	Make = Make,
} :: Stage.Spell
