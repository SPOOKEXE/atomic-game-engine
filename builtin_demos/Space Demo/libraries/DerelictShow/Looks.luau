--!strict
-- The light and the lens of each shot, by name, put on in one go on the frame of a cut.
--
-- Everything a look changes is a value the next frame reads. Nothing is made, taken away
-- or compiled at a cut, so none can flash or come late: the effects stand under `Lighting`
-- from the start, and the grade is one shader whose parameters change. All shots are drawn
-- with one raster profile. The shade near things and the picture in the visor, which it does
-- not give, are painted: by `Contact.luau` and by the suit's own shader.
local Lighting = game:GetService("Lighting")
local Contact = require(script.Parent.Contact)
local Types = require(script.Parent.Types)

export type Look = {
	-- A near shot, which the attribute `Traced` draws with a traced profile to compare.
	Inside: boolean?,
	-- What is outside, and how far it is turned about the world's up in degrees.
	Space: string,
	Turn: number?,
	-- Kilometres the ground is held back by, so that the storm stands further off.
	Ahead: number?,
	-- Towards the sun in the world, for a set whose windows want it elsewhere.
	SunFrom: Vector3?,
	-- The sun and the ambient light, for a set where those of space are wrong. The outdoor
	-- one comes on top for what looks up, and is none where only `Ambient` is given.
	Sun: number?,
	-- The engine takes a `Color3` as light and not as a picture's colour, so half is 0.21, not 128.
	Ambient: Color3?,
	OutdoorAmbient: Color3?,
	-- The camera's near and far plane, in metres.
	Near: number,
	Far: number,
	-- Degrees the hand that holds the camera shakes by.
	Hand: number,

	-- Stops over the engine's own exposure.
	Exposure: number,
	-- 1 leaves these as they are.
	Contrast: number,
	Saturation: number,
	-- What dark and bright parts are multiplied by.
	Shadows: Vector3,
	Highlights: Vector3,
	-- 0 to 1: how dark the corners get, and how much film grain lies over the picture.
	Vignette: number,
	Grain: number,

	Bloom: { Intensity: number, Radius: number, Threshold: number },
	-- `Range` is the depth that is sharp to either side, as a share of the distance. Every
	-- `Radius` is in pixels of a picture 1080 high, and grows and shrinks with the picture.
	Lens: { Radius: number, Range: number }?,
	Rays: { Intensity: number, Radius: number, Threshold: number }?,
	Fog: { Color: Color3, Start: number, HazeDistance: number }?,
	-- Shade where things touch, for near shots.
	Contact: Contact.Look?,
}

-- One of the engine's frames, `docs/engine/RENDERING_PRESETS.md`. The cheaper traced one costs
-- more than ten times as much in the cockpit and looks no better there.
local RASTER = Enum.RenderingProfile.RasterUpscaled

-- Over the camera's shoulder in the shots of the whole station.
local STATION_SUN = Vector3.new(-0.42, 0.62, 0.66)
-- What the planet sends back onto the sides the sun does not reach, by day. Space alone leaves
-- them black, and too much of it makes the dark side one flat blue. The second is what faces that
-- look up go without, as the planet lies below.
local FILL, FILL_ABOVE = Color3.new(0.075, 0.1, 0.145), Color3.new(-0.0275, -0.04, -0.06)
-- The same in the cabin of the tug, whose walls keep half of it out: the desk is for its own lamps
-- and the radar to light, and the sun for what it reaches.
local CABIN, CABIN_ABOVE = Color3.new(0.036, 0.048, 0.07), Color3.new(-0.013, -0.019, -0.029)

local LOOKS: { [string]: Look } = {
	-- Hard sun, no air: deep blacks and a cool lift from the planet.
	OrbitDay = {
		Space = "Day", Turn = 20, SunFrom = STATION_SUN, Near = 0.2, Far = 14000, Hand = 0.05,
		Ambient = FILL, OutdoorAmbient = FILL_ABOVE,
		Exposure = -0.18, Contrast = 0.98, Saturation = 1.04,
		Shadows = Vector3.new(0.94, 1, 1.1), Highlights = Vector3.new(1.03, 1, 0.96),
		Vignette = 0.25, Grain = 0.25,
		Bloom = { Intensity = 0.14, Radius = 6, Threshold = 1.1 },
	},
	CockpitDay = {
		Inside = true, Space = "Day", Turn = 20, SunFrom = STATION_SUN, Near = 0.05, Far = 14000, Hand = 0.16,
		Ambient = CABIN, OutdoorAmbient = CABIN_ABOVE,
		Exposure = -0.2, Contrast = 1.1, Saturation = 1,
		Shadows = Vector3.new(0.95, 1, 1.06), Highlights = Vector3.new(1.04, 1, 0.95),
		Vignette = 0.35, Grain = 0.3,
		Bloom = { Intensity = 0.2, Radius = 6, Threshold = 1 },
	},
	CockpitTunnel = {
		Inside = true, Space = "Day", Turn = 20, SunFrom = STATION_SUN, Near = 0.05, Far = 14000, Hand = 0.2,
		Ambient = CABIN, OutdoorAmbient = CABIN_ABOVE,
		Exposure = -0.2, Contrast = 1.1, Saturation = 1,
		Shadows = Vector3.new(0.96, 1, 1.04), Highlights = Vector3.new(1.08, 1, 0.88),
		Vignette = 0.4, Grain = 0.32,
		Bloom = { Intensity = 0.28, Radius = 7, Threshold = 0.9 },
	},
	-- Sun through one window into dusty air, everything else pale and tired.
	PassageSun = {
		Inside = true, Space = "Day", Turn = 0, Near = 0.05, Far = 14000, Hand = 0.22,
		-- The windows are on the right, +X, and the beam falls on the floor and the lockers.
		SunFrom = Vector3.new(0.915, 0.29, 0.232),
		Ambient = Color3.fromRGB(26, 27, 26),
		Exposure = 0.66, Contrast = 1.08, Saturation = 0.92,
		Shadows = Vector3.new(0.97, 1.01, 1), Highlights = Vector3.new(1.05, 1.01, 0.92),
		Vignette = 0.4, Grain = 0.4,
		Bloom = { Intensity = 0.3, Radius = 8, Threshold = 0.9 },
		Lens = { Radius = 3, Range = 1.2 },
		Rays = { Intensity = 0.35, Radius = 160, Threshold = 1 },
		Fog = { Color = Color3.new(0.19, 0.177, 0.139), Start = 1, HazeDistance = 320 },
		Contact = { Radius = 0.18, Strength = 0.85 },
	},
	Machinery = {
		Inside = true, Space = "Night", Near = 0.05, Far = 400, Hand = 0.18,
		Ambient = Color3.fromRGB(14, 17, 24),
		Exposure = -0.1, Contrast = 1.08, Saturation = 1,
		Shadows = Vector3.new(0.9, 0.98, 1.14), Highlights = Vector3.new(1.06, 1, 0.92),
		Vignette = 0.35, Grain = 0.34,
		Bloom = { Intensity = 0.26, Radius = 7, Threshold = 0.95 },
		Lens = { Radius = 3, Range = 1.2 },
		Fog = { Color = Color3.fromRGB(30, 38, 54), Start = 3, HazeDistance = 70 },
		Contact = { Radius = 0.22, Strength = 0.9 },
	},
	-- Blue cold and one warm door.
	Cryo = {
		Inside = true, Space = "Night", Near = 0.05, Far = 200, Hand = 0.2,
		Ambient = Color3.fromRGB(8, 12, 19),
		Exposure = 1.05, Contrast = 1.08, Saturation = 0.84,
		Shadows = Vector3.new(0.92, 0.99, 1.1), Highlights = Vector3.new(1.05, 1, 0.94),
		Vignette = 0.5, Grain = 0.3,
		Bloom = { Intensity = 0.4, Radius = 9, Threshold = 0.8 },
		Lens = { Radius = 3, Range = 1.5 },
		Fog = { Color = Color3.new(0.045, 0.07, 0.1), Start = 1, HazeDistance = 60 },
	},
	BreachNight = {
		Inside = true, Space = "Night", Turn = 0, Near = 0.05, Far = 14000, Hand = 0.16,
		Ambient = Color3.fromRGB(9, 11, 16),
		Exposure = 0.95, Contrast = 1.08, Saturation = 1.12,
		Shadows = Vector3.new(1.03, 1, 0.97), Highlights = Vector3.new(1.16, 1, 0.78),
		Vignette = 0.48, Grain = 0.28,
		-- A white suit under a lamp is no lamp, so it is under what glows.
		Bloom = { Intensity = 0.2, Radius = 7, Threshold = 1.2 },
		Contact = { Radius = 0.22, Strength = 0.9 },
	},
	Workbench = {
		Inside = true, Space = "Day", Turn = 0, Sun = 0.4, Near = 0.04, Far = 14000, Hand = 0.12,
		Ambient = Color3.fromRGB(21, 18, 15),
		Exposure = 0.57, Contrast = 1.02, Saturation = 1.08,
		Shadows = Vector3.new(1.02, 0.99, 0.97), Highlights = Vector3.new(1.1, 1, 0.87),
		Vignette = 0.42, Grain = 0.32,
		Bloom = { Intensity = 0.3, Radius = 7, Threshold = 0.95 },
		Lens = { Radius = 4.5, Range = 0.5 },
		Contact = { Radius = 0.12, Strength = 0.35 },
	},
	Sunrise = {
		Space = "Sunrise", Turn = -16, Near = 0.2, Far = 14000, Hand = 0.04,
		Ambient = Color3.new(0.04, 0.055, 0.076), OutdoorAmbient = Color3.new(-0.012, -0.024, -0.036),
		Exposure = 0.32, Contrast = 1.05, Saturation = 1.05,
		Shadows = Vector3.new(1, 1, 1), Highlights = Vector3.new(1.08, 1, 0.9),
		Vignette = 0.45, Grain = 0.2,
		Bloom = { Intensity = 0.45, Radius = 10, Threshold = 0.8 },
	},
}

-- The gantry of shot 3 has the sun more from behind: from where it stands for the whole station, the
-- astronaut's own pack puts the hand on the rail in the dark. The planet stands so that the storm is
-- beside the rail.
LOOKS.GantryDay = table.clone(LOOKS.OrbitDay)
LOOKS.GantryDay.SunFrom = Vector3.new(0.11, 0.62, 0.78)
LOOKS.GantryDay.Turn, LOOKS.GantryDay.Ahead = 32, 300

-- Over the scene and before bloom, so what is dimmed glows less as film does. Contrast
-- turns about middle grey in stops, which keeps black black and never goes below it.
local GRADE = [[
#pragma parameter float exposure = 1
#pragma parameter float contrast = 1
#pragma parameter float saturation = 1
#pragma parameter float vignette = 0
#pragma parameter vec3 shadows = 1, 1, 1
#pragma parameter vec3 highlights = 1, 1, 1
vec4 Pass(PassInput i) {
	vec3 colour = max(Colour(i.UV).rgb, vec3(0.0)) * exposure;
	float light = dot(colour, vec3(0.2126, 0.7152, 0.0722));
	colour *= mix(shadows, highlights, smoothstep(0.02, 0.6, light));
	light = dot(colour, vec3(0.2126, 0.7152, 0.0722));
	colour = max(mix(vec3(light), colour, saturation), vec3(0.0));
	colour *= pow(max(light, 1e-5) / 0.18, contrast - 1.0);
	// The fourth power of the cosine at the edge of a wide lens, near enough.
	vec2 off = (i.UV - 0.5) * vec2(i.Texel.y / i.Texel.x, 1.0);
	float fall = 1.0 / (1.0 + 1.1 * dot(off, off));
	return vec4(colour * mix(1.0, fall * fall, vignette), 1.0);
}
]]

-- `Traced` is the profile that near shots are drawn with in a run that compares, or nil.
local Looks = { All = LOOKS, Traced = nil :: Enum.RenderingProfile? }

local bloom: BloomEffect? = nil
local lens: DepthOfFieldEffect? = nil
local rays: GodRaysEffect? = nil
local fog: FogEffect? = nil
local grade: RenderPass? = nil

-- Makes the effects every look shares, once.
function Looks.Build()
	local function under<T>(effect: T & Instance): T
		effect.Parent = Lighting
		return effect
	end
	local source = Instance.new("ShaderScript")
	source.Name = "DerelictGrade"
	source.Source = GRADE
	source.Parent = workspace
	bloom = under(Instance.new("BloomEffect"))
	lens = under(Instance.new("DepthOfFieldEffect"))
	rays = under(Instance.new("GodRaysEffect"))
	fog = under(Instance.new("FogEffect"))
	local pass = Instance.new("RenderPass")
	pass.Name = "DerelictGrade"
	pass.Shader = source.Name
	pass.Stage = Enum.PassStage.Transparent
	-- After whatever the sets and space draw.
	pass.Order = 100
	pass.Parent = Lighting
	grade = pass
end

-- How high the picture is against one of 1080 lines.
local scale = 1
local worn: Look? = nil

local function radii()
	local look, glow, blur, beams = worn, bloom, lens, rays
	if look == nil or glow == nil or blur == nil or beams == nil then
		return
	end
	glow.Radius = look.Bloom.Radius * scale
	if look.Lens ~= nil then
		blur.Radius = look.Lens.Radius * scale
	end
	if look.Rays ~= nil then
		beams.Radius = look.Rays.Radius * scale
	end
end

-- Fits what is measured in pixels to a picture so many lines high.
function Looks.Resize(height: number)
	if scale ~= height / 1080 then
		scale = height / 1080
		radii()
	end
end

-- Puts a look on. `space` is asked first, because a look may change its light.
function Looks.Set(name: string, space: Types.SpaceModule): Look
	local look = LOOKS[name]
	assert(look ~= nil, `Derelict has no look "{name}"`)
	assert(bloom ~= nil and lens ~= nil and rays ~= nil and fog ~= nil and grade ~= nil, "Looks.Build comes first")
	space.Set(look.Space, { Turn = look.Turn, Sun = look.SunFrom, Ahead = look.Ahead })
	if look.Sun ~= nil then
		Lighting.Brightness = look.Sun
	end
	if look.Ambient ~= nil then
		Lighting.Ambient = look.Ambient
	end
	if look.Ambient ~= nil or look.OutdoorAmbient ~= nil then
		Lighting.OutdoorAmbient = look.OutdoorAmbient or Color3.new()
	end
	Lighting.RenderingProfile = Looks.ProfileOf(look)

	bloom.Intensity, bloom.Threshold = look.Bloom.Intensity, look.Bloom.Threshold
	lens.Enabled = look.Lens ~= nil
	if look.Lens ~= nil then
		lens.Intensity = 1
	end
	rays.Enabled = look.Rays ~= nil
	if look.Rays ~= nil then
		rays.Intensity, rays.Threshold = look.Rays.Intensity, look.Rays.Threshold
	end
	worn = look
	radii()
	fog.Enabled = look.Fog ~= nil
	if look.Fog ~= nil then
		fog.Color, fog.Start, fog.HazeDistance = look.Fog.Color, look.Fog.Start, look.Fog.HazeDistance
	end
	Contact.Set(look.Contact)
	grade:SetMaterialParameter("exposure", 2 ^ look.Exposure)
	grade:SetMaterialParameter("contrast", look.Contrast)
	grade:SetMaterialParameter("saturation", look.Saturation)
	grade:SetMaterialParameter("vignette", look.Vignette)
	grade:SetMaterialParameter("shadows", look.Shadows)
	grade:SetMaterialParameter("highlights", look.Highlights)
	return look
end

-- The profile a look is drawn with.
function Looks.ProfileOf(look: Look): Enum.RenderingProfile
	return if look.Inside == true then Looks.Traced or RASTER else RASTER
end

-- Moves the sharp distance, for a look that has one.
function Looks.Focus(look: Look, metres: number)
	if look.Lens ~= nil and lens ~= nil then
		lens.FocusDistance = metres
		lens.FocusRange = metres * look.Lens.Range
	end
end

return Looks
