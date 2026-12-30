--!strict
-- 8: Aurora Veil. Stars begin to fall on the ruin. She takes the light out of the sky and draws it over herself as a veil;
-- the stars break on it, the last one as big as a house, and then she gives the light back.

local Show = (script.Parent :: any).Parent
local Acting = require(Show.Acting)
local Stage = require(script.Parent.Parent.Stage)
local Fx, Shapes = Stage.Fx, Stage.Shapes

local v = Vector3.new
local WHITE, GOLD, ORANGE, RED = Color3.new(1, 0.93, 0.78), Color3.new(1, 0.66, 0.26), Color3.new(1, 0.34, 0.08), Color3.new(0.5, 0.05, 0.01)
local MINT, VIOLET = Color3.new(0.30, 1, 0.76), Color3.new(0.55, 0.38, 1)
local STRIKE, CLOSED, GREAT, GONE = 1.9, 3.1, 8.0, 9.7
local LONG = 12.4
local WIDE = 4.3

type Rock = { Mesh: any, From: Vector3, To: Vector3, Way: Vector3, Hit: number, Long: number, Size: number, Mount: Part, Fire: ParticleEmitter, Spark: ParticleEmitter, Lamp: PointLight, Broken: boolean }

local function Make(stage: Stage.Stage)
	local folder, mage = stage.Folder, stage.Mage
	local random = Random.new(19)
	local dial = stage.Set.Dial :: Material
	dial:SetMaterialParameter("light", v(0.18, 1, 0.66))
	local middle = stage.Frame.Position

	local dome = Shapes.Mesh("dome", stage.Frame, folder, WIDE, "Shield", true)[1].Part
	Stage.Tune(dome, { rise = 0, power = 0.55 })
	local lamp = Fx.Light(Shapes.Mount(stage.Frame * CFrame.new(0, 3.2, 0), folder), MINT, 0, 13)
	local foot = Shapes.Mount(stage.Frame * CFrame.new(-0.2, 0.06, 0.36), folder)
	local chip = Fx.Emit(foot, "Spark", { Rate = 0, Color = Fx.Hues(WHITE, MINT), Speed = NumberRange.new(2, 6), SpreadAngle = Vector2.new(60, 60), Scale = 0.05, Brightness = 2.5 })
	local sigil = Stage.Sigil(folder, stage.Frame * CFrame.new(0, 0.05, 0), WIDE * 0.98, 2, v(0.10, 1, 0.55), 0.2, true)
	-- Light that comes down out of the aurora to her staff, and goes back up at the end.
	local high = Shapes.Mount(stage.Frame * CFrame.new(0, 9, 0), folder)
	high.Size = v(5, 6, 5)
	local down = Fx.Emit(high, "Mote", { Rate = 0, EmissionDirection = Enum.NormalId.Bottom, Color = Fx.Hues(VIOLET, MINT, WHITE), Scale = 0.09, Speed = NumberRange.new(4, 7), SpreadAngle = Vector2.new(4, 4), RadialAcceleration = -3, TangentialAcceleration = 3, Lifetime = NumberRange.new(0.9, 1.3), Drag = 0, Brightness = 2 })
	local shell = Shapes.Mount(stage.Frame * CFrame.new(0, 1.5, 0), folder)
	shell.Size = v(7, 3, 7)
	local back = Fx.Emit(shell, "Mote", { Rate = 0, Color = Fx.Hues(WHITE, MINT, VIOLET), Scale = 0.07, Speed = NumberRange.new(0.6, 2.2), SpreadAngle = Vector2.new(14, 14), Acceleration = v(0, 1.4, 0), TangentialAcceleration = 1.5, NoiseStrength = 0.8, Lifetime = NumberRange.new(1.8, 3.6), Brightness = 2.2, Flicker = 0.4 })

	local rocks: { Rock } = {}
	local events: { { any } } = {
		{ 0.4, function()
			stage.Sound("rumble", 0.5)
		end },
		{ STRIKE, function()
			chip:Emit(60)
			stage.Trauma = 0.4
			stage.Sound("knock")
			stage.Sound("shimmer")
		end },
		{ STRIKE + 0.15, function()
			down.Rate = 180
		end },
		{ CLOSED + 0.4, function()
			down.Rate = 26
		end },
		{ GREAT + 0.4, function()
			down.Rate = 0
		end },
		{ GONE, function()
			back:Emit(260)
			back.Rate = 200
			stage.Sound("shimmer", 1.2, 0.8)
		end },
		{ GONE + 1.1, function()
			back.Rate = 0
		end },
	}
	local last: { { Way: Vector3, At: number } } = { { Way = Vector3.yAxis, At = -90 }, { Way = Vector3.yAxis, At = -90 } }
	local blows = 0

	local function Fall(hit: number, size: number, turn: number, up: number, misses: number)
		-- `misses` metres past the dome's side it strikes the floor.
		local way = stage.Frame:VectorToWorldSpace(v(math.sin(turn) * math.cos(up), math.sin(up), math.cos(turn) * math.cos(up)))
		local to = middle + way * (WIDE + size * 0.4)
		if misses > 0 then
			to = middle + stage.Frame:VectorToWorldSpace(v(math.sin(turn), 0, math.cos(turn))) * (WIDE + misses)
		end
		local out = (way + stage.Frame:VectorToWorldSpace(v(0.35, 0.55, -0.15))).Unit
		local from = to + out * 46
		local long = if size > 1 then 2.3 else 1.25 -- seconds it falls
		local mount = Shapes.Mount(CFrame.new(0, -60, 0), folder)
		mount.Size = Vector3.one * size
		local rock: Rock = {
			Mesh = Shapes.Mesh(if size > 1 then "rock1" else "rock3", CFrame.new(0, -60, 0), folder, size * 0.5, "Rock"),
			From = from, To = to, Way = (to - middle).Unit, Hit = hit, Long = long, Size = size, Mount = mount, Broken = false,
			Fire = Fx.Emit(mount, "Fire", { Rate = 0, Color = Fx.Hues(GOLD, ORANGE, RED), Scale = 1.5 * size, Speed = NumberRange.new(0, 0.6), Lifetime = NumberRange.new(0.25, 0.6), Brightness = 0.7, Orientation = Enum.ParticleOrientation.FacingCamera, Rotation = NumberRange.new(0, 360) }),
			Spark = Fx.Emit(mount, "Spark", { Rate = 0, Color = Fx.Hues(WHITE, GOLD, RED), Scale = 0.10 * math.sqrt(size), Speed = NumberRange.new(1, 5), SpreadAngle = Vector2.new(180, 180), Lifetime = NumberRange.new(0.4, 1), Brightness = 3 }),
			Lamp = Fx.Light(mount, ORANGE, 0, 9 + 9 * size),
		}
		table.insert(rocks, rock)
		local trails = Fx.Streak(mount, 0.85 * size, 0.42, Fx.Hues(WHITE, GOLD, ORANGE, RED))
		local spot = Shapes.Mount(CFrame.lookAt(to, to + rock.Way) * CFrame.Angles(-math.pi / 2, 0, 0), folder)
		local burst = Fx.Emit(spot, "Spark", { Rate = 0, Color = Fx.Hues(WHITE, GOLD, RED), Speed = NumberRange.new(3, 13 + 6 * size), SpreadAngle = Vector2.new(75, 75), Scale = 0.10 * math.sqrt(size + 0.4), Lifetime = NumberRange.new(0.5, 1.7), Brightness = 3 })
		local chips = Fx.Emit(spot, "Chip", { Speed = NumberRange.new(2, 7 + 4 * size), SpreadAngle = Vector2.new(75, 75), Scale = 0.10 + 0.07 * size })
		local smoke = Fx.Emit(spot, "Smoke", { Rate = 0, Scale = 1.6 + 1.7 * size, Speed = NumberRange.new(0.6, 3), Color = Fx.Hues(Color3.new(0.6, 0.30, 0.14), Color3.new(0.16, 0.15, 0.18)), Clear = { 0, 0.5, 0.2, 0.55, 1, 1 }, Lifetime = NumberRange.new(0.9, 2.2) })
		local flare = Fx.Emit(spot, "Glow", { Scale = 2.6 + 3.2 * size, Color = Fx.Hues(WHITE, GOLD, RED), Brightness = 2 })
		table.insert(events, { math.max(hit - long, 0), function()
			for _, trail in trails do
				trail.Enabled = true
			end
			rock.Fire.Rate, rock.Spark.Rate = 90, 120
		end })
		table.insert(events, { hit, function()
			rock.Broken = true
			rock.Fire.Rate, rock.Spark.Rate = 0, 0
			for _, trail in trails do
				trail.Enabled = false
			end
			burst:Emit(math.floor(50 + 90 * size))
			chips:Emit(math.floor(9 + 18 * size))
			smoke:Emit(math.floor(4 + 6 * size))
			flare:Emit(2)
			stage.Trauma = math.max(stage.Trauma, math.min(0.35 + 0.3 * size, 1))
			stage.Sound(if size > 1 then "impact" else "blow", 0.5 + 0.35 * size, if size > 1 then 0.8 else random:NextNumber(0.85, 1.25))
			if misses <= 0 then
				blows += 1
				last[blows % 2 + 1] = { Way = rock.Way, At = hit }
			end
			if size > 1.5 then
				stage.Flash(WHITE, 0.8)
			end
		end })
	end
	-- Far ones first, that hit the floor outside; then the volley; then the great one.
	Fall(2.75, 0.45, 2.3, 0.9, 5.0)
	Fall(3.35, 0.40, -0.8, 0.9, 4.0)
	Fall(4.05, 0.50, 0.35, 0.95, 0)
	Fall(4.45, 0.36, -0.9, 0.7, 0)
	Fall(4.80, 0.55, 1.2, 1.1, 0)
	Fall(5.10, 0.36, 2.9, 0.8, 3.0)
	Fall(5.35, 0.60, -0.25, 0.75, 0)
	Fall(5.70, 0.42, -1.6, 1.0, 0)
	Fall(5.95, 0.50, 0.8, 0.6, 0)
	Fall(6.20, 0.66, 0.1, 1.2, 0)
	Fall(6.55, 0.42, 3.4, 0.9, 0)
	Fall(GREAT, 2.7, 0.12, 0.72, 0)

	local shock = Shapes.Part("Ball", Vector3.one, CFrame.new(0, -60, 0), "Shock", folder, true)
	Stage.Tune(shock, { colour = v(1, 0.7, 0.4), thin = 6 })

	local function Step(now: number, _: number)
		local up = Stage.Step(STRIKE + 0.25, CLOSED, now)
		local gone = Stage.Step(GONE, GONE + 1.7, now)
		dome.Transparency = if up > 0 and gone < 1 then 0.02 else 1
		local values: { [string]: number | Vector3 } = { rise = if gone > 0 then 1.05 - 1.1 * gone else 1.05 * up, power = 0.55 + 0.5 * Stage.Fall(now - GREAT, 0.7) + 0.35 * Stage.Fall(math.abs(now - CLOSED), 0.2) }
		for index, blow in last do
			values[`hit{index - 1}`] = stage.Frame:VectorToObjectSpace(blow.Way) * (1 + math.clamp(now - blow.At, 0, 60))
		end
		Stage.Tune(dome, values)
		local since = now - GREAT
		lamp.Brightness = 1.5 * up * (1 - gone) + 5 * Stage.Fall(since, 0.6)
		mage.Glow = 1 + 2.6 * Stage.Hump(STRIKE - 0.1, STRIKE, GONE, GONE + 1, now)
		Stage.Write(sigil, (now - STRIKE) / 1.1, 1 - Stage.Step(GONE, GONE + 1.4, now), 0.6 + 0.8 * Stage.Fall(since, 0.6))

		for _, rock in rocks do
			local t = (now - (rock.Hit - rock.Long)) / rock.Long
			if t < 0 or rock.Broken then
				Shapes.Move(rock.Mesh, CFrame.new(0, -60, 0))
				rock.Lamp.Brightness = 0
				if rock.Broken then
					rock.Lamp.Brightness = (6 + 8 * rock.Size) * Stage.Fall(now - rock.Hit, 0.16)
				end
			else
				local at = rock.From:Lerp(rock.To, math.min(t ^ 1.15, 1))
				local tumble = now * 5 + rock.Hit
				Shapes.Move(rock.Mesh, CFrame.new(at.X, at.Y, at.Z) * CFrame.Angles(tumble, tumble * 0.7, 0), rock.Size * 0.5)
				rock.Mount.CFrame = CFrame.lookAt(at, rock.To + rock.Way * -0.5)
				rock.Lamp.Brightness = 2 + 3.5 * rock.Size
			end
		end
		local great = rocks[#rocks]
		shock.Transparency = if since > 0 and since < 0.8 then 0.02 else 1
		shock.CFrame = CFrame.new(great.To.X, great.To.Y, great.To.Z)
		shock.Size = Vector3.one * (1 + 24 * (1 - math.exp(-math.max(since, 0) * 4)))
		Stage.Tune(shock, { fade = math.max(1 - since / 0.8, 0) ^ 1.6 })

		dial:SetMaterialParameter("ring", if since > 0 then since * 14 elseif now > STRIKE then (now - STRIKE) * 9 else -9)
		dial:SetMaterialParameter("wake", 4.4 * up * (1 - gone))
		dial:SetMaterialParameter("power", 0.8)
		stage.Light(1 - 0.3 * Stage.Hump(0.3, 1.5, GONE, GONE + 1, now), Color3.new(0.95, 1, 0.98))
		stage.Set.Aurora.Brightness = 1.5 * (1 - 0.85 * up * (1 - gone)) + 1.2 * Stage.Hump(GONE + 0.3, GONE + 1.5, LONG, LONG + 1, now)
		stage.Wind = v(0.7, 0, 0.3) + stage.Frame:VectorToWorldSpace(v(1.5 * math.sin(now * 2), 3.2, 0)) * Stage.Hump(STRIKE, CLOSED, GREAT, GREAT + 0.4, now) + stage.Frame:VectorToWorldSpace(v(0, 1.5, -13)) * Stage.Hump(GREAT, GREAT + 0.12, GREAT + 0.5, GREAT + 1.3, now)
	end
	return Step, events
end

local GREEN = { v(1.0, 2.2, 1.7), Color3.new(0.55, 1, 0.85), 1.4 }
local FIRE = { v(0.4, 2.4, 2.4), Color3.new(1, 0.62, 0.34), 1.6 }
local BOTH = Acting.With(Acting.Focus, { Lids = 0.1, Head = v(-8, 0, 0), Neck = v(-5, 0, 0), Brow = -0.7, Hips = v(0, -0.05, 0), LeftFoot = v(0.15, 0.085, 0.10), RightFoot = v(-0.14, 0.085, -0.12) })

return {
	Name = "Aurora Veil",
	Long = LONG,
	Shots = {
		{ At = 0, Eye = { v(0.9, 1.35, 1.8), v(0.75, 1.30, 1.6) }, Look = { v(0.02, 1.55, 0), v(0.02, 1.72, 0) }, Lens = { 42, 40 }, Ease = "Linear", Key = GREEN },
		{ At = 1.35, Eye = { v(-3.6, 0.7, 6.6), v(-4.6, 1.3, 8.6) }, Look = { v(0, 1.3, 0), v(0, 2.2, 0) }, Lens = { 46, 52 }, Ease = "Both", Key = GREEN },
		{ At = 3.6, Eye = { v(0.95, 0.75, -2.3), v(0.75, 0.7, -2.0) }, Look = { v(0, 2.6, 2.2), v(0, 3.0, 2.2) }, Lens = { 68 }, Ease = "Linear", Key = GREEN },
		{ At = 5.2, Eye = { v(8.6, 2.2, 7.4), v(9.6, 2.8, 6.0) }, Look = { v(0, 2.3, 0) }, Lens = { 54 }, Ease = "Linear", Key = GREEN },
		{ At = 6.35, Eye = { v(-0.62, 1.40, 1.25), v(-0.52, 1.36, 1.12) }, Look = { v(0, 1.66, 0.1), v(0, 1.68, 0.1) }, Lens = { 44, 40 }, Ease = "Linear", Sharp = 1.25, Key = FIRE },
		{ At = GREAT - 1.0, Eye = { v(-10.6, 0.9, 4.4), v(-10.0, 0.9, 4.0) }, Look = { v(0, 6.6, 2.4), v(0, 3.4, 0.9) }, Lens = { 74, 60 }, Long = 1.0, Ease = "Linear", Key = FIRE },
		{ At = GONE - 0.35, Eye = { v(1.3, 1.0, 3.4), v(0.9, 1.15, 2.9) }, Look = { v(0, 1.6, 0), v(0, 2.0, 0) }, Lens = { 50, 54 }, Ease = "Linear", Key = GREEN },
	},
	Moves = {
		{ At = 0, Pose = Acting.With(Acting.Rest, { Head = v(-10, 0, 0), Neck = v(-6, 0, 0), Lids = 0.1 }) },
		{ At = 1.2, Pose = Acting.With(Acting.Rest, { Head = v(-14, 0, 0), Neck = v(-8, 0, 0), Lids = 0.06, Brow = 0.4 }) },
		{ At = 1.7, Pose = Acting.With(BOTH, { StaffAt = v(-0.02, 1.42, 0.33), LeftAt = v(0.115, 1.56, 0.285) }) },
		{ At = STRIKE + 0.02, Pose = BOTH, Ease = "In" },
		{ At = GREAT - 0.4, Pose = BOTH },
		{ At = GREAT, Pose = Acting.With(BOTH, { Hips = v(0, -0.09, -0.02), Lids = 0.3 }) },
		{ At = GREAT + 0.12, Pose = Acting.With(BOTH, { Hips = v(0, -0.16, -0.06), Spine = v(6, 0, 0), Lids = 0.7, Head = v(4, 0, 0) }), Ease = "Out" },
		{ At = GONE - 0.3, Pose = BOTH },
		{ At = GONE + 0.9, Pose = Acting.Open },
		{ At = 11.4, Pose = Acting.Open },
		{ At = LONG, Pose = Acting.With(Acting.Rest, { Lids = 0.6 }) },
	},
	Make = Make,
} :: Stage.Spell
