--!strict
-- Everything outside the station: the planet from low orbit, the sun, the stars, and the light they
-- throw on what stands in the scene.
--
--     local Space = require(script.DerelictSpace)
--     Space.Build(workspace)
--     Space.Set("Day")                  -- on the frame of a cut
--     Space.Step(shotSeconds, view)     -- every heartbeat: the shot's clock and the camera's frame
--
-- The planet is a sky, drawn by one render pass over every pixel no wall is in front of, so it
-- looks the same from every set, however far apart they stand.
-- `Sky.luau` says why and holds the shader.
--
-- **What owns what.** This library sets the sun and the ambient light of `Lighting`, and adds one
-- `SkyboxCompute` and one `RenderPass` to it. Do not add a second sky or stars to the world.
-- Bloom is the film's: `Look.Bloom` says what each look was judged with.
--
-- **The light from below.** A planet is a lamp as wide as half the sky. Two things stand in for it:
-- the skybox, which is the planet's colour below and black above, so metal mirrors it; and an
-- ambient light on faces that look down. The engine has the second one only for faces that look
-- up, so it is that light less what looks up, which comes to the same.
local Lighting = game:GetService("Lighting")
local SOURCE = require(script.Sky)

export type LookName = "Day" | "Night" | "Sunrise"
export type Options = {
	-- Degrees the planet and the sun are turned about the world's up, seen from above. 0 has the
	-- storm, the bright limb or the sunrise ahead of a camera that looks along -Z.
	Turn: number?,
	-- Towards the sun, in the world, in place of the look's own.
	Sun: Vector3?,
	-- Kilometres the ground is held back along the station's way, so that what lies ahead, such as the
	-- storm by day, stands further off and nearer to the planet's edge. 0 has the storm 800 km ahead.
	Ahead: number?,
}
export type Look = {
	Index: number,
	-- Towards the sun, in the planet's own frame, whose y points away from the planet. Its edge is
	-- 19.8 degrees below level, so a sun there has a y of -0.339.
	Sun: Vector3,
	-- Which way in the world is straight down to the planet, before `Turn`.
	Down: Vector3,
	-- Sunlight on a face that looks straight at it.
	Direct: number,
	-- Planet light on faces that look down, and what reaches every face.
	Under: Color3,
	Every: Color3,
	-- What metal mirrors below the horizon.
	Mirror: Color3,
	Stars: number,
	Bloom: { Intensity: number, Threshold: number, Radius: number },
}

local LOOKS: { [LookName]: Look } = {
	Day = {
		Index = 0,
		Sun = Vector3.new(-0.5, 0.62, 0.6).Unit,
		Down = -Vector3.yAxis,
		Direct = 2.2,
		Under = Color3.new(0.055, 0.1, 0.18),
		Every = Color3.new(0.006, 0.008, 0.012),
		Mirror = Color3.new(0.08, 0.16, 0.3),
		Stars = 0,
		Bloom = { Intensity = 0.12, Threshold = 1, Radius = 5 },
	},
	Night = {
		Index = 1,
		Sun = Vector3.new(-0.45, -0.4274, -0.785).Unit,
		-- The planet's true edge lies 20 degrees below level, out of sight of most cameras inside a
		-- station. It leans 15 degrees towards what is ahead, so that the towns fill the lower half.
		Down = Vector3.new(0, -0.966, -0.259).Unit,
		Direct = 0,
		Under = Color3.new(0.008, 0.02, 0.034),
		Every = Color3.new(0.004, 0.006, 0.01),
		Mirror = Color3.new(0.006, 0.022, 0.04),
		Stars = 1,
		Bloom = { Intensity = 0.3, Threshold = 0.8, Radius = 6 },
	},
	Sunrise = {
		Index = 2,
		Sun = Vector3.new(-0.518, -0.327, -0.79).Unit,
		-- The planet leans 22 degrees towards the sun, so that a sun on its edge stands level with
		-- the station: the engine has no light from below the world's horizon. It also slants the
		-- edge across the picture of a camera that has the sun to one side.
		Down = Vector3.new(-0.205, -0.927, -0.313).Unit,
		Direct = 1.4,
		Under = Color3.new(0.012, 0.024, 0.036),
		Every = Color3.new(0.006, 0.007, 0.009),
		Mirror = Color3.new(0.008, 0.022, 0.036),
		Stars = 0.8,
		Bloom = { Intensity = 0.35, Threshold = 0.9, Radius = 8 },
	},
}

local Space = { Looks = LOOKS }

local pass: RenderPass? = nil
local sky: SkyboxCompute? = nil
-- The planet's frame in the world.
local planet = CFrame.identity
-- Kilometres a second the ground passes under a station this high.
local SPEED = 7.7
-- `Options.Ahead` of the look that is on.
local ahead = 0

-- The shortest arc between two directions, as a rotation.
local function Between(from: Vector3, to: Vector3): CFrame
	local axis = from:Cross(to)
	if axis.Magnitude < 1e-5 then
		return if from:Dot(to) > 0 then CFrame.identity else CFrame.Angles(math.pi, 0, 0)
	end
	return CFrame.fromAxisAngle(axis.Unit, math.acos(math.clamp(from:Dot(to), -1, 1)))
end

local function Quaternion(frame: CFrame): (number, number, number, number)
	local axis, angle = frame:ToAxisAngle()
	local s = math.sin(angle / 2)
	return axis.X * s, axis.Y * s, axis.Z * s, math.cos(angle / 2)
end

-- Makes the sky once. `parent` holds the shader; the rest hangs under Lighting.
function Space.Build(parent: Instance)
	if pass ~= nil then
		return
	end
	local shader = Instance.new("ShaderScript")
	shader.Name = "DerelictSky"
	shader.Source = SOURCE
	shader.Parent = parent

	local backdrop = Instance.new("SkyboxCompute")
	backdrop.Name = "DerelictBackdrop"
	backdrop.Shader = Enum.SkyboxComputeShader.Gradient
	backdrop.ZenithColor = Color3.new()
	backdrop.HorizonColor = Color3.new()
	backdrop.SunSize = 0.001
	backdrop.Parent = Lighting
	sky = backdrop

	local drawn = Instance.new("RenderPass")
	drawn.Name = "DerelictSkyPass"
	drawn.Shader = shader.Name
	-- The engine's own sky is laid after the Lighting stage and would hide a planet drawn there.
	drawn.Stage = Enum.PassStage.Transparent
	drawn.Order = -100
	drawn.Parent = Lighting
	pass = drawn

	Space.Set("Day")
end

-- Changes the look whole. Call it on the frame of a cut; the same call always gives the same sky.
function Space.Set(name: LookName, options: Options?)
	local look = LOOKS[name]
	local drawn, backdrop = pass, sky
	assert(look ~= nil, `DerelictSpace has no look called {name}`)
	assert(drawn ~= nil and backdrop ~= nil, "Space.Build comes before Space.Set")
	local asked: Options = options or {}
	local turned = CFrame.Angles(0, math.rad(asked.Turn or 0), 0)
	planet = turned * Between(-Vector3.yAxis, look.Down)
	local sun = if asked.Sun ~= nil then asked.Sun.Unit else planet:VectorToWorldSpace(look.Sun)

	-- The engine finds the sun from an hour and a latitude, and dims it by its height.
	if look.Direct > 0 then
		Lighting.ClockTime = 12 + math.deg(math.asin(math.clamp(sun.X, -1, 1))) / 15
		Lighting.GeographicLatitude = math.deg(math.atan2(sun.Z, math.max(sun.Y, 1e-3)))
		Lighting.Brightness = look.Direct / math.max(sun.Y, 0.02)
	else
		-- The engine draws its sun's disc at any brightness, and metal would mirror it. Straight below
		-- the station is where the fewest faces look. `Sky.luau` takes the disc out of the sky there.
		Lighting.ClockTime = 0
		Lighting.GeographicLatitude = 0
		Lighting.Brightness = 0
	end
	local under, every = look.Under, look.Every
	Lighting.Ambient = Color3.new(under.R + every.R, under.G + every.G, under.B + every.B)
	Lighting.OutdoorAmbient = Color3.new(-under.R, -under.G, -under.B)
	backdrop.GroundColor = look.Mirror

	drawn:SetMaterialParameter("sun", planet:VectorToObjectSpace(sun))
	drawn:SetMaterialParameter("look", look.Index)
	drawn:SetMaterialParameter("below", Vector3.new(look.Mirror.R, look.Mirror.G, look.Mirror.B))
	drawn:SetMaterialParameter("up", planet:VectorToObjectSpace(Vector3.yAxis))
	drawn:SetMaterialParameter("stars", look.Stars)
	ahead = asked.Ahead or 0
	Space.Step(0)
end

-- Moves the ground by the shot's clock, so a frame drawn again is the same frame, and tells the
-- shader how the camera stands. `view` must be the frame the camera is given in the same heartbeat,
-- or the horizon swims against the set. Without it the scene's own `CurrentCamera` is read, which
-- does not see a camera that a client script made.
function Space.Step(seconds: number, view: CFrame?)
	local drawn = pass
	if drawn == nil then
		return
	end
	drawn:SetMaterialParameter("drift", seconds * SPEED - ahead)
	local camera = workspace.CurrentCamera :: Camera?
	local frame = view or (if camera ~= nil then camera.CFrame else nil)
	if frame ~= nil then
		local x, y, z, w = Quaternion(planet:Inverse() * frame.Rotation)
		drawn:SetMaterialParameter("turn", Rect.new(x, y, z, w))
	end
end

return Space
