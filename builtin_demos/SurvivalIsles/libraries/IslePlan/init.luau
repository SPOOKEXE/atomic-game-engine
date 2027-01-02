--!strict
--!native
-- Settles an island: where people would have built on this land, how their streets run and which way joins them.
--
--   local plan = IslePlan.Make(land, { Seed = 7, Towns = 3 }, IsleKit.Buildings)
--   for _, building in plan.Buildings do IsleKit.Build(building.Name, ...) end
--
-- It reads heights and gives numbers: no parts are made and nothing in the world is changed, so the same land and seed
-- give the same plan on any machine, and a test can check a hundred of them.
--
-- A site is chosen for its land: a harbour on a low sheltered shore, hamlets on level ground away from each other, the
-- lighthouse on the cape with the most sea round it, the lookout on the highest top. Streets follow the slope, lots lie
-- along them with their doors to the street, and roads take the cheapest way over the ground, which is round a hill and
-- not over it.

local IslePlan = {}

-- What `WildScout.Survey` gives.
export type Place = { X: number, Z: number, Height: number, Slope: number, Down: Vector3, Wood: number, Water: number, River: number, Inland: number }
export type Land = { Places: { Place }, Step: number, At: (number, number) -> Place?, Height: (number, number) -> number, Shore: (number, number) -> number }

export type Kind = { Kind: string, Footprint: Vector2, Door: CFrame, Weight: number, Shore: boolean? }
export type Kinds = { [string]: Kind }

-- `Turn` is in degrees about Y, as a part's. `Lit` ones have somebody in them, who lights a lamp at dusk.
-- `Length` and `Depth` are metres of the pier of a harbour, over the sea and down to its bed.
export type Building = { Name: string, X: number, Z: number, Turn: number, Seed: number, Size: Vector2, Site: string, Lit: boolean?, Length: number?, Depth: number? }
export type Road = { Points: { Vector2 }, Width: number, Wear: number }
-- `Ends` are where ways arrive: the ends of a main street, or the ground before a door.
export type Site = { Name: string, Kind: string, X: number, Z: number, Reach: number, Ends: { Vector2 }, Street: { Vector2 }? }
export type Plan = {
	Sites: { Site },
	Buildings: { Building },
	-- Without bridges: the ground knows where a finished road stops for water, see `TerrainRoad:GetBridges`.
	Roads: { Road },
	-- Where a person comes ashore, and the way they look, in degrees from -Z towards +X.
	Spawn: Vector2,
	Facing: number,
	Seed: number,
}
export type Options = {
	Seed: number,
	-- How many settlements besides the lone places, 0 to 8.
	Towns: number?,
	-- How large they are, 0 to 1.
	Size: number?,
}

-- Metres of a main street, of a side street and of a footpath.
local STREET, LANE, PATH, FOOT = 4.2, 3, 1.5, 1.1
-- The steepest ground a house is set on, and the lowest it stands over the sea.
local BUILDABLE, DRY = 0.24, 3.2
-- Metres of ground between a house and a creek: nearer than four the ground keeps the shape of the bank.
local BANK = 4.5

local HAMLETS = { "Alder", "Birch", "Curlew", "Drift", "Eider", "Fern", "Gannet", "Heron", "Ivy", "Juniper", "Kelp", "Lark", "Marten", "Otter", "Plover", "Rowan", "Sedge", "Tern" }
local ENDINGS = { "Bay", "Cross", "End", "Ford", "Green", "Hollow", "Landing", "Rest" }

-- Whether a turned box of a building is clear of another, by the gap along the four ways of their sides.
local function apart(a: Building, b: Building, gap: number): boolean
	local between = Vector2.new(b.X - a.X, b.Z - a.Z)
	for _, own in { a, b } do
		local turn = math.rad(own.Turn)
		for quarter = 0, 1 do
			local way = Vector2.new(math.cos(turn + quarter * math.pi / 2), -math.sin(turn + quarter * math.pi / 2))
			local reach = gap
			for _, box in { a, b } do
				local boxTurn = math.rad(box.Turn)
				local x, z = Vector2.new(math.cos(boxTurn), -math.sin(boxTurn)), Vector2.new(math.sin(boxTurn), math.cos(boxTurn))
				reach += math.abs(way:Dot(x)) * box.Size.X / 2 + math.abs(way:Dot(z)) * box.Size.Y / 2
			end
			if math.abs(between:Dot(way)) > reach then
				return true
			end
		end
	end
	return false
end

-- Metres from a point to the way between two others.
local function fromLine(point: Vector2, a: Vector2, b: Vector2): number
	local along = b - a
	local share = if along.Magnitude < 1e-3 then 0 else math.clamp((point - a):Dot(along) / along:Dot(along), 0, 1)
	return (a + along * share - point).Magnitude
end

local function towards(way: Vector2): number
	-- A building's door is at its own +Z, and it turns as a part does.
	return math.deg(math.atan2(way.X, way.Y))
end

function IslePlan.Make(land: Land, options: Options, kinds: Kinds): Plan
	local random = Random.new(options.Seed)
	local places, step = land.Places, land.Step
	local size = options.Size or 0.5
	local sites: { Site }, buildings: { Building }, roads: { Road } = {}, {}, {}

	-- Each place gets one draw, in the order of the grid, so that equal places are not settled in rows.
	local luck: { [Place]: number } = {}
	for _, place in places do
		luck[place] = random:NextNumber()
	end

	local function ring(place: Place, metres: number, count: number, ask: (Place?) -> number): number
		local sum = 0
		for turn = 1, count do
			local angle = turn / count * 2 * math.pi
			sum += ask(land.At(place.X + math.cos(angle) * metres, place.Z + math.sin(angle) * metres))
		end
		return sum / count
	end
	local function level(place: Place?): number
		return if place == nil or place.Height < DRY or place.Water > 0 then 1 else math.min(place.Slope, 1)
	end
	local function wet(place: Place?): number
		return if place == nil or place.Height <= 0 then 1 else 0
	end
	-- 0 on open land, and up to 1 the more of a place is under trees. People built where nobody had to clear a wood.
	local function shut(place: Place?): number
		return if place == nil or place.Height <= 0 then 0 else math.clamp((place.Wood - 0.4) / 0.12, 0, 1)
	end
	local function nearest(x: number, z: number): number
		local far = math.huge
		for _, site in sites do
			far = math.min(far, math.sqrt((site.X - x) ^ 2 + (site.Z - z) ^ 2))
		end
		return far
	end
	local function best(score: (Place) -> number?): Place?
		local found, most = nil :: Place?, -math.huge
		for _, place in places do
			local value = if place.Height > 0 then score(place) else nil
			if value ~= nil and value > most then
				found, most = place, value
			end
		end
		return found
	end

	local names = table.clone(HAMLETS)
	local function name(): string
		local first = if #names > 0 then table.remove(names, random:NextInteger(1, #names)) :: string else "Far"
		return `{first} {ENDINGS[random:NextInteger(1, #ENDINGS)]}`
	end
	local function settle(kind: string, title: string, place: Place?, reach: number): Site?
		if place == nil then
			return nil
		end
		local site: Site = { Name = title, Kind = kind, X = place.X, Z = place.Z, Reach = reach, Ends = { Vector2.new(place.X, place.Z) } }
		table.insert(sites, site)
		return site
	end

	-- Where a building may stand: level, dry, clear of streets and of what stands already.
	local function fits(new: Building, setback: number): boolean
		local x, z = Vector2.new(math.cos(math.rad(new.Turn)), -math.sin(math.rad(new.Turn))), Vector2.new(math.sin(math.rad(new.Turn)), math.cos(math.rad(new.Turn)))
		local low: number = math.huge
		local high: number = -math.huge
		local shore = kinds[new.Name].Shore == true
		for _, corner in { { -0.5, -0.5 }, { 0.5, -0.5 }, { 0.5, 0.5 }, { -0.5, 0.5 }, { 0, 0 } } do
			local at = Vector2.new(new.X, new.Z) + x * (corner[1] * new.Size.X) + z * (corner[2] * new.Size.Y)
			local height = land.Height(at.X, at.Y)
			low = math.min(low, height)
			high = math.max(high, height)
			local place = land.At(at.X, at.Y)
			if not shore and (place == nil or place.Water > 0.02 or place.River < 0.8) then
				return false
			end
		end
		if not shore and (low < DRY - 0.6 or high - low > 0.2 * new.Size.Magnitude) then
			return false
		end
		for _, other in buildings do
			if not apart(new, other, 1.5) then
				return false
			end
		end
		for _, road in roads do
			for index = 2, #road.Points do
				local from, to = road.Points[index - 1], road.Points[index]
				local metres = fromLine(Vector2.new(new.X, new.Z), from, to)
				local clear = road.Width / 2 + setback
				if metres < clear + math.min(new.Size.X, new.Size.Y) / 2 then
					return false
				elseif metres < clear + new.Size.Magnitude / 2 then
					-- Near enough for a corner of it to stand on the way.
					local parts = math.ceil((to - from).Magnitude / 1.5)
					for part = 0, parts do
						local off = from:Lerp(to, part / math.max(parts, 1)) - Vector2.new(new.X, new.Z)
						if math.abs(off:Dot(x)) < new.Size.X / 2 + clear and math.abs(off:Dot(z)) < new.Size.Y / 2 + clear then
							return false
						end
					end
				end
			end
		end
		-- A creek is narrower than the survey, so the lot itself is asked, with room for a bank.
		if not shore then
			for column = -1, 1, 0.5 do
				for row = -1, 1, 0.5 do
					local at = Vector2.new(new.X, new.Z) + x * (column * (new.Size.X / 2 + 1.5)) + z * (row * (new.Size.Y / 2 + 1.5))
					if land.Shore(at.X, at.Y) < BANK then
						return false
					end
				end
			end
		end
		return true
	end
	local function build(kind: string, x: number, z: number, turn: number, site: Site, setback: number?): boolean
		local new: Building = { Name = kind, X = x, Z = z, Turn = turn, Seed = random:NextInteger(1, 1000000), Size = kinds[kind].Footprint, Site = site.Name, Lit = false }
		if not fits(new, setback or 0.4) then
			return false
		end
		table.insert(buildings, new)
		return true
	end

	-- Leads a way round the houses it would go through: past whichever side is the shorter one.
	local function round(points: { Vector2 }, width: number): { Vector2 }
		local along: { Vector2 } = { points[1] }
		for index = 2, #points do
			local a, b = points[index - 1], points[index]
			local parts = math.max(math.ceil((b - a).Magnitude / 3), 1)
			for part = 1, parts do
				table.insert(along, a:Lerp(b, part / parts))
			end
		end
		local moved = false
		for _ = 1, 3 do
			local clean = true
			for _, building in buildings do
				local turn, middle = math.rad(building.Turn), Vector2.new(building.X, building.Z)
				local x, z = Vector2.new(math.cos(turn), -math.sin(turn)), Vector2.new(math.sin(turn), math.cos(turn))
				local half = building.Size / 2 + Vector2.new(1, 1) * (width / 2 + 0.8)
				local reach = half.Magnitude
				local function within(point: Vector2): boolean
					local off = point - middle
					return math.abs(off:Dot(x)) < half.X and math.abs(off:Dot(z)) < half.Y
				end
				local index = 2
				while index < #along do
					if (along[index] - middle).Magnitude > reach or not within(along[index]) then
						index += 1
						continue
					end
					local last = index
					while last + 1 < #along and within(along[last + 1]) do
						last += 1
					end
					local way = along[last + 1] - along[index - 1]
					local aside = if way.Magnitude > 0.01 then Vector2.new(-way.Y, way.X).Unit else x
					local pushed: { Vector2 }?, least = nil, math.huge
					for _, side in { -1, 1 } do
						local tried, most = {}, 0
						for at = index, last do
							local metres = 0
							while within(along[at] + aside * side * metres) and metres < 60 do
								metres += 0.5
							end
							most = math.max(most, metres)
							table.insert(tried, along[at] + aside * side * metres)
						end
						if most < least then
							pushed, least = tried, most
						end
					end
					for at, point in pushed :: { Vector2 } do
						along[index + at - 1] = point
					end
					clean, moved = false, true
					index = last + 1
				end
			end
			if clean then
				break
			end
			-- No corners where it gives way.
			for index = 2, #along - 1 do
				along[index] = along[index] * 0.5 + (along[index - 1] + along[index + 1]) * 0.25
			end
		end
		return if moved then along else points
	end

	-- --- settlements ---------------------------------------------------------

	-- A street from a point, some metres at a time, along the slope and never up it, until the land is too steep or wet.
	local function street(from: Vector2, way: Vector2, metres: number): { Vector2 }
		local points = { from }
		local at = from
		for _ = 1, math.floor(metres / 12) do
			local here = land.At(at.X, at.Y)
			if here ~= nil and here.Slope > 0.03 then
				local contour = Vector2.new(-here.Down.Z, here.Down.X)
				if contour:Dot(way) < 0 then
					contour = -contour
				end
				way = (way + contour * math.min(here.Slope * 1.6, 0.5)).Unit
			end
			local next = at + way * 12
			local there = land.At(next.X, next.Y)
			if there == nil or there.Height < DRY or there.Slope > 0.3 or there.Water > 0 or there.River < 0.6 then
				break
			end
			at = next
			table.insert(points, at)
		end
		return points
	end

	-- Buildings along both sides of a street, `limit` to a side, each as wide as its own lot, with doors to the street.
	local function line(points: { Vector2 }, width: number, site: Site, choose: () -> string, limit: number, once: boolean?): number
		local all, long = 0, 0
		for index = 2, #points do
			long += (points[index] - points[index - 1]).Magnitude
		end
		-- Gardens between them, so that they take the whole street.
		local garden = math.clamp(long / math.max(limit, 1) - 15, 3, 18)
		for side = -1, 1, 2 do
			local made = 0
			local cursor = random:NextNumber(2, 8)
			local index, gone = 2, 0
			while index <= #points and made < limit and not (once and all > 0) do
				local a, b = points[index - 1], points[index]
				local reach = (b - a).Magnitude
				local kind = choose()
				local lot = kinds[kind].Footprint
				local middle = cursor + lot.X / 2
				if middle > gone + reach then
					gone += reach
					index += 1
					continue
				end
				local along = (b - a).Unit
				local across = Vector2.new(-along.Y, along.X) * side
				local at = a + along * (middle - gone) + across * (width / 2 + 1.6 + lot.Y / 2 + random:NextNumber(0, 2.5))
				-- The door looks back over the street, and no builder hits the right angle.
				if build(kind, at.X, at.Y, towards(-across) + random:NextNumber(-4, 4), site, 0.5) then
					made += 1
					cursor += lot.X + garden * random:NextNumber(0.5, 1.5)
				else
					cursor += 4
				end
			end
			all += made
		end
		return all
	end

	local function picker(weights: { [string]: number }): () -> string
		local order = {}
		local sum = 0
		for kind, weight in weights do
			if kinds[kind] ~= nil then
				table.insert(order, kind)
				sum += weight
			end
		end
		table.sort(order)
		return function(): string
			local draw = random:NextNumber(0, sum)
			for _, kind in order do
				draw -= weights[kind]
				if draw <= 0 then
					return kind
				end
			end
			return order[#order]
		end
	end

	-- The way to the sea from a place, and how far it is, or nil when there is none near. A pond is no sea.
	local function toSea(from: Vector2, most: number): (Vector2?, number)
		local found, soonest = nil :: Vector2?, most
		for turn = 0, 23 do
			local angle = turn / 24 * 2 * math.pi
			local way = Vector2.new(math.cos(angle), math.sin(angle))
			for metres = 4, soonest, 4 do
				if land.Height(from.X + way.X * metres, from.Y + way.Y * metres) < 0.15 then
					local open = true
					for _, past in { 14, 30, 50, 75 } do
						open = open and land.Height(from.X + way.X * (metres + past), from.Y + way.Y * (metres + past)) < -0.2
					end
					if open then
						if metres < soonest then
							found, soonest = way, metres
						end
						break
					end
				end
			end
		end
		return found, soonest
	end

	-- What stands at the water: its front to the land, its back at the sea.
	local function shore(kind: string, near: Vector2, site: Site): boolean
		local way, metres = toSea(near, 260)
		if way == nil then
			return false
		end
		local lot = kinds[kind].Footprint
		-- A pier begins on the beach and the rest stands on it.
		local out = if kinds[kind].Kind == "pier" then lot.Y / 2 - 5 elseif kinds[kind].Kind == "sea" then 2 else -lot.Y / 2 + 7
		local at = near + way * (metres + out)
		return build(kind, at.X, at.Y, towards(-way), site, 0)
	end

	-- A pier from where the water ends, at `shoreline`, out along `way`: how many metres it has to be for boats to lie afloat
	-- at its head and to sail from there, how deep its piles go, and how good a place that is. Nil where no pier will do.
	local ROOT, WATER, LONGEST = 5, 1.6, 50 -- metres of it on the beach, of sea under a boat, and of the longest pier
	local function pierAt(shoreline: Vector2, way: Vector2): (number?, number, number)
		local across = Vector2.new(-way.Y, way.X)
		local function deep(out: number, side: number): number
			return -land.Height(shoreline.X + way.X * out + across.X * side, shoreline.Y + way.Y * out + across.Y * side)
		end
		-- It begins on sand, with level ground behind it to come from.
		local root = -deep(-ROOT, 0)
		if root < 0.25 or root > 1.7 or -deep(-ROOT - 10, 0) < 0.4 or -deep(-ROOT - 10, 0) > 4 then
			return nil, 0, 0
		end
		local long = nil :: number?
		for metres = 20, LONGEST, 2 do
			local head = metres - ROOT
			-- Once over the sea it stays there, for no pier crosses a bay.
			if (deep(head - 8, 0) < 0.25 and head - 8 > 6) or (deep(head - 7, 0) < 0.25 and head - 7 > 6) then
				return nil, 0, 0
			end
			local least = math.huge
			for side = -5, 5, 2.5 do
				for out = -4, 4, 2 do
					least = math.min(least, deep(head + out, side))
				end
			end
			if least >= WATER then
				long = metres
				break
			end
		end
		if long == nil then
			return nil, 0, 0
		end
		-- The way out, and room beside the head for one who swings at a buoy.
		local head = long - ROOT
		local score = 0
		for out = 6, 90, 6 do
			local least = math.min(deep(head + out, 0), deep(head + out, out * 0.25), deep(head + out, -out * 0.25))
			if least < 1.2 then
				if out <= 48 then
					return nil, 0, 0
				end
				score -= 0.3
			end
		end
		for _, side in { -14, 14 } do
			score -= if deep(head - 5, side) < 1.2 then 0.35 else 0
		end
		local bed = 0
		for side = -4, 4, 4 do
			bed = math.max(bed, deep(head, side))
		end
		return long, bed + 1.2, score - long / 22 - math.max(bed - 5, 0) / 4 - math.abs(root - 0.9) / 2
	end

	-- Where a pier can stand near the middle of a harbour, the best first.
	type Berth = { Shore: Vector2, Way: Vector2, Long: number, Deep: number, Score: number }
	local function moorings(middle: Vector2, contour: Vector2): { Berth }
		local berths: { Berth } = {}
		local function try(shoreline: Vector2, straight: Vector2, far: number)
			for swing = -60, 60, 15 do
				local turned = math.rad(swing)
				local way = Vector2.new(straight.X * math.cos(turned) - straight.Y * math.sin(turned), straight.X * math.sin(turned) + straight.Y * math.cos(turned))
				local long, deep, score = pierAt(shoreline, way)
				if long ~= nil then
					table.insert(berths, { Shore = shoreline, Way = way, Long = long, Deep = deep, Score = score - far / 60 - math.abs(swing) / 90 })
				end
			end
		end
		for along = -160, 160, 10 do
			local from = middle + contour * along
			local way, metres = toSea(from, 260)
			if way ~= nil then
				local shoreline = from + way * metres
				-- The way down to it is dry.
				local dry = true
				for part = 0.1, 0.9, 0.1 do
					local at = middle:Lerp(shoreline - way * 8, part)
					dry = dry and land.Height(at.X, at.Y) > 0.4
				end
				try(shoreline, way, math.abs(along) + (if dry then 0 else 90) + metres / 3)
			end
		end
		table.sort(berths, function(one: Berth, two: Berth): boolean
			return one.Score > two.Score
		end)
		return berths
	end
	local function moor(site: Site, berths: { Berth }): Building?
		for _, berth in berths do
			local half = kinds.Pier.Footprint.Y / 2
			local at = berth.Shore + berth.Way * (half - ROOT)
			if build("Pier", at.X, at.Y, towards(-berth.Way), site, 0) then
				local pier = buildings[#buildings]
				pier.Length, pier.Depth = berth.Long, math.clamp(berth.Deep, 3.5, 8.8)
				return pier
			end
		end
		return nil
	end

	local function town(kind: string, title: string, place: Place, big: number)
		local site = settle(kind, title, place, 40 + 60 * big) :: Site
		local middle = Vector2.new(place.X, place.Z)
		local contour = if place.Slope > 0.01 then Vector2.new(-place.Down.Z, place.Down.X) else Vector2.new(1, 0)
		-- The street of a harbour follows the water.
		local seaward = if kind == "harbour" then (toSea(middle, 260)) else nil
		if seaward ~= nil then
			contour = Vector2.new(-seaward.Y, seaward.X)
		end
		local metres = 45 + 95 * big
		local one, two = street(middle, contour, metres), street(middle, -contour, metres)
		local main: { Vector2 } = {}
		for index = #two, 2, -1 do
			table.insert(main, two[index])
		end
		for _, point in one do
			table.insert(main, point)
		end
		if #main >= 2 then
			table.insert(roads, { Points = main, Width = STREET, Wear = 0.5 })
			site.Ends = { main[1], main[#main] }
			site.Street = main
		end
		-- Side streets for the larger ones, one to each side.
		local lanes: { { Vector2 } } = {}
		if big > 0.45 and #main > 5 then
			for side = -1, 1, 2 do
				local from = main[random:NextInteger(3, #main - 2)]
				local lane = street(from, Vector2.new(-contour.Y, contour.X) * side, metres * 0.6)
				if #lane >= 3 then
					table.insert(roads, { Points = lane, Width = LANE, Wear = 0.55 })
					table.insert(lanes, lane)
				end
			end
		end
		-- The chapel first, or no lot is left that is large enough for it.
		if kind == "harbour" or big > 0.6 then
			line(main, STREET, site, function()
				return "Chapel"
			end, 1, true)
		end
		local mix = if kind == "harbour"
			then picker({ Cabin = 6, Smokehouse = 3, Farmhouse = 1, Croft = 1, WaterTower = 0.5 })
			else picker({ Cabin = 4, Farmhouse = 2, Barn = 2, Croft = 1.4, Smokehouse = 1, WaterTower = 0.6 })
		local wanted = math.round(4 + 14 * big)
		wanted -= line(main, STREET, site, mix, if #lanes > 0 then math.ceil(wanted * 0.36) else math.ceil(wanted / 2))
		for index, lane in lanes do
			wanted -= line(lane, LANE, site, mix, math.ceil(math.max(wanted, 0) / (2 * (#lanes + 1 - index))))
		end
		if kind == "harbour" then
			local pier = moor(site, moorings(middle, contour))
			if pier ~= nil then
				-- The way down to it.
				local angle = math.rad(pier.Turn)
				local foot = Vector2.new(pier.X, pier.Z) + Vector2.new(math.sin(angle), math.cos(angle)) * (pier.Size.Y / 2 + 1)
				table.insert(roads, { Points = round({ middle, (middle + foot) / 2, foot }, LANE), Width = LANE, Wear = 0.55 })
			end
			for index, thing in { "Boathouse", "Boathouse", "Wreck" } do
				shore(thing, middle + contour * ((index - 1) * random:NextNumber(22, 34)), site)
			end
		end
	end

	-- The harbour: low level land near a sheltered shore, with a creek if there is one.
	local towns = math.floor(options.Towns or 3)
	if towns > 0 then
		-- Metres between two places that are asked for a berth.
		local APART = 110
		local harbour = nil :: Place?
		local shallow: { Place } = {}
		while harbour == nil and #shallow < 10 do
			local place = best(function(place)
				for _, other in shallow do
					if (other.X - place.X) ^ 2 + (other.Z - place.Z) ^ 2 < APART ^ 2 then
						return nil
					end
				end
				local metres = place.Inland * step
				if metres < 40 or metres > 160 or place.Height < DRY + 0.8 or place.Height > 26 or place.Slope > BUILDABLE then
					return nil
				end
				local open = ring(place, 320, 12, function(there)
					return if there == nil or there.Height <= 0 then 1 else 0
				end)
				return 1 - 2.4 * ring(place, 45, 8, level) - 2 * ring(place, 90, 10, level) - math.abs(open - 0.3) - metres / 130 - 0.7 * ring(place, 50, 8, shut) - 0.4 * ring(place, 110, 12, shut) + 0.15 * luck[place]
			end)
			if place == nil then
				break
			end
			local middle = Vector2.new(place.X, place.Z)
			local seaward = toSea(middle, 260)
			if seaward ~= nil and #moorings(middle, Vector2.new(-seaward.Y, seaward.X)) > 0 then
				harbour = place
			end
			table.insert(shallow, place)
		end
		-- Boats do not come near to an island of flats, and people live there all the same.
		harbour = harbour or shallow[1]
		if harbour ~= nil then
			town("harbour", name(), harbour, 0.35 + 0.65 * size)
		end
	end
	for _ = 2, towns do
		local hamlet = best(function(place)
			if place.Inland * step < 90 or place.Height < DRY + 2 or place.Slope > BUILDABLE * 0.9 or place.River < 2 then
				return nil
			end
			local far = nearest(place.X, place.Z)
			if far < 330 then
				return nil
			end
			return -2.6 * ring(place, 40, 8, level) - 1.6 * ring(place, 80, 10, level) + math.min(far, 900) / 1500 - place.Height / 500 - 0.6 * ring(place, 50, 8, shut) - 0.3 * ring(place, 110, 12, shut) + 0.35 * luck[place]
		end)
		if hamlet ~= nil then
			town("hamlet", name(), hamlet, random:NextNumber(0.15, 0.4) + 0.6 * size * random:NextNumber())
		end
	end

	-- --- lone places ---------------------------------------------------------

	local function lone(kind: string, title: string, score: (Place) -> number?): Site?
		-- The best place may be too steep for its own ground, so the next ones are tried as well.
		local refused: { [Place]: boolean } = {}
		for _ = 1, 12 do
			local place = best(function(candidate)
				return if refused[candidate] or nearest(candidate.X, candidate.Z) < 170 then nil else score(candidate)
			end)
			if place == nil then
				return nil
			end
			refused[place] = true
			-- The door looks down the hill, from where the path comes.
			local down = Vector2.new(place.Down.X, place.Down.Z)
			local out = if down.Magnitude > 0.1 then down.Unit else Vector2.new(0, 1)
			local door = Vector2.new(place.X, place.Z) + out * (kinds[kind].Footprint.Y / 2 + 1.5)
			local site: Site = { Name = title, Kind = kind, X = place.X, Z = place.Z, Reach = 14, Ends = { door, door + out * 11 } }
			if build(kind, place.X, place.Z, towards(out), site) then
				table.insert(sites, site)
				return site
			end
		end
		return nil
	end
	lone("Lighthouse", "Lighthouse", function(place)
		if place.Inland > 2 + 60 / step or place.Height < DRY or place.Height > 70 or place.Slope > 0.34 then
			return nil
		end
		return ring(place, 260, 16, function(there)
			return if there == nil or there.Height <= 0 then 1 else 0
		end) + place.Height / 160 - place.Slope - 1.2 * math.max(ring(place, 45, 8, function(there)
			-- Trees as high as itself would hide it.
			return if there == nil then 0 else there.Wood
		end) - 0.35, 0)
	end)
	lone("Lookout", "Lookout", function(place)
		return if place.Slope > 0.36 then nil else place.Height - 30 * place.Slope
	end)
	lone("RadioStation", "Radio station", function(place)
		return if place.Slope > 0.2 or place.Height < 30 then nil else place.Height - 120 * place.Slope + 12 * luck[place]
	end)
	lone("Sawmill", "Sawmill", function(place)
		return if place.Slope > 0.14 or place.Wood < 0.48 or place.River < 2 or place.Height < DRY + 1
			then nil
			-- By a creek: the ground is higher over the sea than over the nearest fresh water.
			else luck[place] + (if place.Height - place.River > 4 then 1 - place.River / 20 else 0) - 3 * place.Slope
	end)
	for index = 1, 2 + math.floor(towns / 2) do
		lone("TrapperCabin", if index == 1 then "Trapper's cabin" else "Old cabin", function(place)
			return if place.Slope > 0.2 or place.Wood < 0.52 or place.Height < DRY + 2 then nil else luck[place] + math.min(nearest(place.X, place.Z), 700) / 900
		end)
	end
	for index = 1, 3 do
		lone(if index == 3 then "Croft" else "Camp", if index == 3 then "Ruined croft" else "Camp", function(place)
			return if place.Slope > 0.18 or place.Height < DRY then nil else luck[place] + math.min(nearest(place.X, place.Z), 600) / 800 + 0.2 * place.Wood
		end)
	end

	-- --- lamps ---------------------------------------------------------------

	-- Who is still there. By chances of their own, so that a plan stays as it is when these change.
	local home = Random.new(options.Seed + 7001)
	-- How likely one of a kind is lit in a settlement, and out in the land.
	local TOWN = { Cabin = 0.7, Farmhouse = 0.9, Chapel = 0.5, Boathouse = 0.5, Smokehouse = 0.15, Pier = 1 } :: { [string]: number }
	local LAND = { TrapperCabin = 0.55, RadioStation = 0.7, Camp = 0.6, Lookout = 0.5 } :: { [string]: number }
	for _, site in sites do
		local burning, dark = 0, {} :: { Building }
		local settled = site.Kind == "harbour" or site.Kind == "hamlet"
		for _, building in buildings do
			if building.Site == site.Name then
				building.Lit = home:NextNumber() < ((if settled then TOWN else LAND)[building.Name] or 0) or building.Name == "Lighthouse"
				if building.Lit then
					burning += if building.Name == "Pier" then 0 else 1
				elseif building.Name == "Cabin" or building.Name == "Farmhouse" then
					table.insert(dark, building)
				end
			end
		end
		-- No settlement is all dark.
		while settled and burning < 5 and #dark > 0 do
			(table.remove(dark, home:NextInteger(1, #dark)) :: Building).Lit = true
			burning += 1
		end
	end

	-- --- roads ---------------------------------------------------------------

	-- Grid of the survey, for the search. A road goes from place to place by the eight ways.
	local side = math.round(math.sqrt(#places))
	local worn: { [number]: boolean } = {}
	local function indexOf(x: number, z: number): number?
		local place = land.At(x, z)
		if place == nil then
			return nil
		end
		return math.round((place.Z - places[1].Z) / step) * side + math.round((place.X - places[1].X) / step) + 1
	end
	local WAYS = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 1, 1 }, { 1, -1 }, { -1, 1 }, { -1, -1 }, { 2, 1 }, { 2, -1 }, { -2, 1 }, { -2, -1 }, { 1, 2 }, { 1, -2 }, { -1, 2 }, { -1, -2 } }

	-- Nobody drives through a yard.
	local taken: { [number]: boolean } = {}
	for _, building in buildings do
		for x = -1, 1 do
			for z = -1, 1 do
				local cell = indexOf(building.X + x * step * 0.4, building.Z + z * step * 0.4)
				if cell ~= nil then
					taken[cell] = true
				end
			end
		end
	end
	for _, road in roads do
		for _, point in road.Points do
			local cell = indexOf(point.X, point.Y)
			if cell ~= nil then
				worn[cell] = true
			end
		end
	end

	-- The nearest point of a road that is there, for a new one to begin at.
	local function onto(point: Vector2): Vector2
		local near, most = point, step * 1.5
		for _, road in roads do
			for index = 2, #road.Points do
				local a, b = road.Points[index - 1], road.Points[index]
				local along = b - a
				local share = if along.Magnitude < 1e-3 then 0 else math.clamp((point - a):Dot(along) / along:Dot(along), 0, 1)
				local at = a:Lerp(b, share)
				if (at - point).Magnitude < most then
					near, most = at, (at - point).Magnitude
				end
			end
		end
		-- By the end of a street and not beside it, where the houses are.
		for _, site in sites do
			for _, finish in site.Ends do
				if (site.Kind == "harbour" or site.Kind == "hamlet") and (finish - point).Magnitude < step * 1.2 then
					near = finish
				end
			end
		end
		return near
	end

	-- The cheapest way over the land between two places. A binary heap, as there are thousands of them.
	-- `old` is what a metre of road that is there costs.
	local function way(from: number, to: number, old: number): { number }?
		local cost: { [number]: number }, before: { [number]: number }, done: { [number]: boolean } = { [from] = 0 }, {}, {}
		local heap: { { number } } = { { 0, from } }
		local target = places[to]
		while #heap > 0 do
			local top = heap[1]
			local last = table.remove(heap) :: { number }
			if #heap > 0 then
				local at = 1
				while true do
					local child = at * 2
					if child > #heap then
						break
					end
					if child < #heap and heap[child + 1][1] < heap[child][1] then
						child += 1
					end
					if heap[child][1] >= last[1] then
						break
					end
					heap[at] = heap[child]
					at = child
				end
				heap[at] = last
			end
			local here = top[2]
			if here == to then
				local path = { to }
				while path[#path] ~= from do
					table.insert(path, before[path[#path]])
				end
				return path
			end
			if done[here] then
				continue
			end
			done[here] = true
			local place = places[here]
			local column, row = (here - 1) % side, (here - 1) // side
			for _, turn in WAYS do
				local c, r = column + turn[1], row + turn[2]
				if c < 0 or r < 0 or c >= side or r >= side then
					continue
				end
				local next = r * side + c + 1
				local there = places[next]
				if done[next] or there.Height < 1.6 then
					continue
				end
				local metres = math.sqrt(turn[1] ^ 2 + turn[2] ^ 2) * step
				local climb = math.abs(there.Height - place.Height) / metres
				-- Twice the climb is four times the work, a stream wants a bridge, and a way that is there is taken.
				local price = metres * (1 + 60 * climb * climb + 2.2 * there.Slope + (if there.River < 1.2 then 5 else 0))
				if worn[next] and worn[here] then
					price *= old
				elseif taken[next] then
					price *= 7
				end
				local sum = cost[here] + price
				if cost[next] == nil or sum < cost[next] then
					cost[next], before[next] = sum, here
					local guess = sum + math.sqrt((there.X - target.X) ^ 2 + (there.Z - target.Z) ^ 2) * math.min(old, 1)
					local at = #heap + 1
					local entry = { guess, next }
					heap[at] = entry
					while at > 1 and heap[at // 2][1] > guess do
						heap[at] = heap[at // 2]
						at //= 2
					end
					heap[at] = entry
				end
			end
		end
		return nil
	end

	-- Joins each site to the ones that are joined already, the nearest first, and makes a few rounds of it.
	local joined: { Site } = {}
	local waiting = table.clone(sites)
	local function wide(site: Site): boolean
		return site.Kind == "harbour" or site.Kind == "hamlet" or site.Kind == "Sawmill"
	end
	-- Metres of road from the first site to each.
	local byRoad: { [Site]: number } = {}
	local function join(a: Site, b: Site, old: number?)
		-- By the ends that lie nearest to each other. A lone place has one, before its door.
		local town = { harbour = true, hamlet = true } :: { [string]: boolean }
		local out, into = a.Ends[1], b.Ends[1]
		local shortest = math.huge
		for index, one in a.Ends do
			for other, two in b.Ends do
				if (index == 1 or town[a.Kind]) and (other == 1 or town[b.Kind]) and (one - two).Magnitude < shortest then
					out, into, shortest = one, two, (one - two).Magnitude
				end
			end
		end
		local from, to = indexOf(out.X, out.Y), indexOf(into.X, into.Y)
		local path = if from ~= nil and to ~= nil and from ~= to then way(from :: number, to :: number, old or 0.35) else nil
		if path == nil then
			return
		end
		-- Only what is new becomes a road: runs of places without one, from road to road.
		local run: { Vector2 } = {}
		local function finish(last: boolean)
			if #run >= 1 then
				-- To the door over the ground before it, and onto a road where there is one.
				if last and not town[a.Kind] then
					run[#run] = a.Ends[2]
					table.insert(run, a.Ends[1])
				elseif #run >= 2 then
					run[#run] = if last then out else onto(run[#run])
				end
			end
			if #run >= 2 and (run[1] - run[#run]).Magnitude > 6 then
				-- The corners of the search are cut, so that a cart could take them.
				for _ = 1, 2 do
					local smooth = { run[1] }
					for index = 1, #run - 1 do
						table.insert(smooth, run[index]:Lerp(run[index + 1], 0.28))
						table.insert(smooth, run[index]:Lerp(run[index + 1], 0.72))
					end
					table.insert(smooth, run[#run])
					run = smooth
				end
				local broad = wide(a) and wide(b)
				local width = if broad then LANE + 0.4 else PATH
				table.insert(roads, { Points = round(run, width), Width = width, Wear = if broad then 0.6 else 0.8 })
			end
			run = {}
		end
		for index, cell in path do
			local place = places[cell]
			local here = Vector2.new(place.X, place.Z)
			local old = worn[cell] == true
			if #run == 0 then
				run = { if index == 1 and not town[b.Kind] then into else onto(here) }
				if index == 1 and not town[b.Kind] then
					table.insert(run, b.Ends[2])
				end
				continue
			end
			-- No way lies on the grid of a survey.
			local sway = Vector2.new(math.noise(cell * 0.37, options.Seed * 0.71), math.noise(cell * 0.53, 7.7 + options.Seed * 0.31)) * step * 0.5
			if old and worn[path[index - 1]] then
				-- Along a road that is there: the run begins anew at each of its places.
				run = { onto(here) }
			else
				table.insert(run, if old or index == #path then here else here + sway)
				if old or index == #path then
					finish(index == #path)
					if index < #path then
						run = { onto(here) }
					end
				end
			end
		end
		local metres = byRoad[b] or 0
		for index, cell in path do
			worn[cell] = true
			if index > 1 then
				local here, before = places[cell], places[path[index - 1]]
				metres += math.sqrt((here.X - before.X) ^ 2 + (here.Z - before.Z) ^ 2)
			end
		end
		byRoad[a] = byRoad[a] or metres
	end
	if #waiting > 0 then
		table.insert(joined, table.remove(waiting, 1) :: Site)
	end
	while #waiting > 0 do
		local pick, to, shortest = 1, joined[1], math.huge
		for index, site in waiting do
			for _, other in joined do
				local far = math.sqrt((site.X - other.X) ^ 2 + (site.Z - other.Z) ^ 2) * (if wide(site) then 0.5 else 1)
				if far < shortest then
					pick, to, shortest = index, other, far
				end
			end
		end
		local site = table.remove(waiting, pick) :: Site
		join(site, to)
		table.insert(joined, site)
	end
	-- A way round: the place that is farthest from the harbour by road gets a second one, over ground without a road.
	local first = sites[1]
	if #sites > 3 then
		local distant, most = nil :: Site?, 0
		for _, site in sites do
			local far = math.sqrt((site.X - first.X) ^ 2 + (site.Z - first.Z) ^ 2)
			local gone = byRoad[site] or 0
			if far > 300 and gone / far > most then
				distant, most = site, gone / far
			end
		end
		if distant ~= nil and most > 1.5 then
			join(distant, first, 1.6)
		end
	end

	-- --- footpaths -----------------------------------------------------------

	-- From each door to the nearest road, and along the beach from shed to shed: a line in the grass that feet have worn.
	local feet = Random.new(options.Seed + 5003)
	local paved = #roads
	-- `through` is where a gate stands open on the way: up to there it goes straight over its own lot.
	local function path(from: Vector2, to: Vector2, through: Vector2?)
		if (to - from).Magnitude < 3 then
			return
		end
		local start = through or from
		local along = to - start
		if along.Magnitude < 1 then
			table.insert(roads, { Points = { from, to }, Width = FOOT, Wear = 0.85 })
			return
		end
		-- Nobody builds a bridge for a footpath.
		for step = 0, along.Magnitude, 2 do
			local at = start + along.Unit * step
			if land.Shore(at.X, at.Y) < 1.5 or land.Height(at.X, at.Y) < 0.5 then
				return
			end
		end
		local across = Vector2.new(-along.Y, along.X) * feet:NextNumber(-0.09, 0.09)
		local points = round({ start, start:Lerp(to, 0.35) + across, start:Lerp(to, 0.7) + across * 0.6, to }, FOOT)
		if through ~= nil then
			table.insert(points, 1, from)
		end
		table.insert(roads, { Points = points, Width = FOOT, Wear = 0.85 })
	end
	-- The place of a road that is nearest to a point, and its way there.
	local function beside(point: Vector2): (Vector2?, number)
		local found, soonest = nil :: Vector2?, math.huge
		for index = 1, paved do
			local line = roads[index].Points
			for at = 2, #line do
				local a, b = line[at - 1], line[at]
				local way = b - a
				local share = if way.Magnitude > 0.01 then math.clamp((point - a):Dot(way) / way:Dot(way), 0, 1) else 0
				local far = (point - a:Lerp(b, share)).Magnitude
				if far < soonest then
					found, soonest = a:Lerp(b, share), far
				end
			end
		end
		return found, soonest
	end
	local function before(building: Building, metres: number): Vector2
		local angle, sill = math.rad(building.Turn), kinds[building.Name].Door.Position
		local z = sill.Z + metres
		return Vector2.new(building.X + sill.X * math.cos(angle) + z * math.sin(angle), building.Z - sill.X * math.sin(angle) + z * math.cos(angle))
	end
	for _, site in sites do
		if site.Kind ~= "harbour" and site.Kind ~= "hamlet" then
			continue
		end
		local sheds: { Vector2 } = {}
		local quay = nil :: Vector2?
		for _, building in buildings do
			if building.Site ~= site.Name or building.Name == "Croft" or building.Name == "Wreck" then
				continue
			end
			if building.Name == "Pier" then
				quay = before(building, 1)
			elseif building.Name == "Boathouse" then
				table.insert(sheds, before(building, 0.5))
			else
				-- A fence stands on the edge of the lot and opens before the door.
				local kind = kinds[building.Name]
				local gate = before(building, kind.Footprint.Y / 2 - kind.Door.Position.Z + 0.6)
				local road, far = beside(gate)
				if road ~= nil and far < 16 then
					path(before(building, -1.5), road, gate)
				end
			end
		end
		for _, shed in sheds do
			local road, far = beside(shed)
			if quay ~= nil and (quay - shed).Magnitude < 70 then
				path(shed, quay)
			end
			if road ~= nil and far > 6 and far < 60 then
				path(shed, road)
			end
		end
	end

	-- --- landing -------------------------------------------------------------

	-- Where the water ends, all along the shore: between a place of the survey on land and one in the sea beside it.
	local function shoreline(dry: Vector2, wet: Vector2): Vector2
		for _ = 1, 6 do
			local middle = dry:Lerp(wet, 0.5)
			if land.Height(middle.X, middle.Y) > 0.9 then
				dry = middle
			else
				wet = middle
			end
		end
		return dry
	end
	-- Metres that ground, grass and crowns stand over the line from an eye to what it looks at, below 0 when that is seen.
	-- `height` gives the ground: the survey for a quick answer, the land itself for a true one. Stops at `most`.
	local function hidden(eye: Vector3, aim: Vector3, height: (number, number) -> number, most: number): number
		local exact = height == land.Height
		local over = -math.huge
		local metres = (aim - eye).Magnitude
		-- Close to the eye a low bank hides a town, so there it looks at every few metres.
		local far = 4
		while far < metres - 8 do
			local at = eye:Lerp(aim, far / metres)
			local place = land.At(at.X, at.Z)
			local ground = height(at.X, at.Z)
			local plants = if place ~= nil and ground > 2 and place.Wood > 0.44 and metres - far > 20 then 13 elseif ground > 1.7 then 0.9 else 0
			over = math.max(over, ground + plants - at.Y)
			if over > most then
				return over
			end
			far += math.clamp(far * 0.3, 2.5, if exact then 5 else 14)
		end
		return over
	end
	local function rough(x: number, z: number): number
		local place = land.At(x, z)
		return if place == nil then 0 else place.Height
	end

	-- What is worth a look from the beach, how high it stands and how much it is worth.
	-- From this share of its distance on a house is seen for what it is: a hut at three hundred metres, or the lighthouse at
	-- nine hundred.
	local PLAIN = 0.0155
	type Sight = { At: Vector3, Worth: number, Near: number, Tall: number }
	local sights: { Sight } = {}
	for _, building in buildings do
		local tall = if building.Name == "Lighthouse" then 14 elseif building.Name == "Chapel" then 9 elseif building.Name == "Pier" then 2.4 else 4.5
		local worth = if building.Name == "Lighthouse" then 3.6 elseif building.Name == "Chapel" then 1.6 elseif building.Name == "Pier" then 1.6
			elseif building.Name == "Boathouse" or building.Name == "Wreck" or building.Name == "Farmhouse" then 1.2
			else 0.8
		table.insert(sights, {
			At = Vector3.new(building.X, math.max(land.Height(building.X, building.Z), 0.9) + tall * 0.7, building.Z),
			Worth = worth,
			-- Of what people live in. A wreck or a pier alone is no place to walk to.
			Tall = if building.Name == "Wreck" or building.Name == "Pier" then 0 else tall,
			-- Metres within which it is as good as it gets.
			Near = if building.Name == "Lighthouse" then 330 else 95,
		})
	end
	-- How much is seen from a place, the way in which most of it lies, and how tall the largest thing there is in the picture,
	-- as a share of its distance, and how many houses are plain to see. `slack` is metres the ground may be wrong by.
	local function outlook(at: Vector2, height: (number, number) -> number, slack: number): { number }
		local eye = Vector3.new(at.X, math.max(height(at.X, at.Y), 0.4) + 1.7, at.Y)
		local seen: { { Way: number, Worth: number, Tall: number } } = {}
		for _, sight in sights do
			local off = (sight.At - eye) * Vector3.new(1, 0, 1)
			local metres = off.Magnitude
			if metres < 30 then
				-- Nobody comes ashore on a doorstep.
				return { -1, 0, 0, 0 }
			end
			if metres < 1100 then
				local covered = hidden(eye, sight.At, height, 0.2 + slack) - slack
				if covered < 0.2 then
					table.insert(seen, { Way = math.atan2(off.X, -off.Z), Worth = sight.Worth * math.min(sight.Near / metres, 1) ^ 1.2 * math.min((0.2 - covered) / 1.4, 1), Tall = sight.Tall / metres })
				end
			end
		end
		local best, most, tallest, houses = 0, 0, 0, 0
		for turn = 0, 35 do
			local way = turn / 36 * 2 * math.pi
			local sum, tall, count = 0, 0, 0
			for _, sight in seen do
				local off = math.abs((sight.Way - way + math.pi) % (2 * math.pi) - math.pi)
				if off < 0.5 then
					tall = math.max(tall, sight.Tall)
					count += if sight.Tall > PLAIN then 1 else 0
				end
				-- The middle of the picture counts for more than its sides.
				sum += sight.Worth * math.max(1 - (off / 0.62) ^ 2, 0)
			end
			if sum > most then
				best, most, tallest, houses = way, sum, tall, count
			end
		end
		return { most, best, tallest, houses }
	end

	-- How bad the ground is to land on: banks, holes and water where what the sea has left is to lie.
	local function uneven(at: Vector2, way: number): number
		local here = land.Height(at.X, at.Y)
		local bad = 0
		for _, side in { -6, 0, 6 } do
			local last = here
			for ahead = 0, 12, 3 do
				local x = at.X + math.sin(way) * ahead + math.cos(way) * side
				local z = at.Y - math.cos(way) * ahead + math.sin(way) * side
				local there = land.Height(x, z)
				if ahead > 0 then
					bad = math.max(bad, math.abs(there - last) - 0.6)
				end
				bad = math.max(bad, there - here - 1.3, if side == 0 and ahead < 10 then 0.25 - there else 0)
				last = there
			end
		end
		return bad
	end

	local spawn, facing = Vector2.zero, 0
	type Beach = { At: Vector2, Score: number, Way: number, Base: number }
	local beaches: { Beach } = {}
	for index, place in places do
		if place.Height <= 0.6 or place.Height > 9 or place.Slope > 0.3 or place.Inland > 1 or place.Water > 0 then
			continue
		end
		-- With land behind it, so no rock in the sea.
		if ring(place, 5 * step, 12, wet) > 0.7 then
			continue
		end
		local far = nearest(place.X, place.Z)
		if #sites > 0 and far > 520 then
			continue
		end
		for _, beside in { -1, 1, -side, side } do
			local sea = places[index + beside]
			if sea ~= nil and sea.Height <= 0 and math.abs(sea.X - place.X) + math.abs(sea.Z - place.Z) < step * 1.1 then
				-- Three places on the shore between them, for one bank may hide what is in full view ten steps on.
				local along = Vector2.new(sea.Z - place.Z, place.X - sea.X) / 3
				for part = -1, 1 do
					local off = along * part
					local at = shoreline(Vector2.new(place.X, place.Z) + off, Vector2.new(sea.X, sea.Z) + off)
					if math.abs(land.Height(at.X, at.Y) - 0.9) < 0.5 and land.Shore(at.X, at.Y) > 3 then
						local seen = outlook(at, rough, 1.5)
						local base = 0.1 * luck[place] - 1.5 * place.Slope
						table.insert(beaches, { At = at, Score = seen[1] + base, Way = seen[2], Base = base })
					end
				end
				break
			end
		end
	end
	table.sort(beaches, function(one: Beach, two: Beach): boolean
		return one.Score > two.Score
	end)
	-- The best of the quick answers are looked at again over the true ground, and more of them while nothing is in view that
	-- somebody would walk towards, or only one lone house.
	local chosen: Beach? = nil
	local found = false
	for index, beach in beaches do
		if index > (if found then 64 else 600) then
			break
		end
		local seen = outlook(beach.At, land.Height, 0)
		local plain = seen[3] > PLAIN
		beach.Score, beach.Way = seen[1] + beach.Base - 2.5 * uneven(beach.At, seen[2]) + (if plain then 3 else 0) + 0.7 * math.clamp(seen[4] - 1, 0, 2), seen[2]
		if chosen == nil or beach.Score > (chosen :: Beach).Score then
			chosen = beach
			found = found or seen[4] > 1 and beach.Score > 3
		end
	end
	if chosen ~= nil then
		spawn = chosen.At
		facing = math.deg(chosen.Way)
		if chosen.Score <= 0.2 then
			-- Nothing to be seen: up the beach to the land.
			facing = math.deg(math.atan2(-spawn.X, spawn.Y))
		end
	else
		-- An island without a beach: beside its first house, or in its middle.
		local first = sites[1]
		spawn = if first ~= nil then first.Ends[#first.Ends] else Vector2.zero
	end
	return { Sites = sites, Buildings = buildings, Roads = roads, Spawn = spawn, Facing = facing, Seed = options.Seed }
end

return IslePlan
