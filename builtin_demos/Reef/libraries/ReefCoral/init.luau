--!native
--!strict
--!optimize 2
-- All that grows on the reef: which kind stands where, how large, and of what colour. In `ReefForms`, `Stony` and
-- `Tender` make the meshes, `Kinds` says what each kind likes, `Looks` how it looks and moves.
--
-- Large ones are planted first and the rest fills in between, as patches of one kind that run into each other. How
-- fine a mesh is depends on how near the camera of the shot comes. It changes at a cut and never within a shot.
-- `Beds` holds them all as points of a few instance groups, so thousands cost no more than their triangles.

local Beds = require(script.Beds)
local Kinds = require(script.Parent.ReefForms.Kinds)
local Looks = require(script.Parent.ReefForms.Looks)
local Tender = require(script.Parent.ReefForms.Tender)
local Ground = require(script.Parent.ReefBed.Ground)
local Grown = require(script.Parent.ReefBed.Grown)
local Mesh = require(script.Parent.ReefKit.Mesh)
local Paths = require(script.Parent.ReefBeasts.Paths)
local Shots = require(script.Parent.ReefShow.Shots)

local Coral = {
	-- The middle of the big anemone's top, with its up. `Build` puts it on the rock.
	Anemone = CFrame.new(5.8, -11.45, 1.2),
}

type Kind = Kinds.Kind
type Place = Kinds.Place

local Chance = Mesh.Chance
local v3 = Vector3.new
local noise = math.noise

-- Where the film's eye goes, a place for every third of a second, and what must stay free besides.
type Eye = { At: Vector3, Way: Vector3, Cone: number, Shot: number }
local eyes: { Eye } = {}
-- One for each second, for what only wants to know how near they come.
local glances: { Eye } = {}
-- Those that pass within reach of a cell of this many metres.
local WATCHED = 3
local passing: { [Vector3]: { Eye } } = {}
type Free = { From: Vector3, To: Vector3, Reach: number }
-- By the cells that a lane comes near to.
local lanes: { [Vector3]: { Free } } = {}

local function Clear(from: Vector3, to: Vector3, reach: number)
	-- The widest coral reaches this much further.
	local most = v3(1, 1, 1) * (reach + 1.1)
	local low, high = ((from:Min(to) - most) / WATCHED):Floor(), ((from:Max(to) + most) / WATCHED):Floor()
	local free: Free = { From = from, To = to, Reach = reach }
	for x = low.X, high.X do
		for y = low.Y, high.Y do
			for z = low.Z, high.Z do
				local cell = v3(x, y, z)
				local list = lanes[cell] or {}
				table.insert(list, free)
				lanes[cell] = list
			end
		end
	end
end

-- What swims near corals, and the metres it needs to each side.
local SWIMMERS = { Turtle = 1.05, Ray = 0.75, Shark1 = 0.6 }

local function Watch()
	table.clear(eyes)
	table.clear(glances)
	table.clear(passing)
	for step = 0, math.floor(Shots.Length * 3) - 1 do
		local view = Shots.View(step / 3)
		local at = view.Frame.Position
		local eye = { At = at, Way = view.Frame.LookVector, Cone = math.cos(math.rad(view.Fov * 0.5 * 1.95 + 8)), Shot = Shots.At(step / 3) }
		table.insert(eyes, eye)
		if step % 3 == 0 then
			table.insert(glances, eye)
		end
		for x = -1, 1 do
			for y = -1, 1 do
				for z = -1, 1 do
					local cell = v3(math.floor(at.X / WATCHED) + x, math.floor(at.Y / WATCHED) + y, math.floor(at.Z / WATCHED) + z)
					local list = passing[cell] or {}
					table.insert(list, eye)
					passing[cell] = list
				end
			end
		end
	end
	table.clear(lanes)
	for _, way in Paths.Ways do
		local reach = SWIMMERS[way.Name]
		if reach then
			local start, seconds = Shots.Named(way.Shot)
			local last: Vector3? = nil
			for second = 0, seconds do
				local frame = Paths.Place(way.Name, start + math.min(second, seconds - 0.01))
				local here = if frame then frame.Position else last
				if last and here then
					Clear(last, here, reach)
				end
				last = here
			end
		end
	end
	local start, seconds = Shots.Named("Anemone")
	for step = 0, 4 do
		local frame = Shots.View(start + seconds * step / 4.01).Frame
		Clear(frame.Position, frame.Position + frame.LookVector * 1.05, 0.12)
	end
end

local function Along(free: Free, at: Vector3): number
	local way = free.To - free.From
	local t = math.clamp((at - free.From):Dot(way) / math.max(way:Dot(way), 1e-6), 0, 1)
	return (at - free.From - way * t).Magnitude
end

-- Whether something this wide and tall stands in the way of a camera.
local function Bars(at: Vector3, up: Vector3, wide: number, tall: number): boolean
	local low, high = at + up * math.min(wide, tall * 0.5), at + up * math.max(tall - wide * 0.5, tall * 0.5)
	local cell = (at / WATCHED):Floor()
	for _, eye in passing[cell] or {} :: { Eye } do
		-- The rock itself comes this near in places, and a crust on it may too.
		local reach = if tall < 0.13 then 0.5 + wide * 0.4 else 0.92 + wide
		if (eye.At - low).Magnitude < reach or (eye.At - high).Magnitude < reach then
			return true
		end
	end
	for _, free in lanes[cell] or {} :: { Free } do
		-- Low crusts are no more in the way than the rock that they lie on.
		local reach = if tall < 0.13 then free.Reach * 0.5 else free.Reach + wide
		if Along(free, low) < reach or Along(free, high) < reach then
			return true
		end
	end
	return false
end

-- Metres to the nearest eye that has this place in its picture, of the whole film. `nears`, if given, gets the same
-- for every shot. A place that is never seen is 99 away, and so is one on the far side of its rock, which `normal`
-- tells: what no shot sees is not planted, so a camera of your own finds bare rock behind the heads.
local AWAY = 0.5
local function Nearness(at: Vector3, normal: Vector3, nears: { number }?): number
	local near = 99
	for _, eye in glances do
		local way = at - eye.At
		local far = way.Magnitude
		if (nears or far < near) and (far < 1.5 or way:Dot(eye.Way) > far * eye.Cone and way:Dot(normal) < far * AWAY) then
			near = math.min(near, far)
			if nears then
				nears[eye.Shot] = math.min(nears[eye.Shot], far)
			end
		end
	end
	return near
end

-- 0 to 3 for how fine a mesh has to be, this far from the eye and this large. `fine` is the kind's own.
local function LevelAt(near: number, size: number, fine: number): number
	near /= math.clamp(size, 0.25, 1.5) ^ 0.7
	return if near < 3.8 * fine then 0 elseif near < 8.5 * fine then 1 elseif near < 16 then 2 else 3
end

type Taken = { At: Vector3, Reach: number }
local cells: { [Vector3]: { Taken } } = {}
local CELL = 1.3

local function CellOf(at: Vector3): Vector3
	return v3(math.floor(at.X / CELL), math.floor(at.Y / CELL), math.floor(at.Z / CELL))
end

local function Crowded(at: Vector3, reach: number): boolean
	local cell = CellOf(at)
	for x = -1, 1 do
		for y = -1, 1 do
			for z = -1, 1 do
				for _, other in cells[cell + v3(x, y, z)] or {} :: { Taken } do
					if (other.At - at).Magnitude < other.Reach + reach then
						return true
					end
				end
			end
		end
	end
	return false
end

local function Take(at: Vector3, reach: number)
	local cell = CellOf(at)
	local list = cells[cell]
	if list == nil then
		list = {}
		cells[cell] = list
	end
	table.insert(list, { At = at, Reach = reach })
end

type Stage = { Root: Instance, Bed: any?, Pause: () -> () }

local ladders: { [string]: { Mesh.Shape } } = {}
local looks: Looks.Set = {}
local pause: () -> () = nil :: any

-- The meshes of one colony from the finest to the coarsest. A part stretches a mesh to its size, so all of them
-- need the same bounds.
local LEVELS = 4

-- A small one of a kind has the meshes of the large one.
local function Family(kind: Kind): string
	return (string.gsub(kind.Name, "^Small", ""))
end

local function LadderOf(kind: Kind, seed: number): { Mesh.Shape }
	local name = `{Family(kind)} {seed}`
	local ladder = ladders[name]
	if ladder == nil then
		ladder = {}
		local builders: { Mesh.Builder } = {}
		local low, high = Vector3.one * math.huge, Vector3.one * -math.huge
		for level = 1, LEVELS do
			local b = kind.Make(seed, level - 1)
			builders[level] = b
			low, high = low:Min(b.Low), high:Max(b.High)
		end
		local reach = Vector3.one * (kind.Reach or 0)
		local least, most = low :: Vector3 - reach, high :: Vector3 + reach
		for level, b in builders do
			Mesh.Point(b, least, Vector3.yAxis)
			Mesh.Point(b, most, Vector3.yAxis)
			ladder[level] = Mesh.Finish(b, `Reef{name} {level}`, kind.Smooth)
		end
		ladders[name] = ladder
		pause()
	end
	return ladder
end

-- A colour of the kind, that a whole patch shares, a little off for every colony.
local function Tint(kind: Kind, at: Vector3, index: number, own: Color3?): Color3
	local count = #kind.Colours
	local patch = noise(at.X * 0.16 + count, at.Y * 0.2, at.Z * 0.16 + #kind.Name) * 1.6 + 0.5 + 0.35 * (Chance(index, 3, 41) - 0.5)
	local colour = own or kind.Colours[math.clamp(math.floor(patch * count) + 1, 1, count)]
	local hue, full, bright = colour:ToHSV()
	return Color3.fromHSV(
		(hue + 0.03 * (Chance(index, 4, 41) - 0.5)) % 1,
		math.clamp(full * (0.68 + 0.3 * Chance(index, 5, 41)), 0, 1),
		math.clamp(bright * (0.85 + 0.27 * Chance(index, 6, 41)), 0, 1)
	)
end

local function Stand(kind: Kind, at: Vector3, normal: Vector3, turn: number): CFrame
	local up = normal * kind.Out + Vector3.yAxis * kind.Rise
	if kind.Flat then
		-- Across the current, and hanging down where the rock does.
		if normal.Y < -0.3 then
			up = normal
		end
		up = v3(up.X, up.Y, up.Z * 0.25).Unit
		local face = v3(math.sin((turn - 0.5) * 1.1), 0, math.cos((turn - 0.5) * 1.1))
		local right = up:Cross(face).Unit
		return CFrame.fromMatrix(at, right, up)
	end
	up = up.Unit
	local side = up:Cross(if math.abs(up.X) < 0.9 then Vector3.xAxis else Vector3.zAxis).Unit
	return CFrame.fromMatrix(at, side, up) * CFrame.Angles(0, turn * math.pi * 2, 0)
end

local function Plant(kind: Kind, frame: CFrame, normal: Vector3, size: number, index: number, colour: Color3?)
	local at = frame.Position
	local nears = table.create(Shots.Count, 99)
	local nearest = Nearness(at, normal, nears)
	local large = size * math.max(kind.Wide, kind.Tall * 0.6) * 1.6
	local fine = kind.Fine or 1
	local levels = table.create(Shots.Count, 0)
	-- Backwards and twice round: what a shot does not see is as the next one wants it, so that few change at a cut.
	local wanted = LEVELS - 1
	for step = 2 * Shots.Count, 1, -1 do
		local shot = (step - 1) % Shots.Count + 1
		if nears[shot] < 99 then
			wanted = LevelAt(nears[shot], large, fine)
		end
		levels[shot] = wanted
	end
	local seed = index % kind.Seeds + 1
	-- The dark between small ones is in their points already.
	local finest = LevelAt(nearest, large, fine)
	local shade = if finest == 0 then size * kind.Tall > 0.1 elseif finest == 1 then size * kind.Tall > 0.24 else size * kind.Wide > 0.55 and size * kind.Tall > 0.12
	local ladder = LadderOf(kind, seed)
	local scale = v3(size, size * (kind.Squash or 1), size)
	-- What is lower than this lies within the room that fish leave to the rock.
	if scale.Y * kind.Tall > 0.14 then
		Grown.Add(frame, ladder[1].Low * scale, ladder[1].High * scale)
	end
	Beds.Add(
		Family(kind),
		seed,
		ladder,
		looks[kind.Skin],
		{
			Frame = frame,
			Scale = scale,
			Colour = Tint(kind, at, index, colour),
			Shade = shade,
			Levels = levels,
		}
	)
end

-- The kind that a place suits best, where each kind has patches of its own.
local function Best(kinds: { Kind }, place: Place, index: number): (Kind?, number)
	local best: Kind?, most = nil, 0.03
	for order, kind in kinds do
		local likes = kind.Likes(place)
		if likes > 0.02 then
			local at = place.At
			local patch = noise(at.X * 0.24 + order * 17.3, at.Y * 0.3 + order * 5.1, at.Z * 0.24 - order * 9.7)
			likes *= math.exp(patch * 2.6 + 0.7 * (Chance(index, order, 51) - 0.5))
			if likes > most then
				best, most = kind, likes
			end
		end
	end
	return best, most
end

local function SizeOf(kind: Kind, index: number): number
	return kind.Size[1] + (kind.Size[2] - kind.Size[1]) * Chance(index, 9, 52) ^ 1.5
end

local function Settle(places: { Place }, kinds: { Kind }, seed: number, share: number, room: number, seen: number)
	local least = math.huge
	for _, kind in kinds do
		least = math.min(least, kind.Wide * kind.Size[1] * room)
	end
	for index, place in places do
		local key = index + seed * 20011
		-- `least` is the room that the smallest one here takes.
		if Chance(key, 1, 53) > share or Crowded(place.At, least) then
			continue
		end
		-- Behind so much water nobody would miss it.
		local near = Nearness(place.At, place.Normal)
		if near > seen then
			continue
		end
		local kind = Best(kinds, place, key)
		if kind == nil then
			continue
		end
		local size = SizeOf(kind, key)
		local wide = kind.Wide * size
		if Crowded(place.At, wide * room) then
			-- A smaller one may still have room.
			size = kind.Size[1]
			wide = kind.Wide * size
			if Crowded(place.At, wide * room) then
				continue
			end
		end
		local frame = Stand(kind, place.At - place.Normal * (if kind.Squash then 0.1 else 0.05) * size, place.Normal, Chance(key, 2, 53))
		if Bars(place.At, frame.UpVector, wide, kind.Tall * size) then
			continue
		end
		Take(place.At, wide * room)
		Plant(kind, frame, place.Normal, size, key)
	end
end

-- The place on the rock nearest to a wish.
local function Nearest(places: { Place }, wish: Vector3, up: number): Place?
	local best: Place?, near = nil, 2.5
	for _, place in places do
		local far = (place.At - wish).Magnitude
		if place.Up >= up and far < near then
			best, near = place, far
		end
	end
	return best
end

local function Animal(kind: Kind, places: { Place }, wish: Vector3, index: number, size: number, up: number, colour: Color3?)
	local place = Nearest(places, wish, up)
	if place == nil then
		return
	end
	local frame = Stand(kind, place.At - place.Normal * 0.02, place.Normal, Chance(index, 2, 61))
	Take(place.At, kind.Wide * size * 0.9)
	Plant(kind, frame, place.Normal, size, index, colour)
	if kind == Kinds.Clam then
		Plant(Kinds.Mantle, frame, place.Normal, size, index)
	end
end

-- The anemone of its own shot: where the middle of that picture meets the small head, a little up from there.
local function Hero()
	local start, seconds = Shots.Named("Anemone")
	local view = Shots.View(start + seconds * 0.55).Frame
	-- Its crown stands up into the middle of the picture, so its foot is below that.
	local way = (view.LookVector - view.UpVector * 0.2).Unit
	local at = view.Position + way * 0.6
	for _ = 1, 40 do
		at += way * math.max(Ground.Rock(at.X, at.Y, at.Z) * 0.7, 0.004)
	end
	at += v3(view.LookVector.X, 0, view.LookVector.Z).Unit * 0.02
	at = v3(at.X, Ground.Top(at.X, at.Z), at.Z)
	local up = (Ground.Normal(at) + Vector3.yAxis * 1.2).Unit
	local size = 0.8
	local frame = Stand(Kinds.Anemone, at, up, 0.3)
	Coral.Anemone = frame * CFrame.new(0, Tender.Crown * size, 0)
	print(`Reef: the anemone is at {at}, {(at - view.Position).Magnitude} m from the eye`)
	Take(at, 0.29)
	Plant(Kinds.Anemone, frame, up, size, 1, Color3.fromRGB(150, 158, 84))
end

-- Places close together round the anemone, whose shot is so near that every gap shows.
local function Beside(): { Place }
	local places: { Place } = {}
	local middle = Coral.Anemone.Position
	for index = 1, 700 do
		local x, z = middle.X + 2.6 * (Chance(index, 1, 91) - 0.5), middle.Z + 2.6 * (Chance(index, 2, 91) - 0.5)
		local at = v3(x, Ground.Top(x, z), z)
		if at.Y > Ground.Sand(x, z) + 0.1 then
			local normal = Ground.Normal(at)
			table.insert(places, { At = at, Normal = normal, Open = 1, Up = normal.Y, High = 0 })
		end
	end
	return places
end

-- Grass and broken coral on the sand, thick at the foot of the rock and none in the lane.
local function Strew(stage: Stage)
	for index = 1, 2600 do
		local x = -21 + 58 * Chance(index, 1, 71)
		local z = -56 + 102 * Chance(index, 2, 71)
		local floor = Ground.Floor(x, z)
		local at = v3(x, floor, z)
		local rock = Ground.Rock(x, floor + 0.1, z)
		if rock < 0.12 then
			continue
		end
		local off = math.abs(x - Ground.Lane(z))
		local meadow = noise(x * 0.11 + 4, z * 0.11, 2.2)
		local kind: Kind? = nil
		if rock < 1.1 and Chance(index, 3, 71) < 0.8 then
			kind = Kinds.Rubble
		elseif off > 3.4 and meadow > 0.12 and rock > 0.7 then
			kind = Kinds.Grass
		elseif Chance(index, 3, 71) < 0.035 then
			kind = if Chance(index, 4, 71) < 0.3 then Kinds.Star else Kinds.Rubble
		end
		if kind == nil then
			continue
		end
		if Nearness(at, Vector3.yAxis) > 30 then
			continue
		end
		local size = SizeOf(kind, index)
		local e = 0.25
		local normal = v3(Ground.Floor(x - e, z) - Ground.Floor(x + e, z), 2 * e, Ground.Floor(x, z - e) - Ground.Floor(x, z + e)).Unit
		if Crowded(at, kind.Wide * size * 0.5) or Bars(at, normal, kind.Wide * size * 0.5, kind.Tall * size) then
			continue
		end
		Take(at, kind.Wide * size * 0.5)
		Plant(kind, Stand(kind, at, normal, Chance(index, 5, 71)), normal, size, index)
	end
	stage.Pause()
end

function Coral.Build(stage: Stage)
	looks = Looks.Make()
	pause = stage.Pause
	table.clear(ladders)
	table.clear(cells)
	Beds.Clear()
	Grown.Clear()
	Watch()
	Hero()
	stage.Root:SetAttribute("Anemone", Coral.Anemone)

	local places: { Place }, between: { Place } = {}, {}
	if stage.Bed then
		for index, site in stage.Bed.Sites() do
			local normal: Vector3 = site.Normal
			places[index] = { At = site.At, Normal = normal, Open = site.Open, Up = normal.Y, High = 0 }
			-- More places round each, put back onto the rock.
			local side = normal:Cross(if math.abs(normal.Y) < 0.9 then Vector3.yAxis else Vector3.xAxis).Unit
			local near = Nearness(site.At, normal)
			for more = 1, if near < 9 then 14 elseif near < 16 then 3 else 0 do
				local turn = Chance(index, more, 81) * math.pi * 2
				local at = site.At + (side * math.cos(turn) + normal:Cross(side) * math.sin(turn)) * (0.22 + 0.7 * Chance(index, more, 82))
				at -= normal * math.clamp(Ground.Rock(at.X, at.Y, at.Z), -0.5, 0.5)
				local off = Ground.Rock(at.X, at.Y, at.Z)
				at -= normal * math.clamp(off, -0.3, 0.3)
				if math.abs(off) > 0.35 or at.Y < Ground.Sand(at.X, at.Z) + 0.1 then
					continue
				end
				table.insert(between, { At = at, Normal = normal, Open = site.Open, Up = normal.Y, High = 0 })
			end
		end
	end
	Animal(Kinds.Clam, places, v3(8.9, -7.6, 7.6), 1, 1.15, 0.6)
	Animal(Kinds.Clam, places, v3(-23.4, -4, 4), 2, 1, 0.6)
	Animal(Kinds.Anemone, places, v3(10.2, -7.4, 10.4), 3, 0.7, 0.5)
	Animal(Kinds.Anemone, places, v3(-24.5, -4, -1), 4, 0.8, 0.6)
	Settle(places, Kinds.Large, 1, 0.8, 0.62, 60)
	for index, wish in { v3(9.5, -7.4, 6), v3(12, -6.6, 12), v3(-3.6, -5.4, -28), v3(4, -8, -29), v3(-23, -4, 8), v3(-22.5, -4, -4) } do
		Animal(Kinds.Feathers, places, wish, index, 1.2, -1)
	end
	for index, wish in { v3(8, -9, 6), v3(5, -12.2, 0), v3(-3.6, -12.3, 14), v3(-22.4, -4.4, 0), v3(-8, -11, -14) } do
		Animal(Kinds.Urchin, places, wish, index, 1, 0)
	end
	for index, wish in { v3(6.9, -11.9, 2.2), v3(8.6, -9, 9.5), v3(-22.4, -4.2, 6) } do
		Animal(Kinds.Star, places, wish, index, 1.1, 0)
	end
	Settle(places, Kinds.Middling, 2, 1, 0.55, 26)
	Settle(between, Kinds.Middling, 3, 1, 0.52, 16)
	Settle(between, Kinds.Small, 4, 1, 0.42, 9)
	Settle(places, Kinds.Small, 5, 1, 0.4, 14)
	Settle(between, Kinds.Crust, 6, 1, 0.55, 5)
	Settle(Beside(), Kinds.Crust, 7, 1, 0.5, 5)
	Strew(stage)
	local plants, beds = Beds.Show(stage.Root, Shots.Count)
	print(`Reef: {plants} plants of {beds} kinds on {#places} places`)
end

-- Triangles of every shot if all that grows were in the picture. Nothing calls it while the film plays.
function Coral.Count(): { number }
	return Beds.Count(Shots.Count)
end

function Coral.Step(clock: number)
	Looks.Move(clock)
	Beds.Cut(Shots.At(clock))
end

return Coral
