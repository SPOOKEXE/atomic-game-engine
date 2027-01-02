--!strict
-- 1: Comet Lance. A star falls into the stone of her staff, three rings of writing forge it into a lance, and she throws
-- it. It crosses the floor in a third of a second and leaves a crater.

local Show = (script.Parent :: any).Parent
local Acting = require(Show.Acting)
local Stage = require(script.Parent.Parent.Stage)
local Fx, Shapes = Stage.Fx, Stage.Shapes

local v = Vector3.new
local ICE, DEEP, HOT = Color3.new(0.34, 0.66, 1), Color3.new(0.05, 0.22, 1), Color3.new(1, 0.55, 0.22)
local CALL, CAUGHT, THROW, HIT = 1.0, 2.35, 5.55, 5.90
local LONG = 10.2

local function Make(stage: Stage.Stage)
	local folder, mage = stage.Folder, stage.Mage
	-- The star that falls to her.
	local head = Shapes.Part("Ball", Vector3.one * 0.12, CFrame.identity, "Force", folder, true)
	local headLook = head.MaterialInstance :: Material
	headLook:SetMaterialParameter("colour", v(0.06, 0.30, 1))
	headLook:SetMaterialParameter("core", v(0.75, 0.92, 1))
	headLook:SetMaterialParameter("flow", 3)
	headLook:SetMaterialParameter("solid", 0.9)
	local glow = Fx.Light(head, ICE, 0, 14, true)
	local tail = Fx.Emit(head, "Mote", { Rate = 0, Color = Fx.Hues(Color3.new(0.8, 0.95, 1), ICE, DEEP), Scale = 0.16, Lifetime = NumberRange.new(0.5, 1.3), Speed = NumberRange.new(0.1, 0.9), Brightness = 2 })
	local dust = Fx.Emit(head, "Star", { Rate = 0, Color = ICE, Scale = 0.20, Lifetime = NumberRange.new(0.4, 1.1), Brightness = 2 })
	local gleam = Fx.Emit(head, "Star", { Rate = 0, Color = Color3.new(0.6, 0.85, 1), Scale = 1.5, Size = { 0, 1, 1, 0 }, Lifetime = NumberRange.new(0.12), Speed = NumberRange.new(0), LockedToPart = true, Brightness = 1.4 })
	local slim = Fx.Streak(head, 0.16, 0.5, Fx.Hues(Color3.new(0.85, 0.97, 1), ICE, DEEP))
	local broad = Fx.Streak(head, 0.62, 0.8, Fx.Hues(Color3.new(0.85, 0.97, 1), ICE, DEEP))
	local function Trailing(trails: { Trail }, on: boolean)
		for _, trail in trails do
			trail.Enabled = on
		end
	end

	-- The forge: three rings before her, and the lance that grows through them.
	local muzzle = stage.Frame:PointToWorldSpace(v(0, 1.75, 1.5))
	local way = CFrame.lookAt(muzzle, stage.Aim + v(0, 0.2, 0))
	local rings: { { Part: BasePart, Look: Material, Off: number, Wide: number, Born: number } } = {}
	for index, ring in { { 0, 1.25, 2.7, 0 }, { 0.75, 0.85, 3.2, 1 }, { 1.35, 0.55, 3.6, 3 } } do
		local part = Shapes.Part("Block", v(ring[2] * 2, ring[2] * 2, 0.006), way * CFrame.new(0, 0, -ring[1]), "Glyph", folder, true)
		local look = part.MaterialInstance :: Material
		look:SetMaterialParameter("radius", ring[2])
		look:SetMaterialParameter("kind", ring[4])
		look:SetMaterialParameter("colour", v(0.08, 0.34, 1))
		look:SetMaterialParameter("draw", 0)
		look:SetMaterialParameter("spin", 0.5 + index * 0.35)
		rings[index] = { Part = part, Look = look, Off = ring[1], Wide = ring[2], Born = ring[3] }
	end
	local gather = Shapes.Mount(way, folder)
	local swirl = Fx.Emit(gather, "Spark", { Rate = 0, Color = Fx.Hues(ICE, Color3.new(1, 1, 1)), Shape = Enum.ParticleEmitterShape.Sphere, ShapeInOut = Enum.ParticleEmitterShapeInOut.Inward, ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface, Acceleration = Vector3.zero, Lifetime = NumberRange.new(0.35, 0.6), Speed = NumberRange.new(3, 5), SpreadAngle = Vector2.zero, Scale = 0.07, Drag = 0, Brightness = 2 })
	gather.Size = v(3.4, 3.4, 3.4)

	-- What it does to the floor.
	local place = stage.AimFrame
	local scorch = Shapes.Part("Block", v(9, 0.012, 9), place * CFrame.new(0, 0.018, 0), "Scorch", folder, true)
	local burnt = scorch.MaterialInstance :: Material
	burnt:SetMaterialParameter("radius", 4.5)
	burnt:SetMaterialParameter("reach", 0)
	burnt:SetMaterialParameter("colour", v(0.12, 0.42, 1))
	local shock = Shapes.Part("Ball", Vector3.one, place, "Shock", folder, true)
	local pressure = shock.MaterialInstance :: Material
	shock.Transparency = 1
	local ground = Shapes.Mount(place * CFrame.new(0, 0.25, 0), folder)
	local boom = Fx.Light(ground, ICE, 0, 30, true)
	local chips = Fx.Emit(ground, "Chip", { Speed = NumberRange.new(5, 15), Scale = 0.16 })
	local grit = Fx.Emit(ground, "Chip", { Speed = NumberRange.new(4, 18), Scale = 0.05, SpreadAngle = Vector2.new(75, 75) })
	local smoke = Fx.Emit(ground, "Smoke", { Rate = 0, Scale = 4.2, Speed = NumberRange.new(2, 8), SpreadAngle = Vector2.new(88, 88), Drag = 2.6, Color = Color3.new(0.30, 0.36, 0.48), Lifetime = NumberRange.new(2, 4.5) })
	local flare = Fx.Emit(ground, "Glow", { Scale = 13, Color = Fx.Hues(Color3.new(0.9, 0.97, 1), ICE, DEEP), Lifetime = NumberRange.new(0.45), Brightness = 3 })
	local sparks = Fx.Emit(ground, "Spark", { Rate = 0, Color = Fx.Hues(Color3.new(1, 1, 1), ICE, DEEP), Speed = NumberRange.new(6, 24), SpreadAngle = Vector2.new(80, 80), Scale = 0.13, Lifetime = NumberRange.new(0.5, 1.9), Brightness = 3 })
	local wave = Fx.Emit(ground, "Ring", { Scale = 15, Lifetime = NumberRange.new(0.55), Color = ICE, Orientation = Enum.ParticleOrientation.VelocityPerpendicular, Speed = NumberRange.new(0.01), EmissionDirection = Enum.NormalId.Top, SpreadAngle = Vector2.zero, Brightness = 2 })
	local embers = Fx.Emit(ground, "Mote", { Rate = 0, Color = Fx.Hues(Color3.new(0.8, 0.95, 1), ICE), Scale = 0.035, Lifetime = NumberRange.new(2, 4), Speed = NumberRange.new(0.4, 1.6), EmissionDirection = Enum.NormalId.Top, SpreadAngle = Vector2.new(50, 50), Brightness = 2 })
	ground.Size = v(3, 0.2, 3)
	-- Slabs of the floor that it throws up and leaves leaning.
	local slabs: { { Mesh: any, At: CFrame, Late: number } } = {}
	local random = Random.new(12)
	for index = 1, 15 do
		local turn = index / 15 * math.pi * 2 + random:NextNumber(-0.15, 0.15)
		local far = random:NextNumber(1.5, 2.5)
		local at = place * CFrame.Angles(0, turn, 0) * CFrame.new(0, -0.05, far) * CFrame.Angles(-random:NextNumber(0.3, 1.0), random:NextNumber(-0.6, 0.6), random:NextNumber(-0.3, 0.3))
		slabs[index] = { Mesh = Shapes.Mesh(if index % 2 == 0 then "shard1" else "shard2", place * CFrame.new(0, -5, 0), folder, random:NextNumber(0.28, 0.62), "Rock"), At = at, Late = random:NextNumber(0, 0.10) }
	end

	local fall0 = stage.Frame:PointToWorldSpace(v(-13, 24, -34))
	local bend = stage.Frame:PointToWorldSpace(v(6, 11, -9))
	local events = {
		{ CALL, function()
			Trailing(slim, true)
			tail.Rate, dust.Rate, gleam.Rate = 190, 60, 22
			stage.Sound("shimmer")
		end },
		{ CAUGHT, function()
			dust:Emit(70)
			stage.Flash(ICE, 0.35)
			stage.Trauma = 0.35
			stage.Sound("chime")
			Trailing(slim, false)
			tail.Rate = 30
		end },
		{ 2.75, function()
			swirl.Rate = 260
			stage.Sound("charge")
		end },
		{ THROW - 0.25, function()
			swirl.Rate = 0
		end },
		{ THROW, function()
			Trailing(broad, true)
			tail.Rate, dust.Rate = 900, 300
			dust:Emit(60)
			stage.Trauma = 0.75
			stage.Flash(ICE, 0.3)
			stage.Sound("launch")
		end },
		{ HIT, function()
			Trailing(broad, false)
			tail.Rate, dust.Rate, gleam.Rate = 0, 0, 0
			chips:Emit(90)
			grit:Emit(220)
			smoke:Emit(44)
			flare:Emit(2)
			sparks:Emit(260)
			wave:Emit(1)
			embers.Rate = 34
			smoke.Rate = 5
			stage.Flash(Color3.new(0.8, 0.92, 1), 0.95)
			stage.Trauma = 1
			stage.Sound("impact")
		end },
		{ 8.6, function()
			embers.Rate = 8
		end },
	}

	local function Step(now: number, _: number)
		-- Down to the stone in a bow, held in it, then out along the forge.
		local at: Vector3, size: number, power: number
		if now < CAUGHT then
			local t = math.clamp((now - CALL) / (CAUGHT - CALL), 0, 1) ^ 1.4
			at = fall0:Lerp(bend, t):Lerp(bend:Lerp(mage:Stone(), t), t)
			size, power = 0.34, if now < CALL then 0 else 2.5
		elseif now < THROW then
			local out = Stage.Step(2.9, 3.6, now)
			local up = way.LookVector
			local stone: Vector3 = mage:Stone()
			at = stone:Lerp(muzzle + up * 0.65, out)
			local wake = Stage.Step(3.2, THROW - 0.2, now)
			size = 0.20 + 0.34 * wake + 0.03 * math.sin(now * 31) * wake
			power = 1.6 + 1.6 * wake
		else
			at = (muzzle + way.LookVector * 0.65):Lerp(stage.Aim, math.clamp((now - THROW) / (HIT - THROW), 0, 1))
			size, power = 0.5, if now < HIT then 4 else 0
		end
		-- The lance is long along the way it goes.
		local lance = Stage.Step(4.2, THROW - 0.15, now)
		head.CFrame = way.Rotation + at
		head.Size = v(size * (1 - 0.35 * lance), size * (1 - 0.35 * lance), size * (1 + 4.5 * lance))
		head.Transparency = if power > 0 then 0.02 else 1
		headLook:SetMaterialParameter("size", size)
		headLook:SetMaterialParameter("power", power * 0.7)
		glow.Brightness = power * 2.6
		mage.Glow = 1 + 3.2 * Stage.Hump(CAUGHT - 0.05, CAUGHT + 0.1, THROW, THROW + 0.8, now)

		local gone = Stage.Step(THROW + 0.05, THROW + 0.5, now)
		for _, ring in rings do
			ring.Look:SetMaterialParameter("draw", math.clamp((now - ring.Born) / 0.85, 0, 1))
			ring.Look:SetMaterialParameter("fade", 1 - gone)
			ring.Look:SetMaterialParameter("power", 0.75 + 0.6 * Stage.Step(4.4, THROW, now) + 3 * Stage.Fall(now - THROW, 0.12))
			local squeeze = 1 + 0.35 * Stage.Fall(now - THROW, 0.2) + gone * 0.7
			ring.Part.Size = v(ring.Wide * 2 * squeeze, ring.Wide * 2 * squeeze, 0.006)
			ring.Look:SetMaterialParameter("radius", ring.Wide * squeeze)
			ring.Part.Transparency = if gone >= 1 or now < ring.Born then 1 else 0.02
		end

		local since = now - HIT
		boom.Brightness = 26 * Stage.Fall(since, 0.22) + 5 * Stage.Fall(since, 1.6)
		burnt:SetMaterialParameter("reach", if since < 0 then 0 else 0.35 + 0.65 * (1 - math.exp(-since * 9)))
		burnt:SetMaterialParameter("heat", 2.2 * Stage.Fall(since, 0.5) + 0.9 * Stage.Fall(since, 2.6))
		scorch.Transparency = if since < 0 then 1 else 0.02
		shock.Transparency = if since > 0 and since < 0.7 then 0.02 else 1
		shock.Size = Vector3.one * (1 + 17 * (1 - math.exp(-math.max(since, 0) * 4.5)))
		pressure:SetMaterialParameter("fade", math.max(1 - since / 0.7, 0) ^ 1.6)
		for _, slab in slabs do
			local rise = math.clamp((since - slab.Late) / 0.13, 0, 1)
			local sink = 0.10 * Stage.Step(0.13, 0.34, since)
			Shapes.Move(slab.Mesh, slab.At * CFrame.new(0, -1.5 * (1 - rise) ^ 2 - sink, 0))
		end
		-- The night draws in while it is forged.
		stage.Light(1 - 0.45 * Stage.Hump(2.6, 4.2, THROW, THROW + 0.3, now))
		stage.Wind = v(0.8, 0, 0.3) + stage.Frame:VectorToWorldSpace(v(0, 1.4, -7)) * Stage.Hump(3.2, 5.0, THROW + 0.3, THROW + 1.4, now)
	end
	return Step, events
end

local COOL = { v(0.9, 1.9, 1.5), Color3.new(0.62, 0.78, 1), 1.9 }

return {
	Name = "Comet Lance",
	Aimed = true,
	Long = LONG,
	Shots = {
		{ At = 0, Eye = { v(-1.6, 0.55, 2.7), v(-1.35, 0.6, 2.35) }, Look = { v(0.2, 1.75, 0), v(0.2, 2.1, 0) }, Lens = { 46, 44 }, Ease = "Linear" },
		{ At = CAUGHT - 0.25, Eye = { v(0.62, 1.62, 1.15), v(0.5, 1.66, 1.0) }, Look = { v(-0.08, 1.72, 0.05), v(-0.06, 1.68, 0.05) }, Lens = { 38 }, Ease = "Linear", Sharp = 1.15, Key = COOL },
		{ At = 3.15, Eye = { v(-4.4, 1.5, 2.6), v(-3.7, 1.35, 3.2) }, Look = { v(0, 1.45, 1.2), v(0, 1.5, 1.3) }, Lens = { 42, 40 }, Ease = "Both", Key = COOL },
		{ At = 4.75, Eye = { v(0.75, 1.95, -1.5), v(0.62, 1.95, -1.25) }, Look = { v(0, 1.55, 3), v(0, 1.45, 3) }, Lens = { 50, 44 }, Ease = "In", Key = COOL },
		{ At = THROW + 0.12, Eye = { v(5.2, 1.0, 4.6), v(5.6, 1.1, 5.0) }, Look = { v(0, 1.0, -2.6), v(0, 0.9, 0) }, Lens = { 58, 62 }, Space = "Aim", Ease = "Snap" :: any, Long = 0.4 },
		{ At = 7.35, Eye = { v(3.4, 0.75, 7.4), v(2.7, 0.62, 7.0) }, Look = { v(-0.1, 0.95, -2), v(-0.1, 1.15, -4) }, Lens = { 25, 21 }, Space = "Aim", Ease = "Both" },
	},
	Moves = {
		{ At = 0, Pose = Acting.Rest },
		{ At = CALL, Pose = Acting.Raise, Over = 0.8 },
		{ At = 2.3, Pose = Acting.Raise },
		{ At = 2.45, Pose = Acting.With(Acting.Raise, { StaffAt = v(-0.24, 1.60, 0.12), Hips = v(0, -0.05, 0) }), Ease = "Out" },
		{ At = 3.5, Pose = Acting.Draw, Over = 0.8 },
		{ At = THROW - 0.12, Pose = Acting.With(Acting.Draw, { StaffAt = v(-0.34, 1.20, -0.09), Hips = v(0, -0.10, -0.11) }) },
		{ At = THROW + 0.08, Pose = Acting.Thrust, Ease = "Out" },
		{ At = 7.2, Pose = Acting.Thrust },
		{ At = 9.0, Pose = Acting.Rest, Over = 1.5 },
	},
	Make = Make,
} :: Stage.Spell
