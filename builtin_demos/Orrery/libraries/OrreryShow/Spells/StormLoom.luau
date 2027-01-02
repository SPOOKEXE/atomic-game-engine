--!strict
-- 5: Storm Loom. Clouds close over the target. From her staff she throws threads of lightning from peg to peg of a ring in
-- the air until it is strung like a loom; then she cuts the web, and all of it comes down at once.

local Show = (script.Parent :: any).Parent
local Acting = require(Show.Acting)
local Stage = require(script.Parent.Parent.Stage)
local Fx, Shapes = Stage.Fx, Stage.Shapes

local v = Vector3.new
local WHITE, LILAC, INDIGO = Color3.new(0.94, 0.90, 1), Color3.new(0.62, 0.42, 1), Color3.new(0.20, 0.10, 0.95)
local CALL, WEAVE, WOVEN, CUT = 1.1, 2.7, 6.0, 7.3
local LONG = 11.6
local PEGS, HIGH, WIDE = 9, 7.6, 3.6
local PROBES = { 6.35, 6.62, 6.95 } -- the small strikes before the great one

local function Make(stage: Stage.Stage)
	local folder, mage, place = stage.Folder, stage.Mage, stage.AimFrame
	local random = Random.new(77)
	local dial = stage.Set.Dial :: Material
	dial:SetMaterialParameter("light", v(0.45, 0.22, 1))

	-- The roof of cloud, lit from inside.
	local roof = Shapes.Mount(place * CFrame.new(0, HIGH + 2.6, 0), folder)
	roof.Size = v(15, 1.2, 15)
	local cloud = Fx.Emit(roof, "Smoke", { Rate = 0, Scale = 8.5, Color = Color3.new(0.42, 0.40, 0.56), Clear = { 0, 1, 0.25, 0.35, 0.8, 0.45, 1, 1 }, Lifetime = NumberRange.new(5, 7), Speed = NumberRange.new(0.1, 0.5), TangentialAcceleration = 0.5, RotSpeed = NumberRange.new(-9, 9), LightInfluence = 0.9 })
	local flickers: { { Lamp: PointLight, Seed: number } } = {}
	for index = 1, 3 do
		local turn = index / 3 * math.pi * 2
		local mount = Shapes.Mount(place * CFrame.new(math.sin(turn) * 3.6, HIGH + 2.4, math.cos(turn) * 3.6), folder)
		flickers[index] = { Lamp = Fx.Light(mount, if index == 2 then INDIGO else LILAC, 0, 16), Seed = index * 17.3 }
	end

	-- The loom: two rings of writing with pegs between them.
	local centre = place * CFrame.new(0, HIGH, 0)
	local rim = Stage.Sigil(folder, centre, WIDE * 1.12, 0, v(0.42, 0.16, 1), 0.3, true)
	local eye = Stage.Sigil(folder, place * CFrame.new(0, HIGH - 1.5, 0), WIDE * 0.55, 3, v(0.42, 0.16, 1), -0.7, true)
	local mark = Stage.Sigil(folder, place * CFrame.new(0, 0.05, 0), 3.4, 1, v(0.42, 0.16, 1), 0.25, true)
	local pegs: { { Part: BasePart, At: Vector3, Born: number } } = {}
	for index = 1, PEGS do
		local turn = index / PEGS * math.pi * 2
		local at = centre:PointToWorldSpace(v(math.sin(turn) * WIDE, 0, math.cos(turn) * WIDE))
		local part = Shapes.Part("Ball", Vector3.one * 0.22, CFrame.new(at.X, at.Y, at.Z), "Force", folder, true)
		Stage.Tune(part, { size = 0.2, colour = v(0.35, 0.14, 1), core = v(0.9, 0.8, 1), flow = 4, solid = 0.9, power = 1.5 })
		part.Transparency = 1
		Fx.Emit(part, "Star", { Rate = 5, Color = LILAC, Scale = 0.55, Enabled = false, Brightness = 1.5 })
		pegs[index] = { Part = part, At = at, Born = WEAVE + (WOVEN - 0.5 - WEAVE) * ((index * 4) % PEGS) / PEGS }
	end
	-- A thread goes from each peg to the fourth one on, in the order they are strung.
	local threads: { { Bolt: any, From: number, To: number, Born: number } } = {}
	for index = 1, PEGS do
		local from = ((index - 1) * 4) % PEGS + 1
		local to = (from - 1 + 4) % PEGS + 1
		threads[index] = { Bolt = Fx.Bolt(folder, LILAC, 0.17, 8), From = from, To = to, Born = WEAVE + (WOVEN - 0.4 - WEAVE) * (index - 1) / PEGS }
	end
	local cast = Fx.Bolt(folder, WHITE, 0.16, 16)
	local castToo = Fx.Bolt(folder, LILAC, 0.30, 16)
	local halo = Fx.Bolt(folder, LILAC, 0.07, 8)

	-- What comes down.
	local great: { any } = {}
	for index = 1, 7 do
		great[index] = Fx.Bolt(folder, if index == 1 then WHITE elseif index % 2 == 0 then LILAC else INDIGO, if index == 1 then 1.5 else 0.62, 16)
	end
	local branches: { any } = {}
	for index = 1, 6 do
		branches[index] = Fx.Bolt(folder, LILAC, 0.16, 8)
	end
	local column = Shapes.Mesh("tube", place, folder, 1, "Force", true)
	Stage.Tune(column[1].Part, { colour = v(0.32, 0.12, 1), core = v(0.95, 0.9, 1), flow = -9, grain = 1.1, solid = 0.1, power = 1.2 })
	local ground = Shapes.Mount(place * CFrame.new(0, 0.25, 0), folder)
	ground.Size = v(2.5, 0.2, 2.5)
	local flash = Fx.Light(ground, LILAC, 0, 42, true)
	local sparks = Fx.Emit(ground, "Spark", { Rate = 0, Color = Fx.Hues(WHITE, LILAC, INDIGO), Speed = NumberRange.new(5, 22), SpreadAngle = Vector2.new(78, 78), Scale = 0.12, Lifetime = NumberRange.new(0.5, 1.8), Brightness = 3 })
	local chips = Fx.Emit(ground, "Chip", { Speed = NumberRange.new(5, 14), Scale = 0.13 })
	local smoke = Fx.Emit(ground, "Smoke", { Rate = 0, Scale = 4, Speed = NumberRange.new(2, 8), SpreadAngle = Vector2.new(88, 88), Drag = 2.6, Color = Color3.new(0.30, 0.27, 0.42), Lifetime = NumberRange.new(2, 4.5) })
	local flare = Fx.Emit(ground, "Glow", { Scale = 12, Color = Fx.Hues(WHITE, LILAC, INDIGO), Lifetime = NumberRange.new(0.4), Brightness = 2.5 })
	local wave = Fx.Emit(ground, "Ring", { Scale = 15, Lifetime = NumberRange.new(0.5), Color = LILAC, Orientation = Enum.ParticleOrientation.VelocityPerpendicular, Speed = NumberRange.new(0.01), SpreadAngle = Vector2.zero, Brightness = 2 })
	local crawl: { any } = {}
	for index = 1, 6 do
		crawl[index] = Fx.Bolt(folder, LILAC, 0.09, 8)
	end
	local scorch = Shapes.Part("Block", v(10, 0.012, 10), place * CFrame.new(0, 0.018, 0), "Scorch", folder, true)
	Stage.Tune(scorch, { radius = 5, reach = 0, colour = v(0.42, 0.18, 1), seed = 9 })
	local floor = stage.Aim

	local events: { { any } } = {
		{ CALL, function()
			cloud.Rate = 13
			stage.Sound("thunder", 0.4)
		end },
		{ WEAVE - 0.1, function()
			stage.Sound("crackle")
		end },
		{ WOVEN, function()
			stage.Sound("charge", 0.8)
		end },
		{ CUT, function()
			cloud.Rate = 3
			sparks:Emit(320)
			chips:Emit(70)
			smoke:Emit(36)
			flare:Emit(3)
			wave:Emit(1)
			smoke.Rate = 4
			stage.Flash(Color3.new(0.92, 0.88, 1), 1)
			stage.Trauma = 1
			stage.Sound("thunder", 1.3)
			stage.Sound("impact")
		end },
		{ 9.2, function()
			cloud.Rate = 0
			smoke.Rate = 1
		end },
	}
	for index, at in PROBES do
		table.insert(events, { at, function()
			stage.Trauma = 0.5
			sparks:Emit(40)
			stage.Flash(LILAC, 0.22)
			stage.Sound("crackle", 1, 0.9 + index * 0.1)
		end })
	end

	local function Step(now: number, _: number)
		-- Lightning takes a new path so many times a second.
		local beat = math.floor(now * 22)
		local stone = mage:Stone() :: Vector3
		mage.Glow = 1 + 2.8 * Stage.Hump(CALL, CALL + 0.4, CUT, CUT + 0.7, now) * (0.8 + 0.2 * math.sin(beat * 2.3))

		local live = 1 - Stage.Step(CUT, CUT + 0.12, now)
		for _, flicker in flickers do
			local noise = math.max(math.sin(now * 5.1 + flicker.Seed) * math.sin(now * 13.7 + flicker.Seed * 3), 0) ^ 2
			flicker.Lamp.Brightness = (1.0 + 13 * noise) * Stage.Step(CALL + 0.4, WEAVE, now) * (1 - Stage.Step(CUT + 0.6, 9.5, now))
		end
		Stage.Write(rim, (now - CALL - 0.6) / 1.3, live, 0.55 + 0.4 * Stage.Step(WOVEN, CUT, now))
		Stage.Write(eye, (now - 4.2) / 1.4, live, 0.6 + 0.8 * Stage.Step(WOVEN, CUT, now))
		Stage.Write(mark, (now - WOVEN + 0.2) / 0.9, 1 - Stage.Step(CUT, CUT + 0.3, now), 0.7)

		local target: Vector3? = nil
		for index, thread in threads do
			local t = now - thread.Born
			local from, to = pegs[thread.From], pegs[thread.To]
			local on = t > 0 and live > 0.5
			from.Part.Transparency = if on or now > thread.Born then (if live > 0.5 then 0.02 else 1) else 1
			if on then
				-- The end of it flies from one peg to the next; there it stays, and hums.
				local run = math.clamp(t / 0.30, 0, 1)
				local tip = from.At:Lerp(to.At, run)
				local hum = 0.55 + 0.25 * math.sin(beat * 1.7 + index) + 1.3 * Stage.Fall(t, 0.16) + 0.6 * Stage.Step(WOVEN, CUT, now)
				Fx.Strike(thread.Bolt, from.At, tip, 0.035 + 0.05 * Stage.Fall(t, 0.2), hum, beat * 0.31 + index * 5.7)
				if t < 0.36 then
					target = tip
				end
			else
				Fx.Strike(thread.Bolt, from.At, to.At, 0, 0, 0)
			end
		end
		-- From her staff to the end she is leading.
		local throwing = target ~= nil
		local aim = target or centre.Position
		Fx.Strike(cast, stone, aim, 0.07, if throwing then 1 else 0, beat * 0.77)
		Fx.Strike(castToo, stone, aim, 0.10, if throwing then 0.7 else 0, beat * 0.41 + 3)
		local spin = beat * 1.9
		local near = stone + v(math.sin(spin) * 0.28, math.cos(spin * 1.7) * 0.28, math.cos(spin) * 0.28)
		Fx.Strike(halo, stone, near, 0.25, if now > CALL + 0.3 and now < CUT then 0.8 else 0, beat * 0.53)

		-- The small ones feel for the floor.
		local probe = 0
		for index, at in PROBES do
			local t = now - at
			if t >= 0 and t < 0.16 then
				probe = index
			end
		end
		local since = now - CUT
		local blow = if since >= 0 then (if since < 0.42 then 1 - 0.5 * since / 0.42 else math.max(1 - (since - 0.42) / 0.2, 0) * 0.5) else 0
		-- It goes out and strikes again along the same way, as lightning does.
		if since > 0.14 and since < 0.19 or since > 0.29 and since < 0.33 then
			blow *= 0.15
		end
		local top = centre.Position + v(0, 1.6, 0)
		for index, bolt in great do
			if index == 1 and probe > 0 then
				local turn = probe * 2.3
				Fx.Strike(bolt, centre.Position, floor + v(math.sin(turn) * 1.6, 0, math.cos(turn) * 1.6), 0.10, 0.35, beat * 0.2 + probe)
			else
				local turn = index * 2.4
				local off = if index == 1 then Vector3.zero else v(math.sin(turn), 0, math.cos(turn)) * 0.35
				local start = if index == 1 then top else pegs[(index * 2) % PEGS + 1].At
				Fx.Strike(bolt, start, floor + off, if index == 1 then 0.045 else 0.09, blow * (if index == 1 then 1 else 0.8), math.floor(since * 16) * 0.37 + index * 9.1)
			end
		end
		for index, bolt in branches do
			local turn = index * 1.7 + 0.5
			local from = floor + v(0, 2 + index * 0.8, 0)
			Fx.Strike(bolt, from, from + v(math.sin(turn) * 3.2, -1.6, math.cos(turn) * 3.2), 0.16, blow, math.floor(since * 16) * 0.21 + index * 3.3)
		end
		Shapes.Move(column, place, v(0.55 + since * 0.8, HIGH + 1.6, 0.55 + since * 0.8))
		column[1].Part.Transparency = if since > 0 and since < 0.55 then 0.02 else 1
		Stage.Tune(column[1].Part, { fade = 0.45 * math.max(1 - since / 0.55, 0) })
		flash.Brightness = 30 * blow + (if probe > 0 then 8 else 0) + 3 * Stage.Fall(since, 1.4)

		-- What is left of it runs over the floor.
		local left = Stage.Fall(since - 0.3, 1.0)
		for index, bolt in crawl do
			local on = since > 0.3 and since < 3.2 and random:NextNumber() < 0.75
			local turn = index * 1.05 + math.floor(now * 7) * 0.7
			local out = 1.2 + 3.4 * ((index * 0.37 + math.floor(now * 7) * 0.61) % 1)
			local from = floor + v(math.sin(turn) * 0.6, 0.06, math.cos(turn) * 0.6)
			Fx.Strike(bolt, from, floor + v(math.sin(turn + 0.3) * out, 0.06, math.cos(turn + 0.3) * out), 0.12, if on then left + 0.25 else 0, beat * 0.9 + index)
		end
		scorch.Transparency = if since > 0 then 0.02 else 1
		Stage.Tune(scorch, { reach = 0.3 + 0.7 * (1 - math.exp(-math.max(since, 0) * 9)), heat = 2.2 * Stage.Fall(since, 0.5) + 0.9 * Stage.Fall(since, 2.4) })
		dial:SetMaterialParameter("ring", if since > 0 then since * 14 else -9)
		dial:SetMaterialParameter("wake", 14 * Stage.Step(CALL, WEAVE, now) * (1 - Stage.Step(CUT, CUT + 1.5, now)))
		dial:SetMaterialParameter("power", 0.6 + 0.3 * math.sin(beat))
		stage.Light(1 - 0.62 * Stage.Hump(CALL, WEAVE + 0.4, CUT + 1.2, CUT + 3, now), Color3.new(0.92, 0.88, 1))
		local gust = 0.5 + 0.5 * math.sin(now * 3.1)
		stage.Wind = v(0.7, 0, 0.3) + stage.Frame:VectorToWorldSpace(v(3 * gust, 1.6, -5 - 3 * gust)) * Stage.Hump(CALL, WEAVE, CUT, CUT + 0.2, now) + stage.Frame:VectorToWorldSpace(v(0, 2.5, -17)) * Stage.Hump(CUT + 0.05, CUT + 0.2, CUT + 0.7, CUT + 1.4, now)
	end
	return Step, events
end

local COLD = { v(-1.0, 2.1, 1.7), Color3.new(0.72, 0.62, 1), 1.9 }
local LEAD = Acting.With(Acting.Raise, { StaffAt = v(-0.16, 1.62, 0.40), StaffUp = v(0.05, 0.88, 0.42), StaffReach = v(0.1, 0.1, 0.9), LeftAt = v(0.42, 1.24, 0.28), LeftFingers = v(0.4, 0.1, 0.9), LeftPalm = v(-0.3, -0.9, 0), Brow = -0.6 })

return {
	Name = "Storm Loom",
	Aimed = true,
	Long = LONG,
	Shots = {
		{ At = 0, Eye = { v(-2.3, 1.0, 2.6), v(-1.9, 0.75, 2.4) }, Look = { v(0.2, 1.35, 0), v(0.1, 2.0, -0.4) }, Lens = { 46, 52 }, Ease = "Both", Key = COLD },
		{ At = 2.45, Eye = { v(1.5, 1.5, -2.7), v(2.4, 1.2, -1.9) }, Look = { v(-0.1, 3.0, 5), v(-0.2, 3.3, 5.5) }, Lens = { 60, 56 }, Ease = "Linear", Key = COLD },
		{ At = 4.1, Eye = { v(-3.6, 0.6, 3.6), v(-2.5, 0.5, 4.3) }, Look = { v(0, 7.0, 0) }, Space = "Aim", Lens = { 66 }, Ease = "Linear" },
		{ At = 5.5, Eye = { v(-0.72, 1.60, 1.30), v(-0.60, 1.58, 1.12) }, Look = { v(-0.02, 1.62, 0.1), v(0, 1.62, 0.1) }, Lens = { 40, 36 }, Ease = "Linear", Sharp = 1.25, Key = COLD },
		{ At = 6.28, Eye = { v(7.2, 1.3, 7.6), v(7.0, 1.2, 7.3) }, Look = { v(0.2, 4.5, 0), v(0.2, 4.2, 0) }, Space = "Aim", Lens = { 70, 68 }, Ease = "Linear" },
		{ At = CUT + 0.95, Eye = { v(-1.3, 1.1, -3.1), v(-1.15, 1.2, -2.7) }, Look = { v(0.1, 1.5, 5), v(0.1, 1.3, 6) }, Lens = { 48, 44 }, Ease = "Linear", Key = COLD },
		{ At = 9.9, Eye = { v(0.95, 1.45, 1.9), v(0.80, 1.52, 1.65) }, Look = { v(0.02, 1.50, 0), v(0.02, 1.58, 0) }, Lens = { 38 }, Ease = "Linear", Sharp = 1.85, Key = COLD },
	},
	Moves = {
		{ At = 0, Pose = Acting.Rest },
		{ At = CALL + 0.3, Pose = Acting.Raise, Over = 0.8 },
		{ At = 2.3, Pose = Acting.Raise },
		{ At = WEAVE, Pose = LEAD },
		{ At = 3.4, Pose = Acting.With(LEAD, { StaffAt = v(-0.32, 1.60, 0.34), StaffUp = v(-0.30, 0.86, 0.36), Chest = v(-6, -8, 0) }) },
		{ At = 4.1, Pose = Acting.With(LEAD, { StaffAt = v(-0.04, 1.62, 0.40), StaffUp = v(0.34, 0.86, 0.36), Chest = v(-6, 10, 0) }) },
		{ At = 4.8, Pose = Acting.With(LEAD, { StaffAt = v(-0.30, 1.62, 0.36), StaffUp = v(-0.26, 0.88, 0.36), Chest = v(-6, -6, 0) }) },
		{ At = WOVEN, Pose = Acting.With(Acting.Raise, { StaffAt = v(-0.22, 1.76, 0.16), Lids = 0.2, Brow = -0.7 }) },
		{ At = CUT - 0.18, Pose = Acting.With(Acting.Raise, { StaffAt = v(-0.22, 1.80, 0.10), Brow = -0.9, Chest = v(-10, 0, 0) }) },
		{ At = CUT + 0.02, Pose = Acting.Strike, Ease = "In" },
		{ At = 9.0, Pose = Acting.Strike },
		{ At = 10.4, Pose = Acting.Rest },
	},
	Make = Make,
} :: Stage.Spell
