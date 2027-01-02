--!strict
-- The buildings of an abandoned fishing island, put together from modelled pieces by rules. A seed changes bays, storeys,
-- roofs, porches, colours, decay, furniture and yards, and the same seed gives the same building.
--
--     local house = IsleKit.Build("Farmhouse", CFrame.new(20, 4, -8), 7, workspace)
--     local pier = IsleKit.Build("Pier", CFrame.new(0, 1.2, 30), 3, workspace, { Length = 18, Depth = 4 })
--
-- A frame stands on the land in the middle of the building's lot. The way in is at its +Z side, and `Shore` buildings have
-- the water at -Z. Everything is in metres; `Scale` says how many world units one metre takes.

local Kinds = require(script.Kinds)
local Materials = require(script.Materials)
local Place = require(script.Place)
local Tools = require(script.Tools)

export type Building = {
	Kind: string,
	Footprint: Vector2, -- metres along X and Z
	Door: CFrame, -- in metres in the building's frame, on the land; it looks out
	Weight: number,
	Shore: boolean?,
	Body: Rect, -- what of the lot has to be level: the house without its yard
}

export type Options = {
	Scale: number?, -- world units a metre, 1 by default
	Yield: (() -> ())?, -- called between small batches of parts; `task.wait` spreads a building over frames
	Decay: number?, -- 0 kept up to 1 falling in; the seed chooses by default
	Color: Color3?, -- of the walls, where they are painted
	Length: number?, -- metres, for "Pier" and "Bridge"
	Depth: number?, -- metres from their deck down to the bed or the floor of the gap
	Ground: ((Vector3) -> number)?, -- the height of the land under a place of the world: footings, steps and yards follow it
	Yard: boolean?, -- what stands outdoors, true by default
	Interior: boolean?, -- furniture, true by default
	Adrift: boolean?, -- boats in the water are marked and not made, for `IsleBoats` to rock them, which knows metres only. Without it they lie still
	Lit: boolean?, -- somebody is in: a lantern hangs by the door, and its `Lamp` marks say where light belongs. A lighthouse is lit by default, all others are not
}

local IsleKit = {}

IsleKit.Buildings = {} :: { [string]: Building }
for name, kind in Kinds do
	local half = kind.Footprint / 2
	IsleKit.Buildings[name] = { Kind = kind.Kind, Footprint = kind.Footprint, Door = kind.Door, Weight = kind.Weight, Shore = kind.Shore, Body = kind.Body or Rect.new(-half.X, -half.Y, half.X, half.Y) }
end

-- Makes the building `name` at `frame` into `parent` and answers its model. Its `Anchor` holds an attachment named "Loot"
-- with an attribute `Loot` for each place where something may be found, and one
-- named "Lamp" with an attribute `Lamp` for each light that may burn.
function IsleKit.Build(name: string, frame: CFrame, seed: number, parent: Instance?, options: Options?): Model
	local kind = Kinds[name]
	assert(kind, `IsleKit has no building named '{name}'`)
	local chosen: Options = options or {}
	local scale = chosen.Scale or 1
	local random = Random.new(seed)
	local set = Place.New(name, frame, scale, chosen.Yield)
	local ground = chosen.Ground
	if ground then
		-- The land in the building's own metres. Only an upright frame can stand on land.
		set.Ground = function(x: number, z: number): number
			local at = frame:PointToWorldSpace(Vector3.new(x * scale, 0, z * scale))
			return (ground(at) - frame.Y) / scale
		end
	end
	set.Lit = if chosen.Lit == nil then name == "Lighthouse" else chosen.Lit
	set.Adrift = chosen.Adrift == true
	-- The lamps of houses are out until somebody lights them.
	set.Looks.Glow = "GlowOut"
	-- Always drawn, so an option does not change what else the seed gives.
	local decay = random:NextNumber(0.2, 0.75)
	kind.Make({
		Set = set,
		Random = random,
		Decay = math.clamp(chosen.Decay or decay, 0, 1),
		Coat = chosen.Color,
		Length = chosen.Length,
		Depth = chosen.Depth,
		Yard = chosen.Yard ~= false,
		Interior = chosen.Interior ~= false,
	})
	local model = set.Model
	model:SetAttribute("Building", name)
	model:SetAttribute("Seed", seed)
	model:SetAttribute("Lit", set.Lit)
	model:SetAttribute("Parts", set.Parts)
	model:SetAttribute("Colliders", set.Colliders)
	model:SetAttribute("Triangles", set.Triangles)
	if parent then
		model.Parent = parent
	end
	return model
end

-- What `IsleKit.Tool` can make.
IsleKit.Tools = Tools.Names

-- Makes a thing to hold or to find into `parent`. Move it with `model:PivotTo(frame)`: "Axe" and "Lantern" have their pivot
-- where the hand holds them, the others where they stand. It looks only and never collides. `scale` as in `Options`.
function IsleKit.Tool(name: string, parent: Instance?, scale: number?): Model
	return Tools.Make(name, parent, scale)
end

-- Makes every material ahead of time, so the first building does not wait for its pictures.
function IsleKit.Preload()
	for look in Materials.Looks do
		Materials.Get(look)
	end
end

return IsleKit
