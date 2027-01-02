--!strict
-- Every setting of the suite, once: the panel draws its rows from this list, the server checks
-- requests against it and "Print settings" writes it out as Luau.
--
-- `Owner` says who may change a setting. A "player" setting is changed by a player's own script
-- for that player alone. The engine takes the rest from the server only, so the panel asks for
-- them through the suite's remote and everybody sees the change.
local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Settings = {}

export type Value = boolean | number | string

export type Setting = {
	Key: string,
	Section: string,
	Label: string,
	Hint: string?,
	Kind: "switch" | "number" | "choice",
	Owner: "player" | "server",
	Low: number?,
	High: number?,
	Step: number?,
	Unit: string?,
	Choices: { string }?,
	-- Whether it does anything as the others are now. Nil is always.
	Applies: (() -> boolean)?,
	Read: () -> Value?,
	Write: (value: Value) -> (),
	-- The line that sets it in a script, or nil when there is nothing to say.
	Print: ((value: Value) -> string?)?,
}

-- What the suite says about itself: the scene, its view, its lamps. Made by the server.
Settings.SUITE = "LightingSuite"
Settings.REMOTE = "LightingControl"

function Settings.Suite(): Instance?
	return ReplicatedStorage:FindFirstChild(Settings.SUITE)
end

-- The ways to light a picture. `Frame` is one of the engine's render frames and `Rays` a ready
-- set of ray settings, so a mode is one or the other.
export type Mode = { Key: string, Label: string, Frame: Enum.RenderingProfile?, Rays: string? }
Settings.Modes = {
	{ Key = "Raster", Label = "Rasterised", Frame = Enum.RenderingProfile.DefaultPBR },
	{ Key = "Performance", Label = "Hybrid, performance", Rays = "Performance" },
	{ Key = "Balanced", Label = "Hybrid, balanced", Rays = "Balanced" },
	{ Key = "Quality", Label = "Hybrid, quality", Rays = "Quality" },
	{ Key = "PathTraced", Label = "Path traced", Rays = "PathTraced" },
	{ Key = "Custom", Label = "Rays, own settings", Rays = "Custom" },
	{ Key = "RasterUpscaled", Label = "Profile: Raster Upscaled", Frame = Enum.RenderingProfile.RasterUpscaled },
	{ Key = "FramePerformance", Label = "Profile: Ray Traced Performance", Frame = Enum.RenderingProfile.RayTracedPerformance },
	{ Key = "FrameQuality", Label = "Profile: Ray Traced Quality", Frame = Enum.RenderingProfile.RayTracedQuality },
	{ Key = "FramePaths", Label = "Profile: Path Traced", Frame = Enum.RenderingProfile.PathTraced },
} :: { Mode }

function Settings.ModeOf(key: string): Mode?
	for _, mode in Settings.Modes do
		if mode.Key == key then
			return mode
		end
	end
	return nil
end

-- What a mode without a frame of its own leaves the world with.
Settings.NO_FRAME = Enum.RenderingProfile.WorldSetting

local function framed(): boolean
	return Lighting.RenderingProfile ~= Settings.NO_FRAME
end

local function readMode(): string
	local frame, rays = Lighting.RenderingProfile, Lighting.RaytraceProfile.Name
	for _, mode in Settings.Modes do
		if framed() and mode.Frame == frame or not framed() and mode.Rays == rays then
			return mode.Key
		end
	end
	return "Raster"
end

local function rays(): boolean
	return not framed() and Lighting.RaytraceEnabled
end

local function hybrid(): boolean
	return rays() and Lighting.RaytraceMode == Enum.RaytraceMode.Hybrid
end

local function upscaled(): boolean
	return rays() and Lighting.RaytraceUpscaler ~= Enum.RaytraceUpscaler.None
end

local SIZES = { "Off", "Quarter", "Half", "Full" }

-- A number as a script would have it, without a tail of digits.
local function plain(value: number): string
	return (string.gsub(string.format("%.3f", value), "%.?0+$", ""))
end

local list: { Setting } = {}
Settings.List = list

local function add(setting: Setting)
	table.insert(list, setting)
end

-- One of the ray settings of `Lighting`, whose name is also its key.
local function ray(property: string, label: string, hint: string?, more: any)
	local light = Lighting :: any
	local names = more.Enum
	add({
		Key = property,
		Section = more.Section or "Rays",
		Label = label,
		Hint = hint,
		Kind = if names then "choice" else "number",
		Owner = "server",
		Low = more.Low,
		High = more.High,
		Step = more.Step or 1,
		Unit = more.Unit,
		Choices = more.Choices,
		Applies = more.Applies or rays,
		Read = function()
			return if names then light[property].Name else light[property]
		end,
		Write = function(value: Value)
			light[property] = if names then names[value] else value
		end,
		Print = function(value: Value)
			return if names
				then `Lighting.{property} = Enum.{more.EnumName}.{value}`
				else `Lighting.{property} = {plain(value :: number)}`
		end,
	})
end

local function eye(): Camera?
	return workspace.CurrentCamera :: Camera?
end

-- A feature a player's own camera may leave out, by its bit.
local function feature(key: string, label: string, bit: number)
	add({
		Key = key,
		Section = "Light",
		Label = label,
		Kind = "switch",
		Owner = "player",
		Read = function()
			local camera = eye()
			return camera == nil or bit32.band(camera.RenderFeatureDisableMask, bit) == 0
		end,
		Write = function(value: Value)
			local camera = eye()
			if camera ~= nil then
				local mask = camera.RenderFeatureDisableMask
				camera.RenderFeatureDisableMask = if value then bit32.band(mask, bit32.bnot(bit)) else bit32.bor(mask, bit)
			end
		end,
	})
end

-- A value of the light service that a player may have as they like.
local function sun(property: string, label: string, hint: string?, high: number, step: number)
	local light = Lighting :: any
	add({
		Key = property,
		Section = "Sun and fog",
		Label = label,
		Hint = hint,
		Kind = "number",
		Owner = "player",
		Low = 0,
		High = high,
		Step = step,
		Read = function()
			return light[property]
		end,
		Write = function(value: Value)
			light[property] = value
		end,
		Print = function(value: Value)
			return `Lighting.{property} = {plain(value :: number)}`
		end,
	})
end

-- An attribute of the suite, which its server script follows.
local function own(key: string, more: any)
	add({
		Key = key,
		Section = more.Section,
		Label = more.Label,
		Hint = more.Hint,
		Kind = more.Kind,
		Owner = "server",
		Low = more.Low,
		High = more.High,
		Step = more.Step,
		Unit = more.Unit,
		Applies = more.Applies,
		Read = function()
			local suite = Settings.Suite()
			return if suite then suite:GetAttribute(key) :: Value? else nil
		end,
		Write = function(value: Value)
			local suite = Settings.Suite()
			if suite then
				suite:SetAttribute(key, value)
			end
		end,
	})
end

local modes = {}
for _, mode in Settings.Modes do
	table.insert(modes, mode.Key)
end
add({
	Key = "Mode",
	Section = "",
	Label = "Light mode",
	Hint = "Profiles draw small and build the picture up. The others draw every pixel.",
	Kind = "choice",
	Owner = "server",
	Choices = modes,
	Read = readMode,
	Write = function(value: Value)
		local mode = Settings.ModeOf(value :: string)
		if mode then
			Lighting.RenderingProfile = mode.Frame or Settings.NO_FRAME
			Lighting.RaytraceProfile = (Enum.RaytraceProfile :: any)[mode.Rays or "Off"]
		end
	end,
	Print = function(value: Value)
		local mode = Settings.ModeOf(value :: string)
		if mode == nil then
			return nil
		end
		return `Lighting.RenderingProfile = Enum.RenderingProfile.{(mode.Frame or Settings.NO_FRAME).Name}\nLighting.RaytraceProfile = Enum.RaytraceProfile.{mode.Rays or "Off"}`
	end,
})

feature("Shadows", "Shadows", 1)
add({
	Key = "BouncedLight",
	Section = "Light",
	Label = "Bounced light",
	Hint = "What walls and floors pass on. Needs rays.",
	Kind = "switch",
	Owner = "server",
	Applies = hybrid,
	Read = function()
		return Lighting.RaytraceGlobalIllumination ~= Enum.RaytraceResolution.Off
	end,
	Write = function(value: Value)
		Lighting.RaytraceGlobalIllumination = if value then Enum.RaytraceResolution.Half else Enum.RaytraceResolution.Off
	end,
})
feature("Reflections", "Reflections", 8)
feature("Glass", "Glass bends what is behind it", 16)
feature("Occlusion", "Darker corners", 2)
feature("Glow", "Glowing parts", 4)

ray("RaytraceMode", "Method", "Hybrid traces the parts below. Path traced follows all light.", {
	Enum = Enum.RaytraceMode,
	EnumName = "RaytraceMode",
	Choices = { "Hybrid", "PathTraced" },
})
for _, part in
	{
		{ "RaytraceShadows", "Sun shadows", hybrid },
		{ "RaytraceGlobalIllumination", "Bounced light", rays },
		{ "RaytraceReflections", "Reflections", hybrid },
		{ "RaytraceRefraction", "Glass", rays },
	} :: { any }
do
	ray(part[1], part[2], if part[1] == "RaytraceShadows" then "How many of the pixels send rays, for each kind." else nil, {
		Enum = Enum.RaytraceResolution,
		EnumName = "RaytraceResolution",
		Choices = SIZES,
		Applies = part[3],
	})
end
ray("RaytraceBounces", "Bounces", "How many surfaces light may come off.", { Low = 1, High = 8 })
ray("RaytraceIndirectRays", "Rays for bounced light", "For each traced pixel. More is cleaner and slower.", { Low = 1, High = 16 })
ray("RaytraceShadowRays", "Rays for shadows", nil, { Low = 1, High = 16, Applies = hybrid })
ray("RaytraceReflectionRays", "Rays for reflections", nil, { Low = 1, High = 16, Applies = hybrid })
ray("RaytraceRefractionRays", "Rays for glass", nil, { Low = 1, High = 16 })
ray("RaytraceReflectionRoughness", "Roughest reflection", "Rougher surfaces show bounced light instead.", {
	Low = 0.1,
	High = 1,
	Step = 0.05,
	Applies = hybrid,
})
ray("RaytraceBounceSteps", "Longest path", "Steps a path may take, 0 for no end. Lower is faster.", {
	Low = 0,
	High = 2048,
	Step = 64,
	Applies = hybrid,
})
ray("RaytraceHistoryFrames", "Frames averaged", "More is cleaner and follows changes slower.", { Low = 1, High = 128 })
ray("RaytraceDenoisePasses", "Smoothing passes", nil, { Low = 1, High = 6 })

ray("RaytraceUpscaler", "Upscaler", "Builds the picture up from a smaller one. Rays only.", {
	Section = "Picture",
	Enum = Enum.RaytraceUpscaler,
	EnumName = "RaytraceUpscaler",
	Choices = { "None", "Temporal", "FSR1", "FSR2" },
})
ray("RaytraceResolutionScale", "Resolution", "Part of each side that is drawn. Needs an upscaler.", {
	Section = "Picture",
	Low = 0.25,
	High = 1,
	Step = 0.05,
	Applies = upscaled,
})
ray("RaytraceSharpness", "Sharpness", nil, { Section = "Picture", Low = 0, High = 1, Step = 0.05, Applies = upscaled })

-- Each player's picture passes through a pass of their own, which is off at zero.
local EXPOSURE = "SuiteExposure"
Settings.ExposurePass = nil :: RenderPass?
function Settings.MakeExposure()
	local shader = Instance.new("ShaderScript")
	shader.Name = EXPOSURE
	shader.Source = [[
#pragma parameter float gain = 1
vec4 Pass(PassInput i) {
	return vec4(Colour(i.UV).rgb * gain, 1.0);
}
]]
	shader.Parent = workspace
	local pass = Instance.new("RenderPass")
	pass.Name = `{EXPOSURE}Pass`
	pass.Shader = EXPOSURE
	pass.Stage = Enum.PassStage.Transparent
	pass.Order = 100
	pass.Enabled = false
	pass:SetAttribute("Stops", 0)
	pass.Parent = Lighting
	Settings.ExposurePass = pass
end
add({
	Key = "Exposure",
	Section = "Picture",
	Label = "Exposure",
	Hint = "Stops: one more is twice the light.",
	Kind = "number",
	Owner = "player",
	Low = -4,
	High = 4,
	Step = 0.25,
	Read = function()
		local pass = Settings.ExposurePass
		return if pass then pass:GetAttribute("Stops") :: number else 0
	end,
	Write = function(value: Value)
		local pass = Settings.ExposurePass
		if pass then
			pass:SetAttribute("Stops", value)
			pass:SetMaterialParameter("gain", 2 ^ (value :: number))
			pass.Enabled = value ~= 0
		end
	end,
	Print = function(value: Value)
		return if value == 0 then nil else `-- Exposure {plain(value :: number)} stops: a RenderPass that multiplies the colour by {plain(2 ^ (value :: number))}`
	end,
})

local function effect(class: string): any
	return Lighting:FindFirstChildOfClass(class)
end
add({
	Key = "Bloom",
	Section = "Picture",
	Label = "Bloom",
	Hint = "How far bright things glow over their edge.",
	Kind = "number",
	Owner = "server",
	Low = 0,
	High = 3,
	Step = 0.05,
	Read = function()
		local bloom = effect("BloomEffect")
		return if bloom and bloom.Enabled then bloom.Intensity else 0
	end,
	Write = function(value: Value)
		local bloom = effect("BloomEffect")
		if bloom then
			bloom.Intensity = value
			bloom.Enabled = value ~= 0
		end
	end,
	Print = function(value: Value)
		local bloom = effect("BloomEffect")
		if bloom == nil or value == 0 then
			return nil
		end
		return `local bloom = Instance.new("BloomEffect")\nbloom.Intensity = {plain(value :: number)}\n`
			.. `bloom.Threshold = {plain(bloom.Threshold)}\nbloom.Radius = {plain(bloom.Radius)}\nbloom.Parent = Lighting`
	end,
})

sun("Brightness", "Sun and sky", nil, 10, 0.1)
sun("ClockTime", "Hour", "The hour of the day places the sun.", 24, 0.05)
ray("RaytraceSunSize", "Width of the sun", "Degrees. A wider sun has softer shadows.", {
	Section = "Sun and fog",
	Low = 0,
	High = 10,
	Step = 0.1,
	Applies = rays,
})
local function foggy(): boolean
	local fog = effect("FogEffect")
	return fog ~= nil and fog.Enabled
end
add({
	Key = "Fog",
	Section = "Sun and fog",
	Label = "Fog",
	Kind = "switch",
	Owner = "server",
	Read = foggy,
	Write = function(value: Value)
		local fog = effect("FogEffect")
		if fog then
			fog.Enabled = value
		end
	end,
})
add({
	Key = "FogEnd",
	Section = "Sun and fog",
	Label = "Fog hides all at",
	Hint = "Metres from the camera.",
	Kind = "number",
	Owner = "server",
	Low = 10,
	High = 1000,
	Step = 10,
	Unit = " m",
	Applies = foggy,
	Read = function()
		local fog = effect("FogEffect")
		return if fog then fog.End else nil
	end,
	Write = function(value: Value)
		local fog = effect("FogEffect")
		if fog then
			-- It keeps its share of clear air.
			local share = if fog.End > 0 then fog.Start / fog.End else 0
			fog.End = value
			fog.Start = value :: number * share
		end
	end,
	Print = function(value: Value)
		local fog = effect("FogEffect")
		if fog == nil or not fog.Enabled then
			return nil
		end
		local colour: Color3 = fog.Color
		return `local fog = Instance.new("FogEffect")\nfog.Enabled = true\nfog.Start = {plain(fog.Start)}\nfog.End = {plain(value :: number)}\n`
			.. `fog.Color = Color3.new({plain(colour.R)}, {plain(colour.G)}, {plain(colour.B)})\nfog.Parent = Lighting`
	end,
})

own("LampPower", {
	Section = "Lamps",
	Label = "Lamp power",
	Hint = "Times what each lamp and glowing part has.",
	Kind = "number",
	Low = 0,
	High = 4,
	Step = 0.05,
	Unit = "x",
})
own("Lamps", {
	Section = "Lamps",
	Label = "Lamps of each kind",
	Hint = "The lamp field has point lamps and spot lamps.",
	Kind = "number",
	Low = 0,
	High = 256,
	Step = 1,
	Applies = function()
		local suite = Settings.Suite()
		return suite ~= nil and (suite:GetAttribute("LampMax") or 0) :: number > 0
	end,
})
own("Moving", {
	Section = "Lamps",
	Label = "Things move",
	Hint = "Off lets a path traced picture settle.",
	Kind = "switch",
})

local byKey: { [string]: Setting } = {}
for _, setting in list do
	byKey[setting.Key] = setting
end

function Settings.Find(key: string): Setting?
	return byKey[key]
end

-- The value a setting would take, or nil when it cannot be one of it. Numbers are held to the
-- setting's range and step.
function Settings.Check(setting: Setting, value: unknown): Value?
	if setting.Kind == "switch" then
		return if type(value) == "boolean" then value else nil
	elseif setting.Kind == "choice" then
		return if type(value) == "string" and table.find(setting.Choices or {}, value) then value else nil
	end
	if type(value) ~= "number" or value ~= value then
		return nil
	end
	local low, high, step = setting.Low or 0, setting.High or 1, setting.Step or 1
	return math.clamp(low + math.round((math.clamp(value, low, high) - low) / step) * step, low, high)
end

-- Whether two values of a setting are one to whoever looks.
function Settings.Same(a: Value?, b: Value?): boolean
	if type(a) == "number" and type(b) == "number" then
		return math.abs(a - b) < 1e-3
	end
	return a == b
end

-- All of it as a script that lights another world the same way.
function Settings.Print(scene: string): string
	local lines = {
		`-- {scene}, from the Lighting demo`,
		`local Lighting = game:GetService("Lighting")`,
		`Lighting.GeographicLatitude = {plain(Lighting.GeographicLatitude)}`,
	}
	for _, name in { "Ambient", "OutdoorAmbient" } do
		local colour: Color3 = (Lighting :: any)[name]
		table.insert(lines, `Lighting.{name} = Color3.new({plain(colour.R)}, {plain(colour.G)}, {plain(colour.B)})`)
	end
	for _, setting in list do
		local value = setting.Read()
		-- Ray settings say nothing while no ray is sent.
		local idle = string.sub(setting.Key, 1, 8) == "Raytrace" and not rays()
		local line = if setting.Print and value ~= nil and not idle then setting.Print(value) else nil
		if line then
			table.insert(lines, line)
		end
	end
	local camera = eye()
	if camera ~= nil and camera.RenderFeatureDisableMask ~= 0 then
		table.insert(lines, `Lighting.RenderFeatureDisableMask = {camera.RenderFeatureDisableMask}`)
	end
	return table.concat(lines, "\n")
end

return Settings
