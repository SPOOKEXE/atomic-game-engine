--!strict
-- Things to hold and things to find, for a hand, a belt or a shelf. Nothing here collides.

local Materials = require(script.Parent.Materials)
local Place = require(script.Parent.Place)

type Tool = {
	Asset: string,
	Looks: { [string]: string }?,
	Light: number?, -- metres its flame reaches
}

local HELD: { [string]: string } = { Bark = "BarkHeld", Endgrain = "EndgrainHeld" }

local TOOLS: { [string]: Tool } = {
	Axe = { Asset = "tool/axe", Looks = HELD },
	Lantern = { Asset = "tool/lantern", Looks = { Rope = "Cord" }, Light = 9 },
	Tin = { Asset = "tool/tin" },
	Bottle = { Asset = "tool/bottle" },
	Sack = { Asset = "tool/sack" },
	["Rope coil"] = { Asset = "tool/rope" },
	Matches = { Asset = "tool/matches" },
	Log = { Asset = "tool/log", Looks = HELD },
	Firewood = { Asset = "tool/firewood", Looks = HELD },
}

-- Short names, which `Names` leaves out.
local ALSO: { [string]: string } = { Rope = "Rope coil" }

local Tools = {}

Tools.Names = {} :: { string }
for name in TOOLS do
	table.insert(Tools.Names, name)
end
table.sort(Tools.Names)

-- Makes the thing `name` at the world's origin. `model:PivotTo(frame)` puts it where it belongs: the pivot of "Axe" and
-- "Lantern" is where the hand holds them, with +Y up and the edge of the axe to -Z, and the others stand on theirs.
function Tools.Make(name: string, parent: Instance?, scale: number?): Model
	local tool = TOOLS[ALSO[name] or name]
	assert(tool, `IsleKit has no tool named '{name}'`)
	local set = Place.New(name, CFrame.identity, scale or 1)
	local parts = Place.Piece(set, tool.Asset, CFrame.identity, { Looks = tool.Looks })
	for _, part in parts do
		part.Parent = set.Model
	end
	for _, group in set.Groups do
		group:Destroy()
	end
	set.Anchor:Destroy()
	local flame = parts.Glow
	if tool.Light and flame then
		local light = Instance.new("PointLight")
		light.Range, light.Brightness, light.Color = tool.Light * set.Scale, 1.6, Materials.Flame
		light.Parent = flame
	end
	if parent then
		set.Model.Parent = parent
	end
	return set.Model
end

return Tools
