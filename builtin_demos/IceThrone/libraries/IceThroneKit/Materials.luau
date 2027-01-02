--!strict
-- The looks of the ice hall, one shared Material each. A mesh names its look by the last part of its file name.
--
-- `Materials.SetScale(2.75)` before or after parts are dressed says how many world units a metre of the models takes:
-- cracks, grains and depths follow it.

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local Shaders = require(script.Parent.Shaders)

type Value = number | Vector2 | Vector3

export type Look = {
	Color: Color3,
	Glow: number?, -- EmissiveStrength of the part
	GlowTint: Color3?,
	Transparency: number?,
	CastShadow: boolean?,
	Shader: string?, -- a name in Shaders.luau
	Values: { [string]: Value }?, -- what the shader declares
	Maps: { [string]: string }?, -- Material property to content name
}

local function picture(name: string): string
	return `demoassets/IceThrone/image/ice/tex-{name}.atex`
end

-- The queen's own maps lie beside her meshes.
local function worn(name: string): string
	return `demoassets/IceThrone/image/queen/{name}.atex`
end

local ICE = { MaterialTexture0 = picture("ice-depth"), MaterialTexture1 = picture("ice-surface") }
local STONE = { MaterialTexture0 = picture("marble-surface"), MaterialTexture1 = picture("marble-colour") }
local WOVEN = { MaterialTexture0 = picture("weave") }
local WHITE = Color3.new(1, 1, 1)

local Materials = {}

Materials.Looks = {
	-- Carved ice: milky blue with cracks inside, and light along its edges.
	Ice = {
		Color = Color3.fromRGB(226, 240, 255),
		Shader = "Crystal",
		Maps = ICE,
		Values = { body = Vector3.new(0.045, 0.19, 0.32), glow = Vector3.new(0.30, 0.74, 1.0), inner = 1, deep = 0.30, frost = 0.35, mirror = 0.15 },
	},
	-- Free crystals: you see through them.
	IceClear = {
		Color = Color3.fromRGB(232, 246, 255),
		Transparency = 0.02,
		Shader = "Crystal",
		Maps = ICE,
		Values = { body = Vector3.new(0.05, 0.22, 0.42), glow = Vector3.new(0.42, 0.84, 1.0), inner = 1.3, deep = 0.45, frost = 0.12, mirror = 0.8, clear = 0.72, rim = 1.6, tiles = 0.8 },
	},
	IceDark = {
		Color = Color3.fromRGB(214, 230, 255),
		Shader = "Crystal",
		Maps = ICE,
		Values = { body = Vector3.new(0.012, 0.048, 0.080), glow = Vector3.new(0.18, 0.54, 0.84), inner = 0.55, deep = 0.5, frost = 0.12, mirror = 0.55, rim = 0.8 },
	},
	-- `Ice` and `IceDark` for wide flat walls: half of the pattern, so the eye rests there and goes to the columns.
	IceCalm = {
		Color = Color3.fromRGB(226, 240, 255),
		Shader = "Crystal",
		Maps = ICE,
		Values = { body = Vector3.new(0.045, 0.19, 0.32), glow = Vector3.new(0.30, 0.74, 1.0), inner = 1, deep = 0.30, frost = 0.35, mirror = 0.15, still = -0.5 },
	},
	IceDarkCalm = {
		Color = Color3.fromRGB(214, 230, 255),
		Shader = "Crystal",
		Maps = ICE,
		Values = { body = Vector3.new(0.012, 0.048, 0.080), glow = Vector3.new(0.18, 0.54, 0.84), inner = 0.55, deep = 0.5, frost = 0.12, mirror = 0.55, rim = 0.8, still = -0.5 },
	},
	Frost = {
		Color = Color3.fromRGB(226, 238, 250),
		Shader = "Frost",
		Maps = { MaterialTexture0 = picture("frost") },
	},
	Rune = {
		Color = Color3.fromRGB(120, 214, 255),
		Glow = 1.5,
		GlowTint = Color3.fromRGB(28, 150, 255),
		CastShadow = false,
		Shader = "Rune",
		Values = { core = 0.4 },
	},
	Violet = {
		Color = Color3.fromRGB(226, 214, 255),
		Glow = 0.9,
		GlowTint = Color3.fromRGB(112, 52, 255),
		CastShadow = false,
		Shader = "Crystal",
		Maps = ICE,
		Values = { body = Vector3.new(0.07, 0.02, 0.26), glow = Vector3.new(0.50, 0.26, 1.0), inner = 1, deep = 0.2, frost = 0, mirror = 0.7, rim = 1.5, tiles = 1 },
	},
	-- What burns with cold light: pale at the heart, deep blue where its edges turn away.
	Flame = {
		Color = Color3.fromRGB(214, 240, 255),
		Glow = 1.5,
		GlowTint = Color3.fromRGB(40, 150, 255),
		CastShadow = false,
		Shader = "Crystal",
		Maps = ICE,
		Values = { body = Vector3.new(0.02, 0.10, 0.30), glow = Vector3.new(0.34, 0.78, 1.0), inner = 1, deep = 0.12, frost = 0, mirror = 0.7, rim = 1.5, tiles = 1.6 },
	},
	-- The large crystals of the roof, lit from their roots.
	Hanging = {
		Color = Color3.fromRGB(226, 240, 255),
		Glow = 0.8,
		GlowTint = Color3.fromRGB(56, 178, 255),
		CastShadow = false,
		Shader = "Hanging",
		Maps = { MaterialTexture0 = picture("ice-depth") },
	},
	Silver = {
		Color = Color3.fromRGB(196, 212, 232),
		Shader = "Stone",
		Maps = { MaterialTexture0 = picture("silver") },
		Values = { metal = 1, tiles = 1.1, relief = 0.22, polish = 1.5 },
	},
	-- Snow stone, for statues and the hall's floor.
	Marble = {
		Color = Color3.fromRGB(222, 234, 250),
		Shader = "Stone",
		Maps = STONE,
		Values = { tiles = 0.4, relief = 0.5, inner = 0.9 },
	},
	-- Floor crystal: takes its cracks from the world, so no two slabs are alike. Not for things that move.
	Slab = {
		Color = Color3.fromRGB(226, 240, 255),
		Shader = "Crystal",
		Maps = ICE,
		Values = { body = Vector3.new(0.045, 0.165, 0.33), glow = Vector3.new(0.34, 0.74, 1.0), inner = 0.95, deep = 0.9, frost = 0.42, mirror = 0.75, still = 1, tiles = 0.42, sparkle = 0.35 },
	},
	-- What glows far down under a floor.
	Deep = {
		Color = WHITE,
		Glow = 0.35,
		GlowTint = Color3.fromRGB(40, 150, 235),
		CastShadow = false,
		Shader = "Crystal",
		Maps = ICE,
		Values = { body = Vector3.new(0.010, 0.06, 0.15), glow = Vector3.new(0.20, 0.66, 1.0), inner = 1.2, deep = 1.6, frost = 0, mirror = 0.6, still = 2, tiles = 0.33, sparkle = 0 },
	},
	Carpet = {
		Color = Color3.fromRGB(24, 54, 124),
		Shader = "Cloth",
		Maps = WOVEN,
		Values = { weave = 6, relief = 0.7, fuzz = 1.2 },
	},
	-- The long carpets: U across, V once each four metres.
	Runner = {
		Color = WHITE,
		Shader = "Cloth",
		Maps = { ColorMap = picture("runner"), MaterialTexture0 = picture("weave") },
		Values = { weave = 26, stretch = 0.9, relief = 0.7, fuzz = 1.1, thread = 1 },
	},
	-- Leaded teal glass with the night behind it.
	Glass = {
		Color = WHITE,
		Glow = 0.9,
		GlowTint = WHITE,
		Shader = "Glass",
		Maps = { MaterialTexture0 = picture("glass") },
	},
	Skin = {
		Color = WHITE,
		Shader = "Skin",
		Maps = { ColorMap = worn("skin-color"), RoughnessMap = worn("skin-rough") },
	},
	Hair = {
		Color = WHITE,
		Shader = "Hair",
		Maps = { ColorMap = worn("hair-color"), NormalMap = worn("hair-normal"), MaterialTexture0 = picture("hair") },
	},
	-- Satin that falls in folds.
	Dress = {
		Color = WHITE,
		Shader = "Cloth",
		Maps = { ColorMap = worn("dress-color"), NormalMap = worn("dress-normal"), MaterialTexture0 = picture("weave") },
		Values = { weave = 60, relief = 0.18, fuzz = 0.7, silk = 1, shade = Vector3.new(0.35, 0.58, 1) },
	},
	-- Sheer: thin where you look straight through, thick at its folds.
	Veil = {
		Color = WHITE,
		Transparency = 0.02,
		CastShadow = false,
		Shader = "Cloth",
		Maps = { ColorMap = worn("veil-color"), MaterialTexture0 = picture("weave") },
		Values = { weave = 40, relief = 0.18, fuzz = 1.2, silk = 0.7, cover = 0.26, shade = Vector3.new(0.45, 0.70, 1) },
	},
	Gem = {
		Color = Color3.fromRGB(214, 226, 255),
		Glow = 0.4,
		GlowTint = Color3.fromRGB(30, 90, 255),
		Shader = "Crystal",
		Maps = ICE,
		Values = { body = Vector3.new(0.006, 0.03, 0.30), glow = Vector3.new(0.10, 0.32, 1.0), inner = 1.1, deep = 0.05, frost = 0, mirror = 1, rim = 1.4, tiles = 2, sparkle = 0.8 },
	},
	-- The pale half of a cut stone: bright on its own, never a hole in a dark room.
	GemPale = {
		Color = Color3.fromRGB(236, 248, 255),
		Glow = 0.35,
		GlowTint = Color3.fromRGB(140, 215, 255),
		Shader = "Crystal",
		Maps = ICE,
		Values = { body = Vector3.new(0.20, 0.46, 0.70), glow = Vector3.new(0.62, 0.90, 1.0), inner = 1.2, deep = 0.05, frost = 0, mirror = 1, rim = 1.2, tiles = 2, sparkle = 0.8 },
	},
	-- Wet and clear over the iris of its map.
	Eyes = { Color = WHITE, Shader = "Eye", Maps = { ColorMap = worn("eyes-color") } },
} :: { [string]: Look }

local made: { [string]: Material } = {}
local metre = 1
local shadersPlaced = false
local painted = ""

local function place(class: "ShaderScript" | "ShaderModule", name: string, source: string)
	local held = Instance.new(class) :: any
	held.Name = name
	held.Source = source
	held.Parent = ReplicatedStorage
end

-- The shaders are in the world once, before the first Material names one.
local function placeShaders()
	if shadersPlaced then
		return
	end
	shadersPlaced = true
	for name, source in Shaders :: { [string]: string } do
		if name == "Common" then
			place("ShaderModule", "IceThroneCommon", painted .. source)
		else
			place("ShaderScript", `IceThrone{name}`, source)
		end
	end
end

-- The shared Material of a look, made the first time it is asked for.
local function materialOf(name: string, look: Look): Material
	local known = made[name]
	if known then
		return known
	end
	placeShaders()
	local material = Instance.new("Material")
	material.Name = `IceThrone{name}`
	for property, content in look.Maps or {} :: { [string]: string } do
		(material :: any)[property] = content
	end
	if look.Shader then
		material.Shader = `IceThrone{look.Shader}`
	end
	material.Parent = ReplicatedStorage
	if look.Shader then
		for value, amount in look.Values or {} :: { [string]: Value } do
			material:SetMaterialParameter(value, amount)
		end
		material:SetMaterialParameter("metre", metre)
	end
	made[name] = material
	return material
end

-- Gives all looks the lamps of a room, as the GLSL function `Painted` that Shaders.luau describes. Before the first part
-- is dressed.
function Materials.Paint(source: string)
	painted = source
end

-- How many world units one metre of the models takes.
function Materials.SetScale(units: number)
	metre = units
	for name, material in made do
		if Materials.Looks[name].Shader then
			material:SetMaterialParameter("metre", units)
		end
	end
end

-- Dresses a part in a look. A name without a look is an error, so a misspelt file is found at once.
function Materials.Apply(part: BasePart, name: string)
	local look = Materials.Looks[name]
	assert(look, `no look named '{name}'`)
	part.Color = look.Color
	part.MaterialInstance = materialOf(name, look)
	part.EmissiveStrength = look.Glow or 0
	part.EmissiveTint = look.GlowTint or look.Color
	part.Transparency = look.Transparency or 0
	part.CastShadow = look.CastShadow ~= false
end

return Materials
