--!strict
-- A night fair: four tumbling foxes on a stage, effect stalls in front of it and
-- a field of firefly emitters stretching away behind.
--
-- Features exercised:
--   * image flipbooks: the two fox sheets of `assets/image`, a backflip
--     played as OneShot and Loop and a jump as PingPong and Random, random start
--     phase, and `FlipbookFrames = 0` adopting the baked frame count
--   * an emitter parented to an `Attachment`, which is the attachment resolve
--     beams and trails share
--   * emitter shapes and styles (Sphere surface outward, Disc inward), additive
--     blending, drag, rotation and RotSpeed, Squash, size, colour and
--     transparency sequences
--   * a curved additive `Beam` and a `Trail` on a part the Heartbeat spins
--   * the firefly grid: `GRID x GRID` identical emitters on `Visible = false`
--     hosts, the count benchmark
--   * `ContentService:GetFlipbook`, checked once the client records both sheets
--
-- Run it:
--
--     client --script Particles.luau
--     client --script Particles.luau --stats     # F3 for the counters
--
-- ## The grid and its numbers
--
-- `ROADMAP.md` v0.10 asks for 100,000 emitters at five particles each. `GRID` is
-- the knob: 32 is 1,024 emitters and loads in a second on `dev`; 320 is
-- 102,400, the roadmap's number. Measured on `release`, 24 threads, Vulkan,
-- 1280x720, `--frames 60 --uncapped`:
--
-- | Emitters | Particles | FPS (avg) | Draw calls |
-- |---|---|---|---|
-- | 6,400 | ~32,000 | 285 | 4 |
-- | 102,400 | ~500,000 | 170 | 5 |
--
-- Five draw calls at a hundred thousand emitters is what the state grouping in
-- `Renderer::Impl::PrepareParticles` buys. `ParticleStatistics::EmittersRefused`
-- is the only counter that tells a starved scene from a fast one: at the old
-- 250,000-slot pool only 41,000 of the 102,400 ever got a block and the scene
-- read a false 287 FPS. On `dev` (`-O0`) building the 320 grid takes about two
-- minutes, so it is not the default there; judge frame rates on `release`.
--
-- Two bugs only a capture found: hosts authored `Transparency = 1` were
-- submitted into the sorted blended pass (4 FPS, 1,228,920 triangles of nothing;
-- `Visible = false` submits nothing), and the particle upload once filled the
-- transfer buffer without copying it to the vertex buffer.
--
-- ## The flipbook sheets
--
-- They ship with the program, so this scene needs no content store. The
-- `.flipbook` file beside each picture says what it holds: 8x8 cells at 24 fps,
-- of which the backflip fills 48 and the jump 59. The count and the speed live on
-- the texture, and an emitter that names neither adopts both.

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

local GRID = 32
local SPACING = 2
local GRID_CENTRE_Z = -52
local BACKFLIP = "demoassets/Particles/image/fox_backflip.atex"
local JUMP = "demoassets/Particles/image/fox_jump.atex"

-- --- sky and ground ----------------------------------------------------------

Lighting.ClockTime = 21.5
Lighting.GeographicLatitude = 30
Lighting.Brightness = 1.5
Lighting.Ambient = Color3.fromRGB(30, 34, 52)
Lighting.OutdoorAmbient = Color3.fromRGB(50, 60, 95)

local sky = Instance.new("SkyboxCompute")
sky.Name = "FairSky"
sky.Seed = 23
sky.ZenithColor = Color3.fromRGB(6, 8, 22)
sky.HorizonColor = Color3.fromRGB(30, 36, 80)
sky.GroundColor = Color3.fromRGB(10, 10, 18)
sky.Parent = Lighting

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "FairAtmosphere"
atmosphere.Density = 0.2
atmosphere.Haze = 0.6
atmosphere.Parent = Lighting

-- Clear of a baseplate's top face at y = 0: coplanar surfaces resolve stably to
-- whichever one the draw order favours. `scripts/demos/zfight-scan.sh` holds the
-- control for that.
local GROUND_LIFT = 0.01

local function Block(name: string, size: Vector3, at: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.CFrame = CFrame.new(at)
	part.Color = colour
	part.Parent = workspace
	return part
end

Block(
	"Baseplate",
	Vector3.new(GRID * SPACING + 60, 1, GRID * SPACING + 120),
	Vector3.new(0, -0.5 + GROUND_LIFT, GRID_CENTRE_Z + 40),
	Color3.fromRGB(26, 30, 40)
)

-- --- the fox stage -----------------------------------------------------------
--
-- One bay per flipbook playback mode, each across a quarter of the camera's
-- view. The backflip lands where it began, which suits playing it forwards; the
-- jump reads both ways and in single poses.
-- Foxes rise slowly from a strip so several read side by side. A particle is
-- placed by the middle of its picture, so they are made `FOX_LIFT` above the
-- strip and a new fox stands on it with all of its body in sight. Colours
-- elsewhere in the scene keep clear of the fox's orange and of the magenta a
-- missing texture draws, which `ParticleFlipbooksRender` counts.

local STAGE_Z = 0
local FOX_SIZE = 4.25
-- The feet lie up to 2.06 below the middle of a picture this size.
local FOX_LIFT = 2.35
Block("Stage", Vector3.new(76, 1, 10), Vector3.new(0, 0.5, STAGE_Z), Color3.fromRGB(46, 40, 58))

local function FoxBay(
	index: number,
	name: string,
	texture: string,
	mode: Enum.ParticleFlipbookMode,
	colour: Color3,
	randomStart: boolean,
	lifetime: number
): (ParticleEmitter, Part)
	local x = (index - 2.5) * 18
	local strip = Block(name, Vector3.new(8, 0.25, 0.8), Vector3.new(x, 1.125, STAGE_Z), colour)

	local emitter = Instance.new("ParticleEmitter")
	emitter.Name = name .. "Foxes"
	emitter.Texture = texture
	emitter.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid8x8
	emitter.FlipbookMode = mode
	emitter.FlipbookStartRandom = randomStart
	-- Zero adopts the baked frame count, so playback never walks empty cells.
	emitter.FlipbookFrames = 0
	emitter.Rate = 1.2
	emitter.Lifetime = NumberRange.new(lifetime, lifetime)
	emitter.Speed = NumberRange.new(0.35, 0.35)
	emitter.SpreadAngle = Vector2.new(0, 0)
	emitter.Acceleration = Vector3.new(0, 0.25, 0)
	emitter.Orientation = Enum.ParticleOrientation.FacingCamera
	emitter.Size = NumberSequence.new(FOX_SIZE)
	-- Opaque, so a blank flipbook cell is not mistaken for a faded particle.
	emitter.Transparency = NumberSequence.new(0)
	emitter.Color = ColorSequence.new(Color3.new(1, 1, 1))
	return emitter, strip
end

-- Makes the foxes of a bay anywhere along its strip, from an unseen part above it.
local function AlongStrip(emitter: ParticleEmitter, strip: Part)
	local host = Block("FoxLine", strip.Size, strip.Position + Vector3.new(0, FOX_LIFT, 0), strip.Color)
	host.Visible = false
	host.Parent = strip
	emitter.Parent = host
end

-- The OneShot fox hangs off an `Attachment` above its strip, and a broken
-- attachment resolve shows as foxes at the origin. One flip lasts the whole life,
-- so two seconds show its 48 frames at the 24 a second they were drawn at.
do
	local oneShot, strip = FoxBay(1, "OneShot", BACKFLIP, Enum.ParticleFlipbookMode.OneShot, Color3.fromRGB(70, 110, 200), false, 2)
	local stage = Instance.new("Attachment")
	stage.Name = "FoxStage"
	stage.CFrame = CFrame.new(0, FOX_LIFT, 0)
	stage.Parent = strip
	oneShot.Parent = stage
end
AlongStrip(FoxBay(2, "Loop", BACKFLIP, Enum.ParticleFlipbookMode.Loop, Color3.fromRGB(46, 158, 242), true, 4))
AlongStrip(FoxBay(3, "PingPong", JUMP, Enum.ParticleFlipbookMode.PingPong, Color3.fromRGB(87, 230, 102), true, 4))
AlongStrip(FoxBay(4, "Random", JUMP, Enum.ParticleFlipbookMode.Random, Color3.fromRGB(150, 110, 235), false, 4))

-- --- the effect stalls -------------------------------------------------------
--
-- Low pedestals in front of the stage, one effect each.

local STALL_Z = 12

local function Pedestal(name: string, x: number, colour: Color3): Part
	return Block(name, Vector3.new(2, 1, 2), Vector3.new(x, 0.5, STALL_Z), colour)
end

-- A mist fountain: small at the bottom, wide at the top, fading as it rises.
do
	local emitter = Instance.new("ParticleEmitter")
	emitter.Name = "Plume"
	emitter.Rate = 40
	emitter.Lifetime = NumberRange.new(2, 3)
	emitter.Speed = NumberRange.new(3, 5)
	emitter.SpreadAngle = Vector2.new(12, 12)
	emitter.Acceleration = Vector3.new(0, 1, 0)
	emitter.Size = NumberSequence.new({
		NumberSequenceKeypoint.new(0, 0.3),
		NumberSequenceKeypoint.new(1, 2.5),
	})
	emitter.Transparency = NumberSequence.new({
		NumberSequenceKeypoint.new(0, 0.2),
		NumberSequenceKeypoint.new(0.6, 0.5),
		NumberSequenceKeypoint.new(1, 1),
	})
	emitter.Color = ColorSequence.new({
		ColorSequenceKeypoint.new(0, Color3.new(0.75, 0.9, 1)),
		ColorSequenceKeypoint.new(1, Color3.new(0.25, 0.3, 0.45)),
	})
	emitter.Parent = Pedestal("PlumeStall", -27, Color3.fromRGB(60, 70, 90))
end

-- A firework shell: a sphere emitting outward from its surface. Additive, so
-- overlapping sparks add up rather than averaging.
do
	local emitter = Instance.new("ParticleEmitter")
	emitter.Name = "Shell"
	emitter.Rate = 80
	emitter.Lifetime = NumberRange.new(1, 1.6)
	emitter.Speed = NumberRange.new(6, 9)
	emitter.Shape = Enum.ParticleEmitterShape.Sphere
	emitter.ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface
	emitter.ShapeInOut = Enum.ParticleEmitterShapeInOut.Outward
	emitter.Additive = true
	emitter.Drag = 1.5
	emitter.Size = NumberSequence.new(0.6, 0.05)
	emitter.Color = ColorSequence.new({
		ColorSequenceKeypoint.new(0, Color3.new(1, 1, 1)),
		ColorSequenceKeypoint.new(0.4, Color3.new(0.4, 0.9, 1)),
		ColorSequenceKeypoint.new(1, Color3.new(0.1, 0.2, 0.6)),
	})
	emitter.Parent = Pedestal("ShellStall", -9, Color3.fromRGB(50, 60, 120))
end

-- Confetti: spinning, squashed flakes falling under gravity. Positive squash
-- stretches the quad's height, ramped so a flake flattens as it falls.
do
	local emitter = Instance.new("ParticleEmitter")
	emitter.Name = "Confetti"
	emitter.Rate = 60
	emitter.Lifetime = NumberRange.new(3, 4)
	emitter.Speed = NumberRange.new(4, 7)
	emitter.SpreadAngle = Vector2.new(50, 50)
	emitter.Acceleration = Vector3.new(0, -6, 0)
	emitter.Rotation = NumberRange.new(0, 360)
	emitter.RotSpeed = NumberRange.new(-240, 240)
	emitter.Size = NumberSequence.new(0.4)
	emitter.Squash = NumberSequence.new(0, 1.5)
	emitter.Color = ColorSequence.new({
		ColorSequenceKeypoint.new(0, Color3.new(0.3, 0.9, 1)),
		ColorSequenceKeypoint.new(0.5, Color3.new(0.6, 1, 0.3)),
		ColorSequenceKeypoint.new(1, Color3.new(1, 1, 1)),
	})
	emitter.Parent = Pedestal("ConfettiStall", 9, Color3.fromRGB(40, 110, 70))
end

-- A vortex well: a ground-plane ring emitting inward. Disc plus Inward is the
-- combination where a backwards sign is invisible in code and obvious on screen.
do
	local emitter = Instance.new("ParticleEmitter")
	emitter.Name = "Vortex"
	emitter.Rate = 100
	emitter.Lifetime = NumberRange.new(1.5, 1.5)
	emitter.Speed = NumberRange.new(3, 3)
	emitter.Shape = Enum.ParticleEmitterShape.Disc
	emitter.ShapeStyle = Enum.ParticleEmitterShapeStyle.Surface
	emitter.ShapeInOut = Enum.ParticleEmitterShapeInOut.Inward
	emitter.Acceleration = Vector3.new(0, 4, 0)
	emitter.Additive = true
	emitter.Size = NumberSequence.new(0.5, 0.05)
	emitter.Color = ColorSequence.new(Color3.new(0.4, 0.8, 1))
	emitter.Parent = Pedestal("VortexStall", 27, Color3.fromRGB(80, 60, 130))
end

-- --- the beam and the trail --------------------------------------------------
--
-- Both hang off `Attachment`s. The beam arcs over the stage between two lantern
-- posts; the trail follows a sparkler the Heartbeat spins.

local function Post(name: string, x: number): Attachment
	local post = Block(name, Vector3.new(0.8, 14, 0.8), Vector3.new(x, 7, STAGE_Z - 4), Color3.fromRGB(60, 60, 72))
	local tip = Instance.new("Attachment")
	tip.Name = "PostTip"
	-- Turned so the attachment's X axis points up, which is the axis the
	-- beam's curve sizes push along.
	tip.CFrame = CFrame.new(0, 7, 0) * CFrame.Angles(0, 0, math.pi / 2)
	tip.Parent = post
	return tip
end

do
	local left = Post("LeftPost", -30)
	local right = Post("RightPost", 30)

	local beam = Instance.new("Beam")
	beam.Name = "StageArc"
	beam.Attachment0 = left
	beam.Attachment1 = right
	beam.Width0 = 1.2
	beam.Width1 = 1.2
	-- Positive on the first end and negative on the second lifts both control
	-- points, so the beam arcs without an authored spline.
	beam.CurveSize0 = 10
	beam.CurveSize1 = -10
	beam.Additive = true
	beam.Color = ColorSequence.new({
		ColorSequenceKeypoint.new(0, Color3.new(0.2, 0.8, 1)),
		ColorSequenceKeypoint.new(0.5, Color3.new(1, 1, 1)),
		ColorSequenceKeypoint.new(1, Color3.new(0.6, 0.45, 1)),
	})
	beam.Parent = left.Parent
end

local SPARKLER_AT = Vector3.new(0, 2.5, STALL_Z)
local sparkler = Block("Sparkler", Vector3.new(0.6, 3, 0.6), SPARKLER_AT, Color3.fromRGB(90, 90, 110))
do
	local top = Instance.new("Attachment")
	top.CFrame = CFrame.new(0, 1.5, 0)
	top.Parent = sparkler

	local bottom = Instance.new("Attachment")
	bottom.CFrame = CFrame.new(0, 0.3, 0)
	bottom.Parent = sparkler

	local trail = Instance.new("Trail")
	trail.Name = "SparklerTrail"
	trail.Attachment0 = top
	trail.Attachment1 = bottom
	trail.Lifetime = 0.8
	trail.Additive = true
	trail.Color = ColorSequence.new(Color3.new(0.7, 0.95, 1))
	trail.Transparency = NumberSequence.new(0, 1)
	trail.Parent = sparkler
end

-- --- the firefly grid --------------------------------------------------------
--
-- Deliberately identical emitters, so the frame time measures the count and
-- nothing else. Five a second over one second is five alive each. Hosts are
-- anchored so the physics step is not what is measured, and `Visible = false`
-- rather than `Transparency = 1` so they are not submitted at all.

local half = GRID * SPACING * 0.5
local made = 0

for row = 0, GRID - 1 do
	for column = 0, GRID - 1 do
		local host = Instance.new("Part")
		host.Name = "Firefly"
		host.Anchored = true
		host.Size = Vector3.one
		host.Visible = false
		host.CFrame = CFrame.new(column * SPACING - half, 1, GRID_CENTRE_Z + row * SPACING - half)
		host.Parent = workspace

		local emitter = Instance.new("ParticleEmitter")
		emitter.Rate = 5
		emitter.Lifetime = NumberRange.new(1, 1)
		emitter.Speed = NumberRange.new(1, 2)
		emitter.SpreadAngle = Vector2.new(20, 20)
		emitter.Acceleration = Vector3.new(0, -1, 0)
		emitter.Size = NumberSequence.new(0.35, 0.05)
		emitter.Color = ColorSequence.new({
			ColorSequenceKeypoint.new(0, Color3.new(0.5, 1, 0.6)),
			ColorSequenceKeypoint.new(1, Color3.new(0.1, 0.3, 0.5)),
		})
		emitter.Parent = host
		made += 1
	end
end

print(string.format("particles: %d emitters in the firefly grid", made))

-- --- camera ------------------------------------------------------------------

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "FairCamera")
demoCamera:SetAttribute("FieldOfView", 62)
demoCamera:SetAttribute("FarPlaneZ", 1000)
demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 10, 36), Vector3.new(0, 4, -4)))

-- --- the fair ----------------------------------------------------------------
--
-- What stands round the stage, and a camera film. The attribute `Stage` set to false leaves the
-- effects alone.
local fair = script:FindFirstChild("FairGrounds")
if fair ~= nil and script:GetAttribute("Stage") ~= false then
	local build: (LuaSourceContainer) -> () = require(fair) :: any
	build(script)
end

-- --- motion and the flipbook check -------------------------------------------

-- A sheet leaves this table once its facts have been checked.
local unchecked = { [BACKFLIP] = 48, [JUMP] = 59 }

local elapsed = 0
RunService.Heartbeat:Connect(function(delta: number)
	elapsed += delta
	sparkler.CFrame = CFrame.new(SPARKLER_AT) * CFrame.fromOrientation(0, elapsed * 2.5, math.sin(elapsed * 3) * 0.8)

	-- The texture facts arrive once the client records a sheet. They prove the
	-- particle asked for the image and the baked metadata came through.
	for texture, frames in unchecked do
		local facts = ContentService:GetFlipbook(texture)
		if facts == nil then
			continue
		end
		assert(facts.Side == 8, `{texture} must be an 8x8 sheet`)
		assert(facts.Frames == frames, `{texture} must hold {frames} frames, not {facts.Frames}`)
		assert(math.abs(facts.FrameRate - 24) < 0.1, `{texture} must keep its 24 fps bake`)
		unchecked[texture] = nil
		print(`particles: loaded {texture}, {facts.Frames} frames at {facts.FrameRate} fps`)
	end
end)
