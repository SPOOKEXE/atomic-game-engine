--!strict
-- What everything in the demo is made of: one shared Material for each look, made the first time a part wears it.

local Shaders = require(script.Parent.Shaders)
local ReplicatedStorage = game:GetService("ReplicatedStorage")

export type Look = {
	Color: Color3?,
	Clear: number?, -- Transparency
	Glow: number?,
	Tint: Color3?, -- of the glow
	Shadow: boolean?,
	Maps: { [string]: string }?, -- a Material's property and a picture of the mage
	Shader: string?, -- a name in Shaders
	Values: { [string]: number | Vector3 }?, -- what the shader declares
	Detail: { [string]: number }?, -- other numbers of the Material
}

local WHITE = Color3.new(1, 1, 1)

local Looks = {}

Looks.List = {
	Skin = { Shader = "Skin", Maps = { ColorMap = "skin-color", NormalMap = "skin-normal", RoughnessMap = "skin-rough" } },
	Eyes = { Shader = "Eyes", Maps = { ColorMap = "eyes-color" } },
	Hair = { Shader = "Hair", Maps = { ColorMap = "hair-color", NormalMap = "hair-normal" } },
	Coat = { Shader = "Wool", Values = { dye = Vector3.new(0.012, 0.0165, 0.036), fuzz = 0.5 }, Maps = { NormalMap = "wool-normal" } },
	Hat = { Shader = "Wool", Values = { dye = Vector3.new(0.011, 0.015, 0.033), fuzz = 0.6 }, Maps = { NormalMap = "wool-normal" } },
	Scarf = { Shader = "Wool", Values = { dye = Vector3.new(0.085, 0.15, 0.26), fuzz = 0.7 }, Maps = { NormalMap = "wool-normal" } },
	Trousers = { Shader = "Wool", Values = { dye = Vector3.new(0.016, 0.016, 0.022), fuzz = 0.2 }, Maps = { NormalMap = "wool-normal" } },
	Skirt = {
		Shader = "Skirt",
		Maps = { ColorMap = "skirt-color", NormalMap = "skirt-normal", RoughnessMap = "skirt-rough", MaterialTexture0 = "skirt-glow" },
	},
	Leather = { Color = Color3.new(0.085, 0.034, 0.017), Shader = "Plain", Values = { rough = 0.42 } },
	Silver = { Color = Color3.new(0.80, 0.83, 0.90), Shader = "Metal", Values = { rough = 0.28 } },
	Wood = { Shader = "Plain", Values = { rough = 0.8 }, Maps = { ColorMap = "staff-color", NormalMap = "staff-normal" } },
	Stone = { Color = Color3.new(0.10, 0.34, 1), Shader = "Plain", Values = { rough = 0.12 }, Glow = 2.2, Tint = Color3.new(0.12, 0.42, 1), Shadow = false },
	Marble = { Shader = "Marble" },
	Rock = { Shader = "Rock" },
	Peaks = { Shader = "Peaks", Shadow = false },
	Dial = { Shader = "Dial" },
	Brass = { Color = Color3.new(0.80, 0.52, 0.22), Shader = "Metal", Values = { rough = 0.30, dirt = 0.55 } },
	Bronze = { Color = Color3.new(0.20, 0.23, 0.20), Shader = "Metal", Values = { rough = 0.55, dirt = 0.6 } },
	CloudSea = { Shader = "CloudSea", Clear = 0.02, Shadow = false },
	Lamp = { Color = Color3.new(1, 0.75, 0.42), Shader = "Plain", Glow = 5, Shadow = false },
	Moon = { Shader = "Moon", Shadow = false },
	Glyph = { Shader = "Glyph", Clear = 0.02, Shadow = false },
	Force = { Shader = "Force", Clear = 0.02, Shadow = false },
	Flame = { Shader = "Flame", Clear = 0.02, Shadow = false },
	Tide = { Shader = "Tide", Clear = 0.02, Shadow = false },
	Glass = { Shader = "Glass", Clear = 0.02 },
	Shield = { Shader = "Shield", Clear = 0.02, Shadow = false },
	Scorch = { Shader = "Scorch", Clear = 0.02, Shadow = false },
	Shock = { Shader = "Shock", Clear = 0.02, Shadow = false },
	Sun = { Shader = "Sun", Shadow = false },
	Halo = { Shader = "Halo", Clear = 0.02, Shadow = false },
	Wing = { Shader = "Wing", Clear = 0.02, Shadow = false },
	-- The same wing with nothing seen through it, for one so near that the lens must find it sharp.
	DarkWing = { Shader = "Wing", Shadow = false },
	Fur = { Color = Color3.new(0.20, 0.32, 0.55), Shader = "Plain", Values = { rough = 0.9 }, Glow = 0.22, Tint = Color3.new(0.55, 0.80, 1), Shadow = false },
	Void = { Shader = "Void", Shadow = false },
	World = { Shader = "World" },
	Rings = { Shader = "Rings", Clear = 0.02, Shadow = false },
	Ember = { Color = Color3.new(0.10, 0.09, 0.10), Shader = "Plain", Glow = 0, Tint = Color3.new(1, 0.4, 0.1) },
} :: { [string]: Look }

local made: { [string]: Material } = {}
local placed: { [string]: boolean } = {}

local function Place(name: string)
	if placed[name] then
		return
	end
	placed[name] = true
	local held = Instance.new("ShaderScript")
	held.Name = `Orrery{name}`
	held.Source = Shaders[name]
	held.Parent = ReplicatedStorage
end

-- A Material of its own for the look, for a part whose numbers move.
function Looks.Make(name: string): Material
	local look = assert(Looks.List[name], `no look named {name}`)
	local material = Instance.new("Material")
	material.Name = `Orrery{name}`
	for property, picture in look.Maps or {} :: { [string]: string } do
		(material :: any)[property] = `demoassets/Orrery/image/mage/{picture}.atex`
	end
	for property, value in look.Detail or {} :: { [string]: number } do
		(material :: any)[property] = value
	end
	if look.Shader then
		Place(look.Shader)
		material.Shader = `Orrery{look.Shader}`
	end
	material.Parent = ReplicatedStorage
	for key, value in look.Values or {} :: { [string]: number | Vector3 } do
		material:SetMaterialParameter(key, value)
	end
	return material
end

function Looks.Apply(part: BasePart, name: string, own: boolean?): Material
	local look = assert(Looks.List[name], `no look named {name}`)
	local material = if own then Looks.Make(name) else made[name] or Looks.Make(name)
	if not own then
		made[name] = material
	end
	part.Color = look.Color or WHITE
	part.MaterialInstance = material
	part.Transparency = look.Clear or 0
	part.EmissiveStrength = look.Glow or 0
	part.EmissiveTint = look.Tint or look.Color or WHITE
	part.CastShadow = look.Shadow ~= false
	return material
end

return Looks
