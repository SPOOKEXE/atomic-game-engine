--!strict
-- 6: Lodestone. The rubble of the ruin gets up and circles her, faster and closer, until it strikes together over her hand,
-- melts, and cools to a small world with a ring and two moons.

local Show = (script.Parent :: any).Parent
local Acting = require(Show.Acting)
local Stage = require(script.Parent.Parent.Stage)
local Fx, Shapes = Stage.Fx, Stage.Shapes

local v = Vector3.new
local GOLD, AMBER, RUST = Color3.new(1, 0.84, 0.50), Color3.new(1, 0.56, 0.16), Color3.new(0.55, 0.12, 0.03)
local LIFT, SPIN, DRAW, FUSE, COOL, LET = 1.0, 2.3, 4.6, 6.0, 6.9, 10.2
local LONG = 12.2
local STONES = 46
local HEART = v(0.0, 2.75, 1.15) -- the middle of the small world, from her

type Stone = { Mesh: any, From: CFrame, Turn: number, Far: number, High: number, Pace: number, Lean: number, Late: number, Tumble: Vector3, Size: number }

local function Make(stage: Stage.Stage)
	local folder, mage = stage.Folder, stage.Mage
	local random = Random.new(5)
	local dial = stage.Set.Dial :: Material
	dial:SetMaterialParameter("light", v(1, 0.55, 0.14))
	local heart = stage.Frame:PointToWorldSpace(HEART)

	local stones: { Stone } = {}
	for index = 1, STONES do
		local turn = random:NextNumber(0, math.pi * 2)
		local far = 1.8 + 5.2 * math.sqrt(random:NextNumber())
		local size = 0.09 + 0.30 * random:NextNumber() ^ 2.2
		local from = stage.Frame * CFrame.new(math.sin(turn) * far, size * 0.25, math.cos(turn) * far) * CFrame.Angles(random:NextNumber(0, 6), random:NextNumber(0, 6), 0)
		stones[index] = {
			Mesh = Shapes.Mesh(({ "rock1", "rock2", "rock3", "shard1", "shard2" })[index % 5 + 1], from, folder, size, "Rock"),
			From = from, Turn = turn, Far = far, High = random:NextNumber(0.5, 3.0), Pace = random:NextNumber(0.8, 1.25), Lean = random:NextNumber(-0.25, 0.25),
			Late = random:NextNumber(0, 0.9), Tumble = v(random:NextNumber(-2, 2), random:NextNumber(-2, 2), random:NextNumber(-2, 2)), Size = size,
		}
	end
	local floor = Shapes.Mount(stage.Frame * CFrame.new(0, 0.1, 0), folder)
	floor.Size = v(9, 0.1, 9)
	local grit = Fx.Emit(floor, "Mote", { Rate = 0, Color = Fx.Hues(GOLD, AMBER), Scale = 0.045, Speed = NumberRange.new(0.3, 1.6), SpreadAngle = Vector2.new(8, 8), Acceleration = v(0, 0.9, 0), TangentialAcceleration = 3, RadialAcceleration = -0.8, Lifetime = NumberRange.new(1.6, 3.2), Brightness = 2 })
	local dirt = Fx.Emit(floor, "Smoke", { Rate = 0, Scale = 1.8, Color = Color3.new(0.40, 0.38, 0.40), Clear = { 0, 1, 0.2, 0.86, 1, 1 }, Speed = NumberRange.new(0.3, 1), TangentialAcceleration = 2, Lifetime = NumberRange.new(1.5, 3) })
	local sigil = Stage.Sigil(folder, stage.Frame * CFrame.new(0, 0.05, 0), 3.6, 0, v(1, 0.46, 0.08), 0.35, true)
	local hoops: { { Mesh: any, Lean: CFrame, Wide: number } } = {}
	for index = 1, 3 do
		hoops[index] = { Mesh = Shapes.Mesh(`hoop{index}`, CFrame.new(0, -40, 0), folder, 0.01), Lean = CFrame.Angles(index * 1.1, index * 0.7, 0.4), Wide = 0.78 + index * 0.17 }
	end

	-- The small world: hot, then with land and sea and air.
	local hot = Shapes.Part("Ball", Vector3.one, CFrame.new(heart.X, heart.Y, heart.Z), "Sun", folder, true)
	Stage.Tune(hot, { size = 0.5, power = 2.0, hot = v(1, 0.60, 0.20), warm = v(0.9, 0.12, 0.01) })
	local cool = Shapes.Part("Ball", Vector3.one, hot.CFrame, "World", folder, true)
	local air = Shapes.Part("Ball", Vector3.one, hot.CFrame, "Shock", folder, true)
	Stage.Tune(air, { colour = v(0.35, 0.65, 1), thin = 3.4, power = 1.2 })
	local ring = Shapes.Part("Block", v(3.0, 0.004, 3.0), hot.CFrame, "Rings", folder, true)
	local lamp = Fx.Light(hot, AMBER, 0, 12, true)
	local moons: { any } = { Shapes.Mesh("rock2", CFrame.new(0, -40, 0), folder, 0.05, "Rock"), Shapes.Mesh("rock1", CFrame.new(0, -40, 0), folder, 0.035, "Rock") }
	local fuse = Shapes.Mount(hot.CFrame, folder)
	local flare = Fx.Emit(fuse, "Glow", { Scale = 4, Color = Fx.Hues(GOLD, AMBER, RUST), Brightness = 2 })
	local sparks = Fx.Emit(fuse, "Spark", { Rate = 0, Color = Fx.Hues(GOLD, AMBER, RUST), Speed = NumberRange.new(2, 9), SpreadAngle = Vector2.new(180, 180), Scale = 0.07, Lifetime = NumberRange.new(0.5, 1.6), Brightness = 3 })
	local steam = Fx.Emit(fuse, "Smoke", { Rate = 0, Scale = 0.9, Color = Color3.new(0.75, 0.80, 0.9), Clear = { 0, 1, 0.2, 0.75, 1, 1 }, Speed = NumberRange.new(0.3, 1.2), SpreadAngle = Vector2.new(180, 180), Lifetime = NumberRange.new(0.8, 1.8), Acceleration = v(0, 0.5, 0) })
	local shock = Shapes.Part("Ball", Vector3.one, hot.CFrame, "Shock", folder, true)
	Stage.Tune(shock, { colour = v(1, 0.6, 0.25), thin = 7 })

	local events = {
		{ LIFT, function()
			grit.Rate, dirt.Rate = 90, 12
			stage.Trauma = 0.35
			stage.Sound("rumble")
		end },
		{ DRAW, function()
			grit.Rate = 220
			stage.Sound("charge", 0.8, 0.8)
		end },
		{ FUSE, function()
			grit.Rate, dirt.Rate = 0, 0
			flare:Emit(3)
			sparks:Emit(260)
			sparks.Rate = 60
			stage.Flash(GOLD, 0.6)
			stage.Trauma = 0.95
			stage.Sound("impact", 0.9, 1.1)
		end },
		{ COOL - 0.2, function()
			sparks.Rate = 8
			steam.Rate = 46
			stage.Sound("breath", 1, 0.7)
		end },
		{ COOL + 1.4, function()
			sparks.Rate, steam.Rate = 0, 0
			stage.Sound("shimmer")
		end },
	}

	local function Step(now: number, _: number)
		local lift = Stage.Step(LIFT, SPIN + 0.4, now)
		local draw = Stage.Step(DRAW, FUSE, now)
		-- They go round ever faster, so the angle is the sum of the speed.
		local t = math.max(now - LIFT, 0)
		local gone = 0.32 * t * t + 0.5 * math.max(now - DRAW, 0) ^ 3 * 1.6
		for _, stone in stones do
			local up = Stage.Step(LIFT + stone.Late, LIFT + stone.Late + 1.6, now)
			local pull = math.clamp((draw - stone.Late * 0.25) / 0.77, 0, 1) ^ 2.2
			local turn = stone.Turn + gone * stone.Pace * (2.4 / (0.9 + stone.Far * 0.35))
			local far = (0.9 + stone.Far * 0.48) * (1 - 0.25 * lift)
			far = stone.Far + (far - stone.Far) * up
			local ground = stage.Frame:PointToWorldSpace(v(math.sin(turn) * far, stone.Size * 0.25 + (stone.High + stone.Lean * far * math.sin(turn * 2)) * up + 0.05 * math.sin(now * 2 + stone.Turn * 5) * up, math.cos(turn) * far))
			-- At the end they go round the small world and not round her.
			local near = heart + v(math.sin(turn) * 0.9, stone.Lean * 2, math.cos(turn) * 0.9) * (1 - pull)
			local at = ground:Lerp(near, pull)
			local spin = stone.Tumble * (up * t * 0.6 + draw * 3)
			if now < FUSE then
				Shapes.Move(stone.Mesh, stone.From.Rotation * CFrame.Angles(spin.X, spin.Y, spin.Z) + at, stone.Size * (1 - 0.45 * pull))
			else
				Shapes.Move(stone.Mesh, CFrame.new(0, -40, 0))
			end
		end

		local since = now - FUSE
		local cold = Stage.Step(COOL - 0.1, COOL + 1.5, now)
		local leave = Stage.Step(LET, LONG - 0.3, now)
		local swell = if since < 0 then 0.30 * draw ^ 3 else 1.0 + 0.35 * Stage.Fall(since, 0.18) * math.cos(since * 18)
		local size = swell * 0.95
		local bob = v(0, 0.05 * math.sin(now * 1.4) + 2.6 * leave * leave, 0)
		local at = CFrame.new(heart.X, heart.Y, heart.Z) * CFrame.Angles(0.35, 0, 0.25) + bob
		hot.CFrame = at * CFrame.Angles(0, now * 0.8, 0)
		hot.Size = Vector3.one * math.max(size * (1 - 0.03 * cold), 0.02)
		hot.Transparency = if now > DRAW + 0.4 and cold < 1 then 0 else 1
		Stage.Tune(hot, { size = math.max(size, 0.1) / 2, power = 2.4 - 1.2 * cold })
		cool.CFrame = at * CFrame.Angles(0, now * 0.35, 0)
		cool.Size = Vector3.one * math.max(size, 0.02) * 1.002
		cool.Transparency = if since > 0.15 and cold > 0 then 0 else 1
		Stage.Tune(cool, { cold = cold })
		air.CFrame = at
		air.Size = Vector3.one * size * 1.05
		air.Transparency = if cold > 0.3 then 0.02 else 1
		Stage.Tune(air, { fade = Stage.Step(0.3, 1, cold) * 0.75 })
		local out = Stage.Step(COOL + 0.9, COOL + 2.3, now)
		ring.CFrame = at * CFrame.Angles(0, now * 0.3, 0)
		ring.Size = v(3.0, 0.004, 3.0) * (0.45 + 0.55 * out)
		ring.Transparency = if out > 0 then 0.02 else 1
		Stage.Tune(ring, { radius = 1.5 * (0.45 + 0.55 * out), fade = out })
		for index, moon in moons do
			local turn = now * (1.3 - index * 0.35) + index * 2.6
			local far = (1.25 + index * 0.38) * (0.4 + 0.6 * out)
			Shapes.Move(moon, at * CFrame.new(math.sin(turn) * far, 0.12 * math.sin(turn + 1), math.cos(turn) * far), if out > 0 then 0.075 - 0.02 * index else 0.001)
		end
		-- Three brass rings hold it while it is soft.
		local held = Stage.Hump(DRAW + 0.3, FUSE, COOL + 0.6, COOL + 1.4, now)
		for index, hoop in hoops do
			local natural = (hoop.Mesh[1].Size :: Vector3)
			local wide = hoop.Wide * 2 / math.max(natural.X, natural.Z, natural.Y)
			Shapes.Move(hoop.Mesh, CFrame.new(heart.X, heart.Y + bob.Y, heart.Z) * hoop.Lean * CFrame.fromAxisAngle(v(0.4, 1, 0.2 * index).Unit, now * (2.4 + index * 0.5) * (if index % 2 == 0 then -1 else 1)), wide * math.max(held, 0.001))
		end
		lamp.Brightness = (4 * draw ^ 3 * (if since < 0 then 1 else 0) + (if since > 0 then 7 + 14 * Stage.Fall(since, 0.25) else 0) * (1 - 0.93 * cold)) + 0.6 * cold * (1 - leave)
		lamp.Color = AMBER:Lerp(Color3.new(0.6, 0.8, 1), cold)
		shock.Transparency = if since > 0 and since < 0.7 then 0.02 else 1
		shock.Size = Vector3.one * (1 + 15 * (1 - math.exp(-math.max(since, 0) * 4.5)))
		Stage.Tune(shock, { fade = math.max(1 - since / 0.7, 0) ^ 1.6 })

		Stage.Write(sigil, (now - 0.7) / 1.4, 1 - Stage.Step(FUSE + 0.4, FUSE + 1.4, now), 0.6 + 0.4 * draw)
		dial:SetMaterialParameter("wake", 9 * Stage.Step(LIFT, DRAW, now) * (1 - Stage.Step(COOL, COOL + 1.5, now)))
		dial:SetMaterialParameter("power", 0.8)
		dial:SetMaterialParameter("ring", if since > 0 then since * 13 else -9)
		stage.Set.Pace = 1 + 7 * Stage.Hump(SPIN, DRAW + 1, COOL, COOL + 1.5, now)
		mage.Glow = 1 + 1.8 * Stage.Hump(LIFT, SPIN, FUSE, COOL, now)
		stage.Light(1 - 0.30 * Stage.Hump(SPIN, DRAW, COOL, COOL + 1.5, now), Color3.new(1, 0.97, 0.92))
		local swirl = Stage.Hump(LIFT, DRAW, FUSE, FUSE + 0.2, now)
		stage.Wind = v(0.7, 0, 0.3) + stage.Frame:VectorToWorldSpace(v(4 * math.sin(now * 2), 3.5, 3 * math.cos(now * 2))) * swirl + stage.Frame:VectorToWorldSpace(v(0, 1.5, -14)) * Stage.Hump(FUSE, FUSE + 0.12, FUSE + 0.35, FUSE + 1, now)
	end
	return Step, events
end

local WARM = { v(1.2, 1.5, 1.9), Color3.new(1, 0.72, 0.42), 1.5 }
local HOLD = Acting.With(Acting.Offer, { LeftAt = v(0.14, 1.72, 0.42), LeftFingers = v(-0.1, 0.45, 0.9), LeftPalm = v(0, 1, -0.4), LeftElbow = v(0.9, -0.4, 0), Neck = v(-9, 0, 0), Head = v(-14, 0, 0), Chest = v(-6, 0, 0), Lids = 0.1, Brow = 0.4, LeftSpread = 0.6 })

return {
	Name = "Lodestone",
	Long = LONG,
	Shots = {
		{ At = 0, Eye = { v(3.1, 0.30, 3.6), v(2.7, 0.38, 3.4) }, Look = { v(0.6, 0.7, 0.4), v(0.4, 1.2, 0) }, Lens = { 44, 48 }, Key = WARM },
		{ At = SPIN, Eye = { v(-4.6, 1.3, 3.2), v(-1.8, 1.6, 5.4) }, Look = { v(0, 1.6, 0) }, Lens = { 58, 54 }, Ease = "Linear", Key = WARM },
		{ At = DRAW, Eye = { v(0.95, 1.35, 1.9), v(0.75, 1.15, 1.75) }, Look = { v(0, 1.75, 0.2), v(0, 2.05, 0.4) }, Lens = { 52, 56 }, Ease = "Linear", Key = WARM },
		{ At = FUSE - 0.35, Eye = { v(-4.4, 1.5, 4.6), v(-4.0, 1.5, 4.2) }, Look = { v(0, 2.0, 0.8) }, Lens = { 50 }, Ease = "Out", Key = WARM },
		{ At = COOL + 0.1, Eye = { v(1.7, 2.3, 3.0), v(1.0, 2.5, 3.5) }, Look = { v(0.05, 2.55, 1.0), v(0.0, 2.70, 1.1) }, Lens = { 40, 38 }, Ease = "Linear", Key = WARM },
		{ At = 9.1, Eye = { v(-0.35, 1.75, -1.55), v(-0.45, 1.65, -1.95) }, Look = { v(0.02, 2.45, 1.2), v(0.02, 3.2, 1.6) }, Lens = { 52, 56 }, Ease = "Linear", Key = WARM },
	},
	Moves = {
		{ At = 0, Pose = Acting.Rest },
		{ At = LIFT + 0.6, Pose = Acting.With(Acting.Offer, { LeftAt = v(0.30, 1.05, 0.34), Neck = v(3, 0, 0), Head = v(2, 0, 0) }), Over = 1.0 },
		{ At = SPIN + 1, Pose = Acting.With(Acting.Open, { Head = v(-6, 0, 0), LeftAt = v(0.52, 1.28, 0.22) }) },
		{ At = DRAW, Pose = Acting.With(Acting.Open, { Head = v(-6, 0, 0), LeftAt = v(0.52, 1.28, 0.22) }) },
		{ At = FUSE - 0.05, Pose = Acting.With(HOLD, { LeftCurl = 0.9, LeftAt = v(0.14, 1.60, 0.42), Brow = -0.6 }) },
		{ At = FUSE + 0.12, Pose = HOLD, Ease = "Out" },
		{ At = 9.6, Pose = HOLD },
		{ At = LET + 0.4, Pose = Acting.With(HOLD, { LeftAt = v(0.16, 1.92, 0.42), LeftFingers = v(-0.1, 1, 0.5) }) },
		{ At = LONG, Pose = Acting.With(HOLD, { LeftAt = v(0.22, 1.70, 0.40), LeftFingers = v(-0.1, 1, 0.5) }) },
	},
	Make = Make,
} :: Stage.Spell
