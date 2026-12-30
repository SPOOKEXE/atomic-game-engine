--!strict
-- 7: Hollow Star. She takes the light out of her own staff and pinches it shut until nothing is left but a hole. It hangs
-- over the target and eats: light, sparks, the floor. She closes her hand, it closes too, and gives back all at once.

local Show = (script.Parent :: any).Parent
local Acting = require(Show.Acting)
local Stage = require(script.Parent.Parent.Stage)
local HoleLight = require(Show.Parent.HoleLight)
local Fx, Shapes = Stage.Fx, Stage.Shapes

local v = Vector3.new
local WHITE, GOLD, ROSE, DARK = Color3.new(1, 0.95, 0.88), Color3.new(1, 0.70, 0.36), Color3.new(0.95, 0.28, 0.20), Color3.new(0.30, 0.03, 0.10)
local PINCH, SEND, OPEN, WIDE_AT, SHUT, BURST = 1.0, 2.35, 3.3, 4.3, 7.75, 8.35
local LONG = 11.8
local HIGH, HOLE = 3.7, 0.33 -- the shadow of the hole looks 2.6 times as wide as it is
local STONES = 54

type Stone = { Mesh: any, From: CFrame, Turn: number, Far: number, Late: number, Size: number, Tumble: Vector3 }

local function Make(stage: Stage.Stage)
	local folder, mage, place = stage.Folder, stage.Mage, stage.AimFrame
	local random = Random.new(8)
	local dial = stage.Set.Dial :: Material
	dial:SetMaterialParameter("light", v(1, 0.42, 0.16))
	local centre = place:PointToWorldSpace(v(0, HIGH, 0))

	local lens = Instance.new("GravitationalLens")
	lens.HorizonRadius = 0.01
	lens.WarpRadius = 0.05
	lens.Spin = 0.45
	lens.Enabled = false
	lens.Parent = folder
	lens.Shader = HoleLight.Install()
	-- The gas goes round in this plane.
	local lean = place.Rotation * CFrame.Angles(math.rad(14), 0, math.rad(-17))
	local bead = Shapes.Part("Ball", Vector3.one * 0.05, CFrame.identity, "Void", folder, true)
	local mount = Shapes.Mount(CFrame.new(centre.X, centre.Y, centre.Z), folder)
	local glow = Fx.Light(mount, GOLD, 0, 24, true)
	local gleam = Fx.Light(bead, GOLD, 0, 4)
	local drawn = Fx.Emit(bead, "Spark", { Rate = 0, Color = Fx.Hues(WHITE, GOLD), Shape = Enum.ParticleEmitterShape.Sphere, ShapeInOut = Enum.ParticleEmitterShapeInOut.Inward, ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface, Acceleration = Vector3.zero, Lifetime = NumberRange.new(0.25, 0.4), Speed = NumberRange.new(0.5, 0.9), SpreadAngle = Vector2.zero, Scale = 0.02, Drag = 0, Brightness = 2 })

	-- Light and dust that fall in, round and round.
	local reach = Shapes.Mount(lean + centre, folder)
	reach.Size = v(11, 1.0, 11)
	local fall = Fx.Emit(reach, "Spark", { Rate = 0, Color = Fx.Hues(ROSE, GOLD, WHITE), Shape = Enum.ParticleEmitterShape.Cylinder, ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface, Speed = NumberRange.new(0.2, 0.8), Acceleration = Vector3.zero, RadialAcceleration = -9, TangentialAcceleration = 6, Drag = 0.5, Scale = 0.075, Lifetime = NumberRange.new(0.8, 1.35), Brightness = 2.4 })
	local floor = Shapes.Mount(place * CFrame.new(0, 0.2, 0), folder)
	floor.Size = v(9, 0.1, 9)
	local peel = Fx.Emit(floor, "Mote", { Rate = 0, Color = Fx.Hues(DARK, GOLD), Scale = 0.06, Speed = NumberRange.new(0.5, 2), Acceleration = v(0, 5, 0), TangentialAcceleration = 5, RadialAcceleration = -4, Lifetime = NumberRange.new(0.9, 1.5), Brightness = 2 })
	local dirt = Fx.Emit(floor, "Smoke", { Rate = 0, Scale = 1.7, Color = Color3.new(0.36, 0.33, 0.36), Clear = { 0, 1, 0.2, 0.82, 1, 1 }, Speed = NumberRange.new(0.5, 2), Acceleration = v(0, 3.4, 0), TangentialAcceleration = 4, RadialAcceleration = -3, Lifetime = NumberRange.new(0.9, 1.6), Drag = 0.2 })

	local stones: { Stone } = {}
	for index = 1, STONES do
		local turn = random:NextNumber(0, math.pi * 2)
		local far = 1.2 + 5.6 * math.sqrt(random:NextNumber())
		local size = 0.07 + 0.36 * random:NextNumber() ^ 2
		local from = place * CFrame.new(math.sin(turn) * far, size * 0.12, math.cos(turn) * far) * CFrame.Angles(random:NextNumber(-0.3, 0.3), turn * 3, random:NextNumber(-0.3, 0.3))
		stones[index] = {
			Mesh = Shapes.Mesh(({ "shard1", "shard2", "rock1", "rock2", "shard1" })[index % 5 + 1], CFrame.new(0, -40, 0), folder, size, "Rock"),
			From = from, Turn = turn, Far = far, Late = WIDE_AT + 0.1 + 2.5 * (far / 6.8) ^ 1.2 * random:NextNumber(0.8, 1.15), Size = size,
			Tumble = v(random:NextNumber(-3, 3), random:NextNumber(-3, 3), random:NextNumber(-3, 3)),
		}
	end

	local flare = Fx.Emit(mount, "Glow", { Scale = 15, Color = Fx.Hues(WHITE, GOLD, ROSE), Lifetime = NumberRange.new(0.5), Brightness = 3 })
	local sparks = Fx.Emit(mount, "Spark", { Rate = 0, Color = Fx.Hues(WHITE, GOLD, ROSE), Speed = NumberRange.new(8, 26), SpreadAngle = Vector2.new(180, 180), Scale = 0.13, Lifetime = NumberRange.new(0.7, 2.2), Brightness = 3 })
	local chips = Fx.Emit(mount, "Chip", { Speed = NumberRange.new(5, 17), SpreadAngle = Vector2.new(180, 180), Scale = 0.15, Lifetime = NumberRange.new(1.2, 2.4) })
	local halo = Shapes.Mount(lean + centre, folder)
	local ring = Fx.Emit(halo, "Ring", { Scale = 26, Lifetime = NumberRange.new(0.8), Color = Fx.Hues(WHITE, GOLD, ROSE), Orientation = Enum.ParticleOrientation.VelocityPerpendicular, Speed = NumberRange.new(0.01), SpreadAngle = Vector2.zero, Brightness = 2.5 })
	local shock = Shapes.Part("Ball", Vector3.one, CFrame.new(centre.X, centre.Y, centre.Z), "Shock", folder, true)
	Stage.Tune(shock, { colour = v(1, 0.72, 0.45), thin = 7 })
	shock.Transparency = 1
	local scorch = Shapes.Part("Block", v(11, 0.012, 11), place * CFrame.new(0, 0.018, 0), "Scorch", folder, true)
	Stage.Tune(scorch, { radius = 5.5, reach = 0, colour = v(1, 0.36, 0.14), seed = 14 })

	local events = {
		{ PINCH, function()
			drawn.Rate = 160
			stage.Sound("charge", 0.6, 1.3)
		end },
		{ SEND, function()
			drawn.Rate = 0
			stage.Sound("breath", 0.8, 0.8)
		end },
		{ OPEN, function()
			fall.Rate = 90
			stage.Sound("void")
			stage.Trauma = 0.4
		end },
		{ WIDE_AT, function()
			fall.Rate, peel.Rate, dirt.Rate = 420, 200, 22
			stage.Trauma = 0.5
			stage.Sound("rumble")
		end },
		{ SHUT, function()
			fall.Rate, peel.Rate, dirt.Rate = 0, 0, 0
		end },
		{ BURST, function()
			flare:Emit(3)
			sparks:Emit(420)
			chips:Emit(120)
			ring:Emit(2)
			stage.Flash(WHITE, 1)
			stage.Trauma = 1
			stage.Sound("impact", 1.2, 0.8)
			stage.Sound("thunder", 0.7)
		end },
	}

	local function Step(now: number, seconds: number)
		local stone: Vector3 = mage:Stone()
		local finger = (mage:Joint("LeftIndex3") :: CFrame):PointToWorldSpace(v(0, -0.035, 0.012))
		local hand = finger + v(0, 0.022, 0)
		-- Out of the stone to between her fingers, then away.
		local at = hand
		if now < PINCH + 0.5 then
			at = stone:Lerp(hand, Stage.Step(PINCH - 0.1, PINCH + 0.5, now))
		elseif now > SEND then
			at = Stage.Bow(hand, stage.Frame:PointToWorldSpace(v(0.4, 2.9, 3)), centre, Stage.Step(SEND, OPEN, now))
		end
		bead.CFrame = CFrame.new(at.X, at.Y, at.Z)
		bead.Size = Vector3.one * (0.010 + 0.030 * Stage.Step(PINCH, PINCH + 0.9, now))
		bead.Transparency = if now > PINCH - 0.1 and now < OPEN then 0 else 1
		gleam.Brightness = 1.4 * Stage.Hump(PINCH, PINCH + 0.6, SEND + 0.4, OPEN, now)
		mage.Glow = 1 - 0.97 * Stage.Step(PINCH - 0.1, PINCH + 0.6, now) + Stage.Step(BURST, BURST + 1.6, now) * 0.97

		-- It opens like an eye, and shuts to a point.
		local open = Stage.Step(OPEN, WIDE_AT + 0.2, now)
		local shut = math.clamp((now - SHUT) / 0.42, 0, 1) ^ 2.4
		local wide = HOLE * open * (1 + 0.04 * math.sin(now * 5)) * (1 - shut)
		local seen = now >= OPEN and shut < 1
		lens.Enabled = seen
		lens.CFrame = lean + centre
		lens.HorizonRadius = math.max(wide, 0.01)
		lens.WarpRadius = math.max(wide * 14.5, 0.05)
		lens.Strength = Stage.Step(OPEN, WIDE_AT + 0.9, now) * (0.8 + 1.4 * shut)
		glow.Brightness = 6.5 * open * (1 - shut) + 36 * Stage.Fall(now - BURST, 0.28) + 3 * Stage.Fall(now - BURST, 1.5)

		-- The floor goes, the near stones first; each falls round as it goes in.
		for _, piece in stones do
			local t = now - piece.Late
			local size = piece.Size
			if now < WIDE_AT - 0.4 or t > 1.5 or now > BURST then
				Shapes.Move(piece.Mesh, CFrame.new(0, -40, 0))
			else
				local shake = v(random:NextNumber(-1, 1), random:NextNumber(0, 1), random:NextNumber(-1, 1)) * 0.02 * Stage.Step(piece.Late - 1, piece.Late, now)
				local rise = Stage.Step(WIDE_AT - 0.4, WIDE_AT, now)
				if t < 0 then
					Shapes.Move(piece.Mesh, (piece.From + shake) * CFrame.new(0, -0.3 * (1 - rise), 0), size)
				else
					local s = math.clamp(t / 1.5, 0, 1)
					local turn = piece.Turn + 4.4 * s ^ 2.2
					local far = piece.Far * (1 - s ^ 1.7)
					local high = piece.Size * 0.12 + (HIGH - piece.Size * 0.12) * (1 - (1 - s) ^ 1.6)
					local spin = piece.Tumble * t * 1.6
					local spot = place:PointToWorldSpace(v(math.sin(turn) * far, high, math.cos(turn) * far))
					-- It is drawn long before it is gone.
					local pulled = Stage.Step(0.72, 1, s)
					Shapes.Move(piece.Mesh, piece.From.Rotation * CFrame.Angles(spin.X, spin.Y, spin.Z) + spot, v(1 - 0.8 * pulled, 1 - 0.8 * pulled, 1 + 0.6 * pulled) * size * (1 - 0.5 * pulled))
				end
			end
		end

		local since = now - BURST
		shock.Transparency = if since > 0 and since < 0.8 then 0.02 else 1
		shock.Size = Vector3.one * (1 + 26 * (1 - math.exp(-math.max(since, 0) * 4)))
		Stage.Tune(shock, { fade = math.max(1 - since / 0.8, 0) ^ 1.6 })
		scorch.Transparency = if now > WIDE_AT then 0.02 else 1
		Stage.Tune(scorch, { reach = 0.7 * Stage.Step(WIDE_AT, SHUT, now) + 0.3 * Stage.Step(0, 0.2, since), heat = 0.5 * Stage.Step(WIDE_AT, SHUT, now) * (if since < 0 then 1 else 0) + 2 * Stage.Fall(since, 0.6) + 0.8 * Stage.Fall(since, 2.4) })
		dial:SetMaterialParameter("ring", if since > 0 then since * 15 else (if now > OPEN then 12 * (1 - ((now - OPEN) * 0.8) % 1) else -9))
		dial:SetMaterialParameter("power", 0.7)
		dial:SetMaterialParameter("heart", stage.Aim)

		-- It drinks the light of the night too. Before it gives it back there is none.
		local thirst = 0.62 * Stage.Step(PINCH, WIDE_AT, now) + 0.36 * Stage.Step(SHUT, SHUT + 0.4, now)
		stage.Light(1 - thirst * (1 - Stage.Step(BURST, BURST + 0.9, now)), Color3.new(1, 0.93, 0.92))
		if now > OPEN and now < SHUT then
			stage.Trauma = math.max(stage.Trauma, 0.30 * open + seconds)
		end
		local toward = stage.Frame:VectorToWorldSpace(v(0, 1.6, 11))
		stage.Wind = v(0.5, 0, 0.2) + toward * Stage.Hump(OPEN, WIDE_AT + 0.4, SHUT, SHUT + 0.3, now) + stage.Frame:VectorToWorldSpace(v(0, 3, -19)) * Stage.Hump(BURST, BURST + 0.12, BURST + 0.6, BURST + 1.5, now)
	end
	return Step, events
end

local LOW = { v(0.9, 1.9, 1.5), Color3.new(0.72, 0.78, 1), 1.5 }
local GLOW = { v(0.2, 1.5, 2.6), Color3.new(1, 0.66, 0.46), 3 }
local TAKE = Acting.With(Acting.Offer, { StaffAt = v(-0.24, 1.16, 0.32), StaffUp = v(0.16, 1, 0.02), LeftAt = v(-0.02, 1.62, 0.36), LeftFingers = v(-0.75, 0.55, 0.2), LeftPalm = v(-0.2, -0.3, -1), LeftElbow = v(0.9, -0.5, 0.1), LeftCurl = 0.45, LeftPoint = 0.6, LeftSpread = 0, Neck = v(2, 0, 0), Head = v(0, -4, 0), Lids = 0.2 })
local BRACE = Acting.With(Acting.Push, { Hips = v(0, -0.08, -0.08), Spine = v(-5, 0, 0), Chest = v(-3, -14, 0), LeftFoot = v(0.13, 0.085, 0.30), RightFoot = v(-0.14, 0.085, -0.26), Brow = -0.9 })

return {
	Name = "Hollow Star",
	Aimed = true,
	Long = LONG,
	Shots = {
		{ At = 0, Eye = { v(0.70, 1.72, 1.35), v(0.52, 1.70, 1.15) }, Look = { v(-0.05, 1.66, 0.12), v(-0.02, 1.66, 0.15) }, Lens = { 40, 36 }, Ease = "Linear", Sharp = 1.2, Key = LOW },
		{ At = SEND + 0.1, Eye = { v(-1.15, 1.75, -2.3), v(-1.0, 1.7, -2.0) }, Look = { v(0.1, 2.0, 5), v(0.1, 2.7, 8) }, Lens = { 50, 46 }, Ease = "Both", Key = LOW },
		{ At = WIDE_AT - 0.1, Eye = { v(6.2, 1.1, 5.4), v(4.2, 1.5, 6.6) }, Look = { v(0, 2.8, 0), v(0, 3.0, 0) }, Space = "Aim", Lens = { 60, 54 }, Roll = { -3, 5 }, Ease = "Linear" },
		{ At = 5.7, Eye = { v(-0.85, 1.45, 1.9), v(-0.70, 1.48, 1.7) }, Look = { v(0.02, 1.45, 0) }, Lens = { 42, 38 }, Roll = { 2, -3 }, Ease = "Linear", Sharp = 1.85, Key = GLOW },
		{ At = 6.6, Eye = { v(1.2, 3.1, 8.2), v(1.0, 3.3, 6.6) }, Look = { v(0, HIGH, 0) }, Space = "Aim", Lens = { 50, 42 }, Roll = { 4, -4 }, Ease = "In" },
		{ At = SHUT + 0.25, Eye = { v(-8.2, 1.5, 7.2), v(-9.0, 1.7, 8.0) }, Look = { v(0.3, 3.2, 0), v(0.3, 2.6, 0) }, Space = "Aim", Lens = { 62, 58 }, Ease = "Out" },
		{ At = 9.75, Eye = { v(1.6, 1.1, 2.3), v(1.35, 1.25, 2.0) }, Look = { v(0.02, 1.45, 0), v(0.02, 1.55, 0) }, Lens = { 42, 40 }, Ease = "Linear", Key = LOW },
	},
	Moves = {
		{ At = 0, Pose = Acting.With(TAKE, { LeftAt = v(0.10, 1.40, 0.34), LeftCurl = 0.15 }) },
		{ At = PINCH, Pose = Acting.With(TAKE, { LeftCurl = 0.25 }), Over = 0.7 },
		{ At = PINCH + 0.5, Pose = Acting.With(TAKE, { LeftAt = v(0.27, 1.50, 0.36), LeftFingers = v(-0.35, 0.9, 0.2) }) },
		{ At = SEND, Pose = Acting.With(TAKE, { LeftAt = v(0.29, 1.52, 0.34), LeftFingers = v(-0.3, 0.95, 0.1), Lids = 0.3 }) },
		{ At = SEND + 0.3, Pose = Acting.With(Acting.Push, { LeftFingers = v(-0.05, 0.5, 1), LeftPalm = v(0, 0.9, 0.4) }), Ease = "Out" },
		{ At = OPEN + 0.4, Pose = BRACE },
		{ At = SHUT - 0.45, Pose = Acting.With(BRACE, { LeftAt = v(0.13, 1.40, 0.52), Hips = v(0, -0.10, -0.10) }) },
		{ At = SHUT + 0.1, Pose = Acting.With(Acting.Grip, { Hips = v(0, -0.10, -0.08), LeftFoot = v(0.13, 0.085, 0.30), RightFoot = v(-0.14, 0.085, -0.26) }), Ease = "Out" },
		{ At = BURST, Pose = Acting.With(Acting.Grip, { Hips = v(0, -0.10, -0.08), LeftFoot = v(0.13, 0.085, 0.30), RightFoot = v(-0.14, 0.085, -0.26) }) },
		{ At = BURST + 0.2, Pose = Acting.With(Acting.Grip, { LeftAt = v(0.10, 1.62, 0.36), LeftCurl = 0.3, LeftPalm = v(0, 0, 1), Hips = v(0, -0.12, -0.12), Spine = v(-8, 0, 0), LeftFoot = v(0.13, 0.085, 0.30), RightFoot = v(-0.14, 0.085, -0.26), Lids = 0.8 }), Ease = "Out" },
		{ At = 9.6, Pose = Acting.With(Acting.Grip, { LeftAt = v(0.20, 1.30, 0.36), LeftCurl = 0.3, Hips = v(0, -0.06, -0.04) }) },
		{ At = 11, Pose = Acting.Rest },
	},
	Make = Make,
} :: Stage.Spell
