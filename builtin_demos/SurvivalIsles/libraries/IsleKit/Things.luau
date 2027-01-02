--!strict
-- What stands in rooms and yards: which things stop a body, and where something may be found in them.

local Place = require(script.Parent.Place)

export type Options = {
	Color: Color3?,
	Looks: { [string]: string }?,
	Stretch: Vector3?,
	Far: number?,
	Empty: boolean?, -- nothing to find here
	Sink: number?, -- how deep it stands in the land
}

type Fact = {
	Box: (Vector3 | boolean)?, -- true for its own bounds, or a smaller box that stands on the ground
	Loot: string?,
	High: number?, -- of the place where found things lie, else its top
	Front: number?, -- how far before it they lie, for things that are shut
	Far: number?,
	Lamp: string?, -- what kind of light burns in it
	Flame: Vector3?, -- where
}

local FACTS: { [string]: Fact } = {
	["prop/crate"] = { Box = true, Loot = "crate" },
	["prop/crate_open"] = { Box = true, Loot = "crate", High = 0.06 },
	["prop/crate_small"] = { Box = true, Loot = "crate", Far = 90 },
	["prop/chest"] = { Box = true, Loot = "chest" },
	["prop/barrel"] = { Box = true, Loot = "barrel" },
	["prop/drum"] = { Box = true, Loot = "drum" },
	["prop/bucket"] = { Far = 70 },
	["prop/sacks"] = { Loot = "sacks", Far = 90 },
	["prop/woodpile"] = { Box = true, Loot = "woodpile" },
	["prop/logs"] = { Box = true },
	["prop/planks"] = { Box = true },
	["prop/choppingblock"] = { Box = Vector3.new(0.5, 0.45, 0.5), Loot = "axe", High = 0.5 },
	["prop/table"] = { Box = true, Loot = "table" },
	["prop/workbench"] = { Box = Vector3.new(1.9, 0.9, 0.66), Loot = "workbench", High = 0.92 },
	["prop/bench"] = { Box = true, Far = 90 },
	["prop/chair"] = { Far = 70 },
	["prop/bed"] = { Box = Vector3.new(0.94, 0.5, 1.96), Loot = "bed", High = 0.55 },
	["prop/shelf"] = { Box = true, Loot = "shelf", High = 0.15 },
	["prop/cupboard"] = { Box = true, Loot = "cupboard", High = 0.02, Front = 0.45 },
	["prop/stove"] = { Box = Vector3.new(0.64, 0.9, 0.56), Loot = "stove", High = 0.8 },
	["prop/lantern"] = { Far = 60, Lamp = "table", Flame = Vector3.new(0, 0.126, 0) },
	["prop/lantern_post"] = { Box = Vector3.new(0.16, 2.3, 0.16), Lamp = "post", Flame = Vector3.new(0, 1.876, 0.52) },
	["prop/pew"] = { Box = true },
	["prop/altar"] = { Box = Vector3.new(1.6, 1, 0.8), Loot = "altar", High = 1.0 },
	["prop/radio"] = { Box = Vector3.new(1.8, 0.8, 0.76), Loot = "radio", High = 0.8 },
	["shore/rowboat"] = { Box = Vector3.new(1.4, 0.7, 4), Loot = "boat", High = 0.3 },
	["shore/hull"] = { Box = Vector3.new(1.5, 0.7, 4.4) },
	["shore/smack"] = { Box = Vector3.new(2.3, 1.1, 7), Loot = "boat", High = 1.1 },
	["shore/oars"] = { Far = 70 },
	["shore/pot"] = { Far = 90 },
	["shore/pots"] = { Box = true, Loot = "pots" },
	["shore/net_pile"] = { Loot = "nets", High = 0.45 },
	["shore/net_hung"] = { Box = Vector3.new(3.4, 1.9, 0.12) },
	["shore/buoy"] = { Far = 90 },
	["shore/buoys"] = { Far = 90 },
	["shore/rope"] = { Loot = "rope", Far = 70 },
	["shore/rack"] = { Box = Vector3.new(3.1, 2, 0.5) },
	["strand/crate_broken"] = { Loot = "crate", High = 0.2 },
	["strand/drift_tree"] = { Box = Vector3.new(5, 0.42, 0.5) },
	["strand/drift_log"] = { Box = Vector3.new(3.2, 0.3, 0.34) },
	["strand/drift_branch"] = { Far = 160 },
	["strand/plank"] = { Far = 90 },
	["strand/sticks"] = { Far = 90 },
	["strand/wrack_a"] = { Far = 110 },
	["strand/wrack_b"] = { Far = 110 },
	["strand/cobbles_a"] = { Far = 130 },
	["strand/cobbles_b"] = { Far = 130 },
	["strand/pebbles_a"] = { Far = 50 },
	["strand/pebbles_b"] = { Far = 50 },
	["rock/boulder_1"] = { Far = 480 },
	["rock/boulder_2"] = { Box = Vector3.new(1.5, 0.9, 1), Far = 480 },
	["rock/boulder_3"] = { Box = Vector3.new(2, 1.3, 1.8), Far = 480 },
	["rock/boulder_4"] = { Box = Vector3.new(2.6, 1.3, 1.9), Far = 480 },
	["rock/boulder_5"] = { Box = Vector3.new(1.5, 1.5, 1.2), Far = 480 },
	["yard/well"] = { Box = Vector3.new(1.7, 0.95, 1.7), Loot = "well", High = 1.0 },
	["yard/cart"] = { Box = Vector3.new(1.4, 1, 1.9), Loot = "cart", High = 0.95 },
	["yard/haystack"] = { Box = Vector3.new(2.3, 2.3, 2.3) },
	["yard/bale"] = { Box = true },
	["yard/trough"] = { Box = true },
	["yard/hutch"] = { Box = true, Loot = "hutch", High = 0.6 },
	["yard/wheel"] = { Far = 90 },
	["camp/bedroll"] = { Loot = "bed", High = 0.2, Far = 90 },
	["camp/fire"] = { Loot = "fire", High = 0.1, Lamp = "fire", Flame = Vector3.new(0, 0.22, 0) },
	["chimney/hearth"] = { Box = Vector3.new(1.6, 1.3, 0.7), Loot = "hearth", High = 1.33 },
	["mill/saw"] = { Box = Vector3.new(0.92, 0.9, 3), Loot = "workbench" },
	["mill/engine"] = { Box = true },
	["grave/round"] = { Box = true },
	["grave/plain"] = { Box = true },
	["grave/cross"] = { Box = true },
	["fence/dyke_a"] = { Box = Vector3.new(2, 1.3, 0.6) },
	["fence/dyke_b"] = { Box = Vector3.new(2, 1.3, 0.6) },
	["fence/dyke_end"] = { Box = Vector3.new(2, 1.3, 0.6) },
	["fence/dyke_corner"] = { Box = Vector3.new(0.76, 1.35, 0.76) },
	["fence/dyke_broken"] = { Box = Vector3.new(2, 0.5, 0.6) },
	["fence/rail_a"] = { Box = Vector3.new(2, 1.1, 0.14) },
	["fence/rail_b"] = { Box = Vector3.new(2, 1.1, 0.14) },
	["fence/picket"] = { Box = Vector3.new(2, 1, 0.1) },
	["fence/wire"] = { Box = Vector3.new(2, 1, 0.1) },
}

local NOTHING: Fact = {}

local Things = {}

-- Puts a list in an order of the seed's own.
function Things.Shuffle<T>(random: Random, list: { T })
	for last = #list, 2, -1 do
		local other = random:NextInteger(1, last)
		list[last], list[other] = list[other], list[last]
	end
end

-- A thing is either low enough to step on or high enough to stop the whole round of the body. Between the two a walker
-- would stand half on its edge, or lean so far over it that no floor is found under the feet.
local function clear(high: number): number
	return if high > 0.45 and high < 1.1 then 1.1 else high
end

-- What is under a foot on top of a thing, where that is not wood.
local function under(asset: string): string?
	return if asset:find("^grave/") or asset:find("^rock/") or asset:find("^fence/dyke") or asset == "chimney/hearth" or asset == "yard/well" then "Stone" else nil
end

-- Puts a thing at a frame of the building's own, with its collider and its loot mark.
function Things.Put(set: Place.Set, asset: string, at: CFrame, options: Options?)
	local fact: Fact = FACTS[asset] or NOTHING
	local chosen: Options = options or {}
	Place.Piece(set, asset, at, { Color = chosen.Color, Looks = chosen.Looks, Stretch = chosen.Stretch, Far = chosen.Far or fact.Far })
	local middle, size = Place.Bounds(asset)
	local stretch = chosen.Stretch or Vector3.one
	if fact.Box == true then
		local low, high = (middle.Y - size.Y / 2) * stretch.Y, clear((middle.Y + size.Y / 2) * stretch.Y)
		Place.Collider(set, at * CFrame.new(middle.X * stretch.X, (low + high) / 2, middle.Z * stretch.Z), Vector3.new(size.X * stretch.X, high - low, size.Z * stretch.Z), "Thing", under(asset))
	elseif typeof(fact.Box) == "Vector3" then
		local box = Vector3.new(fact.Box.X * stretch.X, clear(fact.Box.Y * stretch.Y), fact.Box.Z * stretch.Z)
		Place.Collider(set, at * CFrame.new(middle.X * stretch.X, box.Y / 2, if asset == "prop/choppingblock" then 0 else middle.Z * stretch.Z), box, "Thing", under(asset))
	end
	if fact.Lamp and fact.Flame then
		Place.Lamp(set, at * CFrame.new(fact.Flame * stretch), fact.Lamp)
	end
	local loot = fact.Loot
	if loot ~= nil and not chosen.Empty then
		Place.Loot(set, at * CFrame.new(0, (fact.High or middle.Y + size.Y / 2) * stretch.Y, fact.Front or 0), loot)
	end
end

-- Stands a thing on the land, turned by `turn` about its height.
function Things.Stand(set: Place.Set, asset: string, x: number, z: number, turn: number, options: Options?)
	local y = Place.Land(set, x, z) - (if options and options.Sink then options.Sink else 0)
	Things.Put(set, asset, CFrame.new(x, y, z) * CFrame.Angles(0, turn, 0), options)
end

-- A row of two metre pieces from one place to another, each at the height of the land there. `choose` names the piece of a
-- bay, or nothing for a gap. `color` is that of its paint.
function Things.Row(set: Place.Set, from: Vector2, to: Vector2, choose: (bay: number, count: number) -> string?, color: Color3?)
	local way = to - from
	local count = math.max(1, math.round(way.Magnitude / 2))
	local fit = way.Magnitude / count / 2
	local turn = math.atan2(-way.Y, way.X)
	for bay = 1, count do
		local asset = choose(bay, count)
		if asset then
			local a, b, middle = from + way * ((bay - 1) / count), from + way * (bay / count), from + way * ((bay - 0.5) / count)
			local rise = Place.Land(set, b.X, b.Y) - Place.Land(set, a.X, a.Y)
			local high = (Place.Land(set, b.X, b.Y) + Place.Land(set, a.X, a.Y)) / 2
			Things.Put(set, asset, CFrame.new(middle.X, high, middle.Y) * CFrame.Angles(0, turn, 0) * CFrame.Angles(0, 0, math.atan2(rise, fit * 2)), {
				Stretch = Vector3.new(fit, 1, 1), Color = color,
			})
		end
	end
end

return Things
