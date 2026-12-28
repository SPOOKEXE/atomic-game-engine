--!strict
-- The light of the day: low white cloud from edge to edge and no sun behind it, haze that swallows the far wood.

local Lighting = game:GetService("Lighting")
local Day = require(script.Parent.Day)
local Film = require(script.Parent.Film)

-- Light in the units the scene is drawn in, before the film: the cloud overhead is a little brighter than white.
local CLOUD_HIGH = Color3.fromRGB(226, 231, 236)
local CLOUD_LOW = Color3.fromRGB(205, 211, 215)
local HAZE = Day.Haze
-- How much brighter the cloud is straight overhead, where no view of the drive looks and the ground takes its light.
local OVERHEAD = 0.13
local FACE = 160

-- The world's direction through a place of one face of the sky, both from -1 to 1. The same faces `environment.comp`
-- reads: front is +Z, back -Z, left +X, right -X.
local FACES: { [string]: (x: number, y: number) -> (number, number, number) } = {
	Front = function(x, y)
		return x, -y, 1
	end,
	Back = function(x, y)
		return -x, -y, -1
	end,
	Left = function(x, y)
		return 1, -y, -x
	end,
	Right = function(x, y)
		return -1, -y, x
	end,
	Up = function(x, y)
		return x, 1, y
	end,
}

-- Soft lumps of cloud on a flat ceiling, so they shrink to the horizon as a real deck does.
local function Cloud(x: number, y: number, z: number): number
	local rise = math.max(y / math.sqrt(x * x + y * y + z * z), 0)
	local reach = 1 / (rise + 0.16)
	local length = math.sqrt(x * x + z * z + 1e-6)
	local flat = math.sqrt(1 - rise * rise) * reach
	local u, v = x / length * flat, z / length * flat
	local bend = math.noise(u * 0.7, v * 0.7, 9.1)
	local lumps = math.noise(u * 0.55 + bend, v * 0.9, 3.7)
		+ 0.5 * math.noise(u * 1.3 - bend, v * 2.1, 5.3)
		+ 0.24 * math.noise(u * 3.1, v * 4.3 + bend, 7.9)
	-- Near the horizon there is only haze.
	return lumps * math.clamp((rise - 0.03) * 5, 0, 1)
end

local function PaintFace(name: string, direction: (number, number) -> (number, number, number)): EditableImage
	local pixels = buffer.create(FACE * FACE * 4)
	local random = Random.new(11)
	for row = 0, FACE - 1 do
		for column = 0, FACE - 1 do
			local x, y, z = direction((column + 0.5) / FACE * 2 - 1, (row + 0.5) / FACE * 2 - 1)
			local rise = y / math.sqrt(x * x + y * y + z * z)
			local shade = CLOUD_LOW:Lerp(CLOUD_HIGH, math.clamp(rise * 1.5, 0, 1))
			-- Under the horizon the picture is the ground's light on what looks down.
			if rise < 0 then
				shade = HAZE:Lerp(Color3.fromRGB(70, 74, 68), math.clamp(-rise * 5, 0, 1))
			elseif rise < 0.12 then
				shade = HAZE:Lerp(shade, rise / 0.12)
			end
			local high = math.clamp((rise - 0.42) / 0.43, 0, 1)
			local light = (1 + 0.2 * Cloud(x, y, z)) * (1 + OVERHEAD * high * high * (3 - 2 * high))
			local grain = random:NextNumber() - 0.5
			local at = (row * FACE + column) * 4
			buffer.writeu8(pixels, at, math.clamp(math.round(shade.R * 255 * light + grain), 0, 255))
			buffer.writeu8(pixels, at + 1, math.clamp(math.round(shade.G * 255 * light + grain), 0, 255))
			buffer.writeu8(pixels, at + 2, math.clamp(math.round(shade.B * 255 * light + grain), 0, 255))
			buffer.writeu8(pixels, at + 3, 255)
		end
	end
	local image = Instance.new("EditableImage")
	image.Name = `RallySky{name}`
	image:Resize(FACE, FACE)
	assert(image:FromBuffer(pixels), "the sky's picture was refused")
	return image
end

-- Only the scene's own script may set the light: a client's script may write `RenderingProfile` and nothing else here.
-- So `Rally.luau` calls this first, and a later call from a client finds the day already made.
local function Look()
	if Lighting:FindFirstChild("RallySky") ~= nil then
		return
	end
	local clock = os.clock()
	Lighting.RenderingProfile = Day.Profile
	Lighting.ScreenSpaceReflections = Enum.ScreenSpaceReflectionsQuality.Full

	-- The cloud is the only light. A sun too weak for an edge to be seen would still cost a ray for each pixel.
	Lighting.ClockTime = 12.6
	Lighting.GeographicLatitude = 32
	Lighting.Brightness = 0
	-- Spray, rain and the raster frame take their light from these two, the traced ground from the sky itself. The
	-- first lights every side, the second what looks up: a wall of leaves gets nearly half of what the road gets.
	Lighting.Ambient = Color3.fromRGB(105, 108, 111)
	Lighting.OutdoorAmbient = Color3.fromRGB(139, 145, 150)

	local under = Instance.new("SkyboxCompute")
	under.Name = "RallySkyUnder"
	under.Shader = Enum.SkyboxComputeShader.Gradient
	under.ZenithColor = CLOUD_HIGH
	under.HorizonColor = HAZE
	under.GroundColor = Color3.fromRGB(70, 74, 68)
	under.SunSize = 0.0001
	under.Parent = Lighting

	local sky = Instance.new("SkyboxTextures")
	sky.Name = "RallySky"
	for name, direction in FACES do
		local image = PaintFace(name, direction)
		image.Parent = sky;
		(sky :: any)[name] = image.ContentId
	end
	sky.Parent = Lighting

	local haze = Instance.new("FogEffect")
	haze.Name = "RallyHaze"
	haze.Color = HAZE
	-- The wood by the road stands clear and dark, and the pale distance is as it would be with haze from close by.
	haze.Start = Day.HazeStart
	haze.HazeDistance = Day.HazeDistance
	haze.Parent = Lighting

	local film = Instance.new("ShaderScript")
	film.Name = "RallyFilm"
	film.Source = Film
	film.Parent = Lighting
	Lighting.PostProcessShader = film.Name
	print(string.format("[rally weather] look in %.0f ms", (os.clock() - clock) * 1000))
end

return Look
