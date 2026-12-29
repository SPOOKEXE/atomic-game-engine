--!strict
-- The looks of the kit, one shared `Material` each. A mesh names its look by the last part of its file name, and
-- `Paint` is the same wood as `Wood` with a coat in the colour of the part.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

export type Look = {
	Picture: string?, -- a material of assets/image
	Color: Color3?, -- of the part when nobody gives another
	Values: { [string]: number }?, -- of `Surface.luau`
	Glass: boolean?,
	Shader: string?, -- one of `Lights.luau`, for what shines at night
	Glow: number?,
	Shadow: boolean?,
}

local SHADER, GLASS = "IsleSurface", "IsleGlass"
local WHITE = Color3.new(1, 1, 1)

local Materials = {}

-- The light of a lamp or a candle.
Materials.Flame = Color3.new(1, 0.62, 0.28)

Materials.Looks = {
	Wood = { Picture = "wood", Values = { moss = 0.30 } },
	-- Wood of a room, that no rain reaches.
	WoodDry = { Picture = "wood", Color = Color3.new(0.74, 0.60, 0.46), Values = { moss = 0 } },
	Paint = { Picture = "wood", Color = Color3.new(0.33, 0.055, 0.035), Values = { coat = 1, wear = 0.42, moss = 0.26 } },
	-- The same paint after more winters, and before them.
	PaintWorn = { Picture = "wood", Color = Color3.new(0.33, 0.055, 0.035), Values = { coat = 1, wear = 0.62, moss = 0.34 } },
	PaintFresh = { Picture = "wood", Color = Color3.new(0.33, 0.055, 0.035), Values = { coat = 1, wear = 0.24, moss = 0.12 } },
	Plank = { Picture = "planks", Values = { moss = 0, tones = 0.35 } },
	Shake = { Picture = "shake", Values = { moss = 0.52 } },
	ShakeMossy = { Picture = "shake", Values = { moss = 0.66 } },
	Bark = { Picture = "bark", Values = { moss = 0.45, tones = 0.6 } },
	Endgrain = { Picture = "endgrain", Values = { moss = 0.12 } },
	-- Zinc gone from half of it.
	Rust = { Picture = "rust", Color = Color3.new(0.34, 0.35, 0.36), Values = { coat = 1, wear = 0.50, chalk = 0.52, metal = 0.55, moss = 0.16, tones = 0.6 } },
	RustBare = { Picture = "rust", Color = Color3.new(0.09, 0.08, 0.075), Values = { coat = 1, wear = 0.58, chalk = 0.6, metal = 0.2, moss = 0.05, tones = 0.6 } },
	-- Tin and iron that somebody painted.
	RustPainted = { Picture = "rust", Color = Color3.new(0.33, 0.06, 0.04), Values = { coat = 1, wear = 0.40, chalk = 0.55, moss = 0.12, tones = 0.4 } },
	Stone = { Picture = "stone", Color = Color3.new(0.76, 0.75, 0.72), Values = { moss = 0.42 } },
	StoneLow = { Picture = "stone", Color = Color3.new(0.70, 0.69, 0.66), Values = { moss = 0.66 } },
	-- Stone under a roof.
	StoneDry = { Picture = "stone", Color = Color3.new(0.72, 0.70, 0.66), Values = { moss = 0 } },
	Rubble = { Picture = "rubble", Values = { moss = 0.42, tones = 0.2 } },
	Mortar = { Picture = "mortar", Color = Color3.new(0.66, 0.64, 0.58), Values = { coat = 1, wear = 0.40, chalk = 0.9, moss = 0.30, tones = 0.15 } },
	MortarBare = { Picture = "mortar", Values = { moss = 0.3, tones = 0.15 } },
	-- Limed walls of a room.
	Plaster = { Picture = "mortar", Color = Color3.new(0.58, 0.54, 0.44), Values = { coat = 1, wear = 0.24, chalk = 0.95, moss = 0, tones = 0 } },
	Rock = { Picture = "rock", Values = { moss = 0.62, tones = 0 } },
	Rope = { Picture = "rope", Color = Color3.new(0.80, 0.78, 0.76), Values = { moss = 0.1, tones = 0.4 } },
	Net = { Picture = "net", Color = Color3.new(0.10, 0.21, 0.19), Values = { cut = 1, moss = 0, tones = 0.3 } },
	Cloth = { Picture = "cloth", Color = Color3.new(0.30, 0.28, 0.19), Values = { moss = 0.1, tones = 0.5 } },
	Hay = { Picture = "hay", Values = { moss = 0, tones = 0.5 } },
	-- Things to hold. Their weather is their own and moves with them.
	Haft = { Picture = "wood", Color = Color3.new(0.80, 0.60, 0.40), Values = { moss = 0, tones = 0.3, held = 1 } },
	Iron = { Picture = "rust", Color = Color3.new(0.055, 0.055, 0.06), Values = { coat = 1, wear = 0.36, chalk = 0.42, metal = 0.75, moss = 0, tones = 0.2, held = 1 } },
	Steel = { Picture = "rust", Color = Color3.new(0.42, 0.41, 0.39), Values = { coat = 1, wear = 0.24, chalk = 0.34, metal = 0.9, moss = 0, tones = 0.2, held = 1 } },
	Paper = { Picture = "mortar", Color = Color3.new(0.56, 0.48, 0.33), Values = { coat = 1, wear = 0.22, chalk = 0.92, moss = 0, tones = 0.2, relief = 0.3, held = 1 } },
	Label = { Picture = "mortar", Color = Color3.new(0.40, 0.07, 0.035), Values = { coat = 1, wear = 0.25, chalk = 0.8, moss = 0, tones = 0.2, relief = 0.3, held = 1 } },
	Cord = { Picture = "rope", Color = Color3.new(0.80, 0.78, 0.76), Values = { moss = 0, tones = 0.3, held = 1 } },
	Sacking = { Picture = "cloth", Color = Color3.new(0.44, 0.39, 0.31), Values = { moss = 0, tones = 0.2, held = 1 } },
	Bottle = { Color = Color3.new(0.03, 0.10, 0.045), Glass = true, Shadow = true },
	BarkHeld = { Picture = "bark", Values = { moss = 0.22, tones = 0.4, held = 1 } },
	EndgrainHeld = { Picture = "endgrain", Values = { moss = 0, held = 1 } },
	-- Wood the sea gave back: grey, clean and without a splinter.
	Drift = { Picture = "wood", Color = Color3.new(0.98, 0.93, 0.85), Values = { moss = 0, tones = 0.5, bleach = 0.72 } },
	-- Beach stones, each of another rock.
	Shingle = { Picture = "rock", Color = Color3.new(0.82, 0.79, 0.74), Values = { moss = 0, tones = 1.5, relief = 0.5 } },
	-- Kelp and bladder wrack of the last tide, still wet.
	Kelp = { Picture = "cloth", Color = Color3.new(0.115, 0.080, 0.030), Values = { moss = 0, tones = 1.2, gloss = 0.42, relief = 0.5 } },
	Glass = { Color = Color3.new(0.20, 0.25, 0.24), Glass = true, Shadow = false },
	Glow = { Color = Color3.new(1, 0.52, 0.16), Glow = 3, Shadow = false },
	-- The same wick before anybody has lit it.
	GlowOut = { Color = Color3.new(0.05, 0.045, 0.04), Shadow = false },
	-- Panes of a room with a lamp in it. From within they are glass.
	PaneLit = { Color = Color3.new(1, 0.56, 0.20), Shader = "Pane", Shadow = false },
	-- The shine round a flame, on a ball.
	Halo = { Color = Color3.new(1, 0.52, 0.18), Shader = "Halo", Shadow = false },
	-- Light of a lighthouse on the damp of the air, on a cone.
	Beam = { Color = Color3.new(1, 0.86, 0.60), Shader = "Beam", Shadow = false },
} :: { [string]: Look }

-- What things under a roof wear.
Materials.Dry = { Wood = "WoodDry", Stone = "StoneDry" } :: { [string]: string }

-- The same looks for walls that stand on the ground: the shader wets their lowest part.
for _, name in { "Wood", "Paint", "PaintWorn", "PaintFresh", "Stone", "Mortar" } do
	local look = table.clone(Materials.Looks[name])
	local values = table.clone(look.Values or {})
	values.foot = 1
	look.Values = values
	Materials.Looks[name .. "Foot"] = look
end

local made: { [string]: Material } = {}
local unit = 1

-- Old panes: thin glass, with years of salt and dust that lie thickest where the rain does not reach.
local PANE = [[
#include "engine/look"

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float dust = 0.6 * LookNoise(i.WorldPosition * 1.7) + 0.4 * LookNoise(i.WorldPosition * 9.0);
	dust = smoothstep(0.35, 0.85, dust);
	o.Albedo = mix(o.Albedo, vec3(0.30, 0.29, 0.25), dust * 0.7);
	o.Alpha = mix(o.Alpha, 0.85, dust * 0.6);
	o.Roughness = mix(0.08, 0.7, dust);
}
]]

local function placeShader(name: string, source: string)
	if not ReplicatedStorage:FindFirstChild(name) then
		local shader = Instance.new("ShaderScript")
		shader.Name = name
		shader.Source = source
		shader.Parent = ReplicatedStorage
	end
end

-- The shared Material of a look, made the first time it is asked for.
function Materials.Get(name: string): Material
	local known = made[name]
	if known then
		return known
	end
	local look = Materials.Looks[name]
	assert(look, `no look named '{name}'`)
	local material = Instance.new("Material")
	material.Name = `Isle{name}`
	if look.Picture then
		placeShader(SHADER, require(script.Parent.Surface) :: any)
		material.MaterialId = `demoassets/SurvivalIsles/image/{look.Picture}.amat`
		material.Shader = SHADER
	elseif look.Shader then
		placeShader(`Isle{look.Shader}`, (require(script.Parent.Lights) :: any)[look.Shader])
		material.Shader = `Isle{look.Shader}`
	elseif look.Glass then
		placeShader(GLASS, PANE)
		material.Shader = GLASS
	end
	material.Parent = ReplicatedStorage
	if look.Picture then
		material:SetMaterialParameter("unit", unit)
		for value, amount in look.Values or {} :: { [string]: number } do
			material:SetMaterialParameter(value, amount)
		end
	end
	made[name] = material
	return material
end

-- How many world units one metre of the kit takes: grain and moss follow it. All looks share it.
function Materials.SetScale(units: number)
	if units == unit then
		return
	end
	unit = units
	for name, material in made do
		if Materials.Looks[name].Picture then
			material:SetMaterialParameter("unit", units)
		end
	end
end

-- Dresses a part in a look. A name without a look is an error, so a misspelt file is found at once.
function Materials.Apply(part: MeshPart, name: string, color: Color3?)
	local look = Materials.Looks[name]
	assert(look, `no look named '{name}'`)
	part.Color = color or look.Color or WHITE
	part.MaterialInstance = Materials.Get(name)
	if look.Glass or look.Shader then
		part.Transparency = 0.55
	elseif look.Glow then
		part.EmissiveStrength = look.Glow
		part.EmissiveTint = part.Color
	end
	if look.Shadow == false then
		part.CastShadow = false
	end
end

return Materials
