--!strict

-- A dark hall of neon frames, mirrors and glass: every light in it is a glowing part, and nearly every surface shows
-- another one. It is drawn with rays by the `RaytraceOptions` under `Lighting`.
--
--   R         rays on or off
--   T         next preset: quality, fast, whole paths
--   G         traced glass on or off
--   U         next upscaler: none, FSR2, Temporal, FSR1
--   drag      look round, by the DemoCamera
--
-- What to look for with rays on:
-- - the floor and the side mirrors show the hall, also what stands behind the camera
-- - the glass balls show the hall upside down, and the cubes bend the frames behind them
-- - the frames light the plinths, the walls and the white ball in their own colours
--
-- Run it:
--
--     client --script NeonMirrorHall.luau

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

local v = Vector3.new

-- The hall in metres: the camera looks along -Z from its open end.
local WIDTH, HEIGHT = 11, 6
local NEAR, FAR = 17, -16
local MIDDLE, DEPTH = (NEAR + FAR) / 2, NEAR - FAR

Lighting.Ambient = Color3.new(0, 0, 0)
Lighting.OutdoorAmbient = Color3.new(0, 0, 0)
Lighting.Brightness = 0

-- What each preset has other than the defaults, which are the best looking of the hybrid ones.
type Preset = { Name: string, Set: (RaytraceOptions) -> () }
local PRESETS: { Preset } = {
	{ Name = "quality", Set = function(_) end },
	{
		Name = "fast",
		Set = function(options)
			options.GlobalIllumination = Enum.RaytraceResolution.Quarter
			options.Reflections = Enum.RaytraceResolution.Half
			options.Refraction = Enum.RaytraceResolution.Half
			options.Bounces = 2
			options.BounceSteps = 384
		end,
	},
	{
		Name = "paths",
		Set = function(options)
			options.Mode = Enum.RaytraceMode.PathTraced
			options.GlobalIllumination = Enum.RaytraceResolution.Full
		end,
	},
}
-- Without one every pixel is traced. The others trace the options' `ResolutionScale` of each side.
local UPSCALERS =
	{ Enum.RaytraceUpscaler.None, Enum.RaytraceUpscaler.FSR2, Enum.RaytraceUpscaler.Temporal, Enum.RaytraceUpscaler.FSR1 }
local preset, upscaler, traced, clear = 1, 1, true, true
local rays: RaytraceOptions? = nil

-- A new set of options each time, so that a preset only says what it changes.
local function trace()
	local options = Instance.new("RaytraceOptions")
	PRESETS[preset].Set(options)
	if not clear then
		options.Refraction = Enum.RaytraceResolution.Off
	end
	options.Upscaler = UPSCALERS[upscaler]
	options.Enabled = traced
	if rays then
		rays:Destroy()
	end
	options.Parent = Lighting
	rays = options
end
trace()

local KEYS: { [string]: () -> () } = {
	R = function()
		traced = not traced
	end,
	T = function()
		preset = preset % #PRESETS + 1
	end,
	G = function()
		clear = not clear
	end,
	U = function()
		upscaler = upscaler % #UPSCALERS + 1
	end,
}
local control = Instance.new("RemoteEvent")
control.Name = "RaytraceControl"
control.Parent = ReplicatedStorage
control.OnServerEvent:Connect(function(_sender: Player?, key: any)
	local press = KEYS[key]
	if press == nil then
		return
	end
	press()
	trace()
	print(
		`rays {if traced then "on" else "off"}, preset {PRESETS[preset].Name}, traced glass {if clear then "on" else "off"}, `
			.. `upscaler {UPSCALERS[upscaler].Name}`
	)
end)

local bloom = Instance.new("BloomEffect")
bloom.Intensity = 0.12
bloom.Threshold = 1
bloom.Radius = 10
bloom.Parent = Lighting

local hall = Instance.new("Folder")
hall.Name = "NeonMirrorHall"
hall.Parent = workspace

-- One value over a whole map.
local maps: { [number]: string } = {}
local function flatMap(level: number): string
	local known = maps[level]
	if known then
		return known
	end
	local image = Instance.new("EditableImage")
	image.Name = `Flat{level}`
	image.Parent = ReplicatedStorage
	assert(image:Resize(4, 4), "a flat map's size was refused")
	local pixels = buffer.create(4 * 4 * 4)
	for offset = 0, 60, 4 do
		buffer.writeu32(pixels, offset, 0xFF000000 + level * 0x010101)
	end
	assert(image:FromBuffer(pixels), "a flat map's buffer was refused")
	maps[level] = image.ContentId
	return image.ContentId
end

local function finish(name: string, roughness: number, metalness: number): Material
	local material = Instance.new("Material")
	material.Name = name
	material.RoughnessMap = flatMap(roughness)
	material.MetalnessMap = flatMap(metalness)
	material.Parent = ReplicatedStorage
	return material
end

-- Glass `thickness` metres deep, which takes its part's colour over that length.
local function glass(name: string, thickness: number, index: number): Material
	local material = finish(name, 0, 0)
	material.TransmissionFactor = 1
	material.IndexOfRefraction = index
	material.Thickness = thickness
	return material
end

local MIRROR = finish("Mirror", 0, 255)
local LACQUER = finish("Lacquer", 70, 0)
local SATIN = finish("Satin", 150, 0)

local function part(name: string, size: Vector3, frame: CFrame, colour: Color3, material: Material?): Part
	local made = Instance.new("Part")
	made.Name = name
	made.Size = size
	made.CFrame = frame
	made.Color = colour
	made.Anchored = true
	made.MaterialInstance = material
	made.Parent = hall
	return made
end

local function neon(name: string, size: Vector3, frame: CFrame, colour: Color3, strength: number): Part
	local made = part(name, size, frame, Color3.new(0, 0, 0), SATIN)
	made.EmissiveTint = colour
	made.EmissiveStrength = strength
	made.CastShadow = false
	return made
end

local DARK = Color3.fromRGB(5, 6, 9)

-- The shell. The floor is a dark mirror, the ceiling and the walls are lacquer.
part("Floor", v(WIDTH, 0.4, DEPTH), CFrame.new(0, -0.2, MIDDLE), Color3.fromRGB(150, 160, 176), MIRROR)
part("Ceiling", v(WIDTH, 0.4, DEPTH), CFrame.new(0, HEIGHT + 0.2, MIDDLE), DARK, LACQUER)
part("BackWall", v(WIDTH, HEIGHT, 0.4), CFrame.new(0, HEIGHT / 2, FAR - 0.2), DARK, LACQUER)
part("FrontWall", v(WIDTH, HEIGHT, 0.4), CFrame.new(0, HEIGHT / 2, NEAR + 0.2), DARK, LACQUER)
for _, side in { -1, 1 } do
	local where = if side < 0 then "Left" else "Right"
	part(`{where}Wall`, v(0.4, HEIGHT, DEPTH), CFrame.new(side * (WIDTH / 2 + 0.2), HEIGHT / 2, MIDDLE), DARK, LACQUER)
	-- Mirrors in every other bay.
	for index, z in { 10.6, 0.9, -5.7 } do
		part(
			`{where}Mirror{index}`,
			v(0.1, 4.2, if z > 5 then 7 else 2.8),
			CFrame.new(side * (WIDTH / 2 - 0.05), 3.1, z),
			Color3.fromRGB(205, 214, 224),
			MIRROR
		)
	end
end

-- Neon frames down the hall: two posts and a beam, each a step along the rainbow.
local FRAMES, GLOW = 7, 1.5
for index = 1, FRAMES do
	local along = (index - 1) / (FRAMES - 1)
	local z = 14.2 - 4.1 * (index - 1)
	local x, top = WIDTH / 2 - 0.45, HEIGHT - 0.35
	local left = Color3.fromHSV(0.69 + 0.13 * along, 0.66, 1)
	local right = Color3.fromHSV(0.40 + 0.08 * along, 0.78, 1)
	local over = Color3.fromHSV(0.49 + 0.11 * along, 0.78, 1)
	neon(`FrameLeft{index}`, v(0.1, top, 0.1), CFrame.new(-x, top / 2, z), left, GLOW)
	neon(`FrameRight{index}`, v(0.1, top, 0.1), CFrame.new(x, top / 2, z), right, GLOW)
	neon(`FrameTop{index}`, v(2 * x, 0.1, 0.1), CFrame.new(0, top, z), over, GLOW)
end

-- The ring at the far end, from white at the top to coral at the foot.
local RING, RADIUS, PIECES = v(0, 2.7, FAR + 3.4), 2.1, 56
for index = 0, PIECES - 1 do
	local angle = 2 * math.pi * index / PIECES
	local low = 0.5 - 0.5 * math.sin(angle)
	local at = RING + v(math.cos(angle), math.sin(angle), 0) * RADIUS
	neon(
		`Ring{index + 1}`,
		v(0.08, 2 * math.pi * RADIUS / PIECES + 0.02, 0.08),
		CFrame.new(at) * CFrame.Angles(0, 0, angle),
		Color3.fromRGB(196, 255, 232):Lerp(Color3.fromRGB(255, 92, 66), low),
		1.4
	)
end

-- What stands on the floor.
local function plinth(name: string, at: Vector3, height: number, radius: number)
	local made = part(name, v(2 * radius, height, 2 * radius), CFrame.new(at.X, height / 2, at.Z), Color3.fromRGB(16, 17, 22), LACQUER)
	made.Shape = Enum.PartType.Cylinder
end

local function ball(name: string, at: Vector3, radius: number, colour: Color3, material: Material): Part
	local made = part(name, v(2, 2, 2) * radius, CFrame.new(at), colour, material)
	made.Shape = Enum.PartType.Ball
	return made
end

type Turning = { Part: Part, At: Vector3, Rate: number, Phase: number }
local turning: { Turning } = {}
local CUBE = 1.35
local CUBE_GLASS = glass("CubeGlass", CUBE, 1.45)
for index, stand in
	{
		{ X = -3.5, Z = 5.6, Colour = Color3.fromRGB(40, 104, 255) },
		{ X = -3.5, Z = 1.2, Colour = Color3.fromRGB(255, 36, 62) },
		{ X = -3.5, Z = -3.2, Colour = Color3.fromRGB(255, 190, 30) },
		{ X = 3.7, Z = 5.6, Colour = Color3.fromRGB(255, 160, 24) },
		{ X = 3.7, Z = 1.2, Colour = Color3.fromRGB(40, 230, 70) },
		{ X = 3.7, Z = -3.2, Colour = Color3.fromRGB(36, 120, 255) },
	}
do
	plinth(`Plinth{index}`, v(stand.X, 0, stand.Z), 1.1, 0.7)
	local at = v(stand.X, 2.35, stand.Z)
	local cube = part(`GlassCube{index}`, v(CUBE, CUBE, CUBE), CFrame.new(at), stand.Colour, CUBE_GLASS)
	table.insert(turning, { Part = cube, At = at, Rate = 0.35 + 0.05 * index, Phase = index * 1.3 })
end

-- The balls before the ring.
plinth("GreatPlinth", v(0, 0, -9.4), 0.5, 1.7)
ball("GreatBall", v(0.45, 1.9, -9.6), 1.4, Color3.fromRGB(240, 248, 255), glass("GreatGlass", 2.8, 1.5))
ball("WhiteBall", v(-0.95, 1.15, -8.6), 0.65, Color3.fromRGB(214, 226, 240), SATIN)
local SMALL = glass("SmallGlass", 1.2, 1.5)
for index, stand in
	{
		{ X = -2.9, Z = -8.6, Colour = Color3.fromRGB(255, 70, 190) },
		{ X = -3.2, Z = -11.4, Colour = Color3.fromRGB(235, 242, 250) },
		{ X = 2.6, Z = -8.4, Colour = Color3.fromRGB(70, 110, 255) },
		{ X = 3.9, Z = -9.8, Colour = Color3.fromRGB(255, 196, 150) },
	}
do
	plinth(`BallPlinth{index}`, v(stand.X, 0, stand.Z), 0.8, 0.6)
	ball(`GlassBall{index}`, v(stand.X, 1.4, stand.Z), 0.6, stand.Colour, SMALL)
end

local clock = 0
RunService.Heartbeat:Connect(function(step: number)
	clock += step
	for _, cube in turning do
		local angle = cube.Phase + clock * cube.Rate
		local bob = v(0, 0.12 * math.sin(clock * 0.8 + cube.Phase), 0)
		cube.Part.CFrame = CFrame.new(cube.At + bob) * CFrame.Angles(0.6 + 0.35 * angle, angle, 0.45)
	end
end)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "HallCamera")
demoCamera:SetAttribute(
	"CFrame",
	CFrame.lookAt(v(-1.1, 2.3, 13.4), v(0, 2.45, -10)) * CFrame.Angles(0, 0, math.rad(1.6))
)
demoCamera:SetAttribute("FieldOfView", 58)
demoCamera:SetAttribute("FarPlaneZ", 200)
