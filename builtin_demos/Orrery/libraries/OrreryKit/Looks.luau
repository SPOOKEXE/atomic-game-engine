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
	Coat = { Shader = "Wool", Values = { dye = Vector3.new(0.010, 0.017, 0.072), fuzz = 0.5 }, Maps = { NormalMap = "wool-normal" } },
	Hat = { Shader = "Wool", Values = { dye = Vector3.new(0.009, 0.015, 0.064), fuzz = 0.6 }, Maps = { NormalMap = "wool-normal" } },
	Scarf = { Shader = "Wool", Values = { dye = Vector3.new(0.085, 0.175, 0.36), fuzz = 0.7 }, Maps = { NormalMap = "wool-normal" } },
	Trousers = { Shader = "Wool", Values = { dye = Vector3.new(0.016, 0.016, 0.022), fuzz = 0.2 }, Maps = { NormalMap = "wool-normal" } },
	Skirt = {
		Shader = "Skirt",
		Maps = { ColorMap = "skirt-color", NormalMap = "skirt-normal", RoughnessMap = "skirt-rough", MaterialTexture0 = "skirt-glow" },
	},
	Leather = { Color = Color3.new(0.085, 0.034, 0.017), Shader = "Plain", Values = { rough = 0.42 } },
	Silver = { Color = Color3.new(0.80, 0.83, 0.90), Shader = "Metal", Values = { rough = 0.28 } },
	Wood = { Shader = "Plain", Values = { rough = 0.8 }, Maps = { ColorMap = "staff-color", NormalMap = "staff-normal" } },
	Stone = { Color = Color3.new(0.10, 0.34, 1), Shader = "Plain", Values = { rough = 0.12 }, Glow = 2.2, Tint = Color3.new(0.12, 0.42, 1), Shadow = false },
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
