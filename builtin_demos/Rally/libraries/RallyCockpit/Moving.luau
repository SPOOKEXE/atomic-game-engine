--!strict
-- The cabin's machinery that moves: steering wheel, both levers, the wiper outside the glass.

local Builder = require(script.Parent.Builder)
local Shaders = require(script.Parent.Shaders)
local Slots = require(script.Parent.Slots)
local SteeringWheel = require(script.Parent.SteeringWheel)
local Shape = require(script.Parent.Parent.RallyBody.Shape)

local K = Shaders.Materials
local Moving = {}

local function V(x: number, y: number, z: number): Vector3
	return Vector3.new(x, y, z)
end

-- The weather lane's glass says how the arm stands, so the arm and the wiped fan agree. Without it the arm sweeps by
-- itself over the same places.
local glass: any = nil
-- Metres from the shaft to the blade's two ends.
local inner, outer = 0.17, 0.73
do
	local folder = script.Parent.Parent:FindFirstChild("RallyWeather")
	local module = folder and folder:FindFirstChild("Glass")
	if module ~= nil then
		glass = (require :: any)(module)
		inner, outer = glass.BladeInner, glass.BladeOuter
	end
end

local FOOT = V(0, Shape.ScreenFoot.y, Shape.ScreenFoot.z)
local HEAD = V(0, Shape.ScreenHead.y, Shape.ScreenHead.z)
local function ArmFrame(seconds: number): CFrame
	if glass ~= nil then
		return glass.Arm(seconds)
	end
	local up = (HEAD - FOOT).Unit
	local plane = CFrame.fromMatrix(V(0, 0.92, -0.875), Vector3.xAxis, up, Vector3.xAxis:Cross(up))
	return plane * CFrame.Angles(0, 0, 0.43 + 2.28 * (0.5 - 0.5 * math.cos(seconds * 2 * math.pi / 1.3)))
end

-- How far up the handbrake lever its grip's middle is.
local GRIP = 0.420

-- Metres from the shaft to the arm's hinge, and how far that stands aside of the blade's line (as in
-- RallyWeather/GlassWater): seen from the seat the arm runs beside the blade with light between
-- them until the hook takes it, as on a real car, and does not melt into one stick with it.
local HINGE, BESIDE = 0.105, 0.044

local function Wiper(builder: Builder.Builder)
	builder.Joint = Slots.Wiper
	builder.Material = K.Wiper
	local z = -0.024
	local middle, long = (inner + outer) / 2, outer - inner
	-- A cast head over the shaft with its nut, as thick as a thumb, that tapers to the hinge.
	builder:Turn(CFrame.new(0, 0, z - 0.012) * CFrame.Angles(math.rad(90), 0, 0), { Vector2.new(0.019, 0), Vector2.new(0.019, 0.016), Vector2.new(0.013, 0.023), Vector2.new(0.0085, 0.024), Vector2.new(0.0085, 0.030), Vector2.new(0.0001, 0.031) }, 18)
	builder:Tube({ V(0.004, 0, z - 0.008), V(0.045, -BESIDE * 0.55, z - 0.013), V(HINGE, -BESIDE, z - 0.016) }, 0.0088, 12, {
		Flat = 1.35,
		Side = Vector3.yAxis,
		Caps = true,
		Radius = function(share)
			return 1.25 - 0.35 * share
		end,
	})
	-- The hinge: two cheeks on a pin, and the spring that presses the arm on the glass between them.
	for _, side in { -1, 1 } do
		builder:Box(CFrame.new(HINGE + 0.004, -BESIDE + side * 0.0085, z - 0.016), V(0.034, 0.0028, 0.017), 0.001, 1)
	end
	builder:Tube({ V(HINGE + 0.010, -BESIDE - 0.013, z - 0.016), V(HINGE + 0.010, -BESIDE + 0.013, z - 0.016) }, 0.0036, 10, { Caps = true })
	builder:Tube({ V(HINGE + 0.012, -BESIDE, z - 0.013), V(HINGE + 0.075, -BESIDE * 0.84, z - 0.014) }, 0.0042, 10, {
		Caps = true,
		Bumps = function(share)
			return 0.0009 * math.sin(share * 95)
		end,
	})
	-- The pressed arm beyond it, wide and flat, narrow at the hook that bends over to the blade's middle.
	builder:Tube({
		V(HINGE + 0.006, -BESIDE, z - 0.020), V(HINGE + 0.090, -BESIDE * 0.80, z - 0.021), V(middle - 0.095, -BESIDE * 0.42, z - 0.018), V(middle - 0.035, -BESIDE * 0.18, z - 0.016), V(middle - 0.010, -BESIDE * 0.05, z - 0.014), V(middle, 0, z - 0.012),
	}, 0.0050, 10, {
		Flat = 1.5,
		Side = Vector3.yAxis,
		Caps = true,
		Radius = function(share)
			return 1.25 - 0.55 * share
		end,
	})
	builder:Box(CFrame.new(middle, 0, z - 0.007), V(0.046, 0.0125, 0.013), 0.002, 1)
	-- The blade: a bridge from its middle, two short yokes under the bridge's ends, and claws that hold the rubber.
	local function Bow(from: number, to: number, foot: number, rise: number, thick: number)
		local path: Builder.Path = {}
		for step = 0, 10 do
			local share = step / 10
			table.insert(path, V(from + (to - from) * share, 0, z + foot - rise * math.sin(share * math.pi) ^ 0.7))
		end
		builder:Tube(path, thick, 8, { Flat = 1.6, Side = Vector3.yAxis, Caps = true })
	end
	Bow(inner + long * 0.20, inner + long * 0.80, -0.001, 0.010, 0.0032)
	Bow(inner + long * 0.03, inner + long * 0.37, 0.006, 0.007, 0.0026)
	Bow(inner + long * 0.63, inner + long * 0.97, 0.006, 0.007, 0.0026)
	for _, share in { 0.03, 0.37, 0.63, 0.97 } do
		builder:Box(CFrame.new(inner + long * share, 0, z + 0.009), V(0.012, 0.0085, 0.010), 0.0015, 1)
	end
	-- The steel strip the claws hold, and the rubber: a back as wide as the strip and a thin lip on the glass.
	builder:Box(CFrame.new(middle, 0, z + 0.009), V(long - 0.004, 0.0062, 0.0040), 0.0008, 1)
	builder.Material = K.Rubber
	builder:Box(CFrame.new(middle, 0, z + 0.013), V(long, 0.0050, 0.0040), 0.0008, 1)
	builder:Box(CFrame.new(middle, 0, z + 0.0175), V(long, 0.0018, 0.0060), 0.0004, 1)
end

local function Levers(builder: Builder.Builder)
	-- Handbrake: a tall drilled lever on a master cylinder.
	builder.Joint = Slots.Brake
	builder.Place = CFrame.new(Slots.BrakeFoot)
	builder.Material = K.Plate
	builder.Wear = 0.6
	builder:Box(CFrame.new(0, GRIP - 0.2475, 0), V(0.010, 0.385, 0.030), 0.003, 1)
	builder.Wear = 0
	builder.Material = K.Rubber
	builder:Tube({ V(0, GRIP - 0.073, 0), V(0, GRIP - 0.065, 0), V(0, GRIP + 0.055, 0), V(0, GRIP + 0.067, 0) }, 0.0158, 16, {
		Caps = true,
		Bumps = function(share)
			return 0.0012 * math.sin(share * 60)
		end,
	})
	builder.Material = K.Knob
	builder:Turn(CFrame.new(0, GRIP + 0.067, 0), { Vector2.new(0.0165, 0), Vector2.new(0.0170, 0.003), Vector2.new(0.0150, 0.008), Vector2.new(0.0001, 0.009) }, 20)

	builder.Joint = Slots.Shift
	builder.Place = CFrame.new(Slots.ShiftFoot)
	builder.Material = K.Metal
	builder:Tube({ V(0, 0, 0), V(0, 0.10, 0.004), V(0, 0.20, 0.002) }, 0.0068, 12)
	builder.Material = K.Knob
	builder:Turn(CFrame.new(0, 0.175, 0.002), {
		Vector2.new(0.012, 0), Vector2.new(0.0155, 0.004), Vector2.new(0.0165, 0.030), Vector2.new(0.0165, 0.030), Vector2.new(0.0150, 0.032), Vector2.new(0.0150, 0.035), Vector2.new(0.0165, 0.037), Vector2.new(0.0165, 0.037),
		Vector2.new(0.0165, 0.048), Vector2.new(0.0150, 0.050), Vector2.new(0.0150, 0.053), Vector2.new(0.0168, 0.055), Vector2.new(0.0172, 0.084),
	}, 24)
	builder.Material = K.Metal
	builder:Turn(CFrame.new(0, 0.259, 0.002), { Vector2.new(0.0172, 0), Vector2.new(0.0176, 0.003), Vector2.new(0.0160, 0.0075), Vector2.new(0.0080, 0.0095), Vector2.new(0.0001, 0.0100) }, 24)
	builder.Place = CFrame.identity
	builder.Joint = Slots.Root
end

-- What both levers stand on, bolted to the tunnel.
function Moving.Stand(builder: Builder.Builder)
	builder.Material = K.Plate
	builder.Wear = 0.4
	builder:Box(CFrame.new(-0.005, 0.395, -0.18), V(0.18, 0.035, 0.32), 0.006, 1)
	builder.Wear = 0
	builder.Material = K.Rubber
	builder:Turn(CFrame.new(Slots.ShiftFoot + V(0, 0.01, 0)), { Vector2.new(0.040, 0), Vector2.new(0.036, 0.010), Vector2.new(0.030, 0.018), Vector2.new(0.027, 0.032), Vector2.new(0.018, 0.042), Vector2.new(0.012, 0.062), Vector2.new(0.0070, 0.066) }, 20)
end

function Moving.Build(builder: Builder.Builder)
	SteeringWheel.Build(builder)
	Wiper(builder)
	Levers(builder)
end

function Moving.Rest(rest: { [number]: CFrame })
	rest[Slots.Wheel] = Slots.WheelFrame
	rest[Slots.Wiper] = CFrame.identity
	rest[Slots.Brake] = CFrame.new(Slots.BrakeFoot)
	rest[Slots.Shift] = CFrame.new(Slots.ShiftFoot)
end

-- Places the machinery and returns where a hand holds the handbrake. `seconds` is the drive's clock in the drawn frame and
-- `since` how long ago the gear changed there. `rattle`, 0 at rest to about 1, is how much the road and the engine shake what
-- stands on a long foot: column and levers hum against the dash, a pixel or less.
function Moving.Pose(seconds: number, since: number, turn: number, brake: number, rattle: number, frames: { [number]: CFrame }): CFrame
	frames[Slots.Root] = CFrame.identity
	local hum = seconds * 23
	local x, y, z = math.noise(hum, 2.5) * rattle, math.noise(hum, 12.5) * rattle, math.noise(hum * 0.8, 22.5) * rattle
	frames[Slots.Wheel] = Slots.WheelFrame * CFrame.new(x * 0.0009, y * 0.0013, 0) * CFrame.Angles(y * 0.0020, x * 0.0020, turn + z * 0.0030)
	frames[Slots.Wiper] = ArmFrame(seconds)
	local lever = CFrame.new(Slots.BrakeFoot) * CFrame.Angles(math.rad(-6 + 15 * brake) + z * 0.0040, 0, x * 0.0040)
	frames[Slots.Brake] = lever
	-- The box shifts itself, so its lever is thrown with every change of gear.
	local thrown = if since < 0.35 then math.sin(math.clamp(since / 0.35, 0, 1) * math.pi) ^ 2 else 0
	frames[Slots.Shift] = CFrame.new(Slots.ShiftFoot) * CFrame.Angles(math.rad(thrown * 7) + y * 0.0060, 0, z * 0.0060)
	return lever * CFrame.new(0, GRIP, 0)
end

return Moving
