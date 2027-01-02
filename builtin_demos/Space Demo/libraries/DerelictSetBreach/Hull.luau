--!strict
-- The torn hull of shots 10 and 11: a round section 8 m high along -Z, whole at its far end,
-- open to +X over most of its length. A walkway runs along the left wall at y = 0.
--
-- Angles are degrees round the axis of the hull, 0 to the right, 90 up and 180 the left wall.
local Forms = require(script.Parent.Forms)
local Kit = require(script.Parent.Parent.DerelictKit)

type Batch = Kit.Batch
type Patch = Kit.Patch
local v = Vector3.new
local at, turned = CFrame.new, CFrame.Angles
local rad = math.rad
local Shape, Mark = Kit.Shape, Kit.Mark

local RADIUS = 4
-- The axis of the hull in set space, by x and y.
local AXIS = v(2.2, 1.6, 0)
-- The hull starts behind the camera, is open to TEAR_END and ends at a wall at FAR.
local NEAR, TEAR_END, FAR = 2.4, -15.2, -28
-- Metres from one frame of the hull to the next, and of the first one.
local BAY = 1.6
local WALK_LEFT, WALK_RIGHT = -1.3, 1.12
-- Nothing nearer than this is before a camera of shots 10 and 11, but for the end of the ledge.
-- It is there to give back light, and is built with few triangles.
local UNSEEN = -0.5
-- The first bay of the left wall that a camera sees.
local FIRST_BAY = 3

local Hull = { Radius = RADIUS, Axis = AXIS, Bay = BAY, Far = FAR, FootBright = { [10] = 3, [11] = 1.4 } }

-- Colours laid over the kit's paints, as light. Fourteen years of soot and frost lie on the hull,
-- and its frames were dark to begin with, so that the plates between them stand out.
local PALE, FRAME = Color3.new(0.62, 0.59, 0.53), Color3.new(0.3, 0.29, 0.275)
local OCHRE, RUST, LEAD = Color3.new(0.5, 0.5, 0.9), Color3.new(0.55, 0.52, 0.6), Color3.new(0.4, 0.75, 0.8)
-- Stains are a shade darker than what they lie on: black ones would be holes.
local GRIME = Color3.new(0.17, 0.145, 0.115)
-- About where the cameras of both shots stand.
local LENS = v(0.4, 1.75, 0.3)
-- Foil under the planet's blue light turns olive unless it starts out as copper.
local GOLD = Color3.new(1, 0.68, 0.42)
local WORN: { [string]: { [string]: Color3 } } = {
	Shell = { Hull = PALE, White = PALE },
	Frames = { White = FRAME },
	Rags = { White = PALE, Orange = RUST, Red = LEAD, Foil = GOLD, Cloth = Color3.new(0.55, 0.53, 0.5) },
	Lining = { White = PALE, Hull = PALE, Orange = RUST, Red = LEAD, Yellow = OCHRE, InkOrange = GRIME },
	Deck = { White = PALE, Hull = Color3.new(0.25, 0.245, 0.235), Yellow = OCHRE, Red = LEAD, Hazard = Color3.new(0.5, 0.5, 0.6) },
	Tread = { White = Color3.new(0.4, 0.385, 0.36), Hazard = Color3.new(0.5, 0.5, 0.6), InkOrange = Color3.new(0.095, 0.082, 0.067) },
	Near = { White = PALE, Orange = RUST, Red = LEAD, Yellow = OCHRE },
}
Hull.Worn, Hull.Lens = WORN, LENS

-- A place on the hull: degrees round, metres along, metres in from the skin.
local function on(degrees: number, z: number, inwards: number): Vector3
	local angle = rad(degrees)
	local r = RADIUS - inwards
	return v(AXIS.X + math.cos(angle) * r, AXIS.Y + math.sin(angle) * r, z)
end
Hull.On = on

-- Where the skin ends at the top and at the bottom of the tear. Two slow waves and one quick
-- one: a tear runs from weak point to weak point.
local function upper(z: number): number
	return 72 + 13 * math.sin(z * 0.45 + 0.6) + 8 * math.sin(z * 1.3) + 4 * math.sin(z * 3.7 + 1)
end
local function lower(z: number): number
	return 272 + 13 * math.sin(z * 0.38 + 2.1) + 8 * math.sin(z * 1.1 + 1) + 5 * math.sin(z * 3.1)
end

-- Ground on the inside of the hull whose u runs up from `low` degrees to `high`, v towards +Z.
local function wall(low: number, high: number, zFar: number, zNear: number, inwards: number): Patch
	return Shape.ArcPatch(at(AXIS.X, AXIS.Y, (zFar + zNear) / 2), RADIUS - inwards, high, low - high, zNear - zFar, true)
end

-- Ground on the left wall for letters: u runs to the right as one reads it, v up.
local function readable(degrees: number, z: number, wide: number, high: number, inwards: number): Patch
	local radius = RADIUS - inwards
	return {
		Width = wide,
		Height = high,
		Step = 0.4,
		At = function(u: number, w: number, h: number): CFrame
			local angle = rad(degrees) - (w - high / 2) / radius
			local out = v(math.cos(angle), math.sin(angle), 0)
			return at(AXIS.X, AXIS.Y, z + wide / 2 - u) * CFrame.fromMatrix(out * (radius - h), -Vector3.zAxis, v(math.sin(angle), -math.cos(angle), 0), -out)
		end,
	}
end

-- The same on the right wall, where +Z is to the right of whoever reads.
local function facing(degrees: number, z: number, wide: number, high: number, inwards: number): Patch
	local radius = RADIUS - inwards
	return {
		Width = wide,
		Height = high,
		Step = 0.4,
		At = function(u: number, w: number, h: number): CFrame
			local angle = rad(degrees) + (w - high / 2) / radius
			local out = v(math.cos(angle), math.sin(angle), 0)
			return at(AXIS.X, AXIS.Y, z - wide / 2 + u) * CFrame.fromMatrix(out * (radius - h), Vector3.zAxis, v(-math.sin(angle), math.cos(angle), 0), -out)
		end,
	}
end

-- The skin, thin and two-sided, with its ragged edges.
local function skin(batch: Batch)
	Kit.Piece(batch)
	local columns = math.ceil((NEAR - TEAR_END) / 0.4)
	Forms.Sheet(batch, "Hull", "White", columns, 36, function(x: number, y: number): Vector3
		local z = NEAR + (TEAR_END - NEAR) * x
		local from, to = upper(z), lower(z)
		return on(from + (to - from) * y, z, 0)
	end, 0.03, nil)
	-- Past the tear the hull is round again.
	Kit.Piece(batch)
	Forms.Sheet(batch, "Hull", "White", 8, 60, function(x: number, y: number): Vector3
		return on(70 + 360 * y, TEAR_END + (FAR - TEAR_END) * x, 0)
	end, 0.03, nil)
end

-- The torn metal itself, in three layers: big curled plates, a jagged fringe and burnt
-- lining. Each layer has the edge of the skin as its ground.
local function tear(batch: Batch)
	local long = NEAR - TEAR_END
	local function edge(top: boolean, inwards: number): Patch
		return {
			Width = long,
			Height = 0.3,
			Step = 0.3,
			At = function(u: number, w: number, h: number): CFrame
				local z = if top then TEAR_END + u else NEAR - u
				local past = math.deg((w - 0.3) / RADIUS)
				local angle = rad(if top then upper(z) - past else lower(z) + past)
				local out = v(math.cos(angle), math.sin(angle), 0)
				local on2 = v(math.sin(angle), -math.cos(angle), 0) * (if top then 1 else -1)
				return at(AXIS.X, AXIS.Y, z) * CFrame.fromMatrix(out * (RADIUS - inwards + h), Vector3.zAxis * (if top then 1 else -1), on2, out)
			end,
		}
	end
	for _, top in { true, false } do
		batch.Detail = 0.7
		Shape.Torn(batch, "Hull", edge(top, 0), { Curl = 0.95, Reach = 1.5, Thickness = 0.03, BackSurface = "White" })
		batch.Detail = 0.4
		Shape.Torn(batch, "White", edge(top, 0.03), { Curl = 0.5, Reach = 0.6, Thickness = 0.016, BackSurface = "Burnt" })
		Shape.Torn(batch, "Burnt", edge(top, 0.12), { Curl = -0.6, Reach = 0.4, Thickness = 0.012 })
	end
	-- The broken end of the whole part, round the side that is open.
	local from, to = lower(TEAR_END) - 360, upper(TEAR_END)
	local rim = Shape.ArcPatch(at(AXIS.X, AXIS.Y, TEAR_END - 0.15), RADIUS, from, to - from, 0.3)
	Shape.Torn(batch, "Hull", rim, { Curl = 0.8, Reach = 1.7, Thickness = 0.03, BackSurface = "White" })
	Shape.Torn(batch, "White", rim, { Curl = 0.3, Reach = 0.7, Thickness = 0.016, BackSurface = "Burnt" })
end

-- What came loose and stayed: plates that curl inwards off both edges, cables that hang
-- through the opening, deck plates adrift. Kept clear of shot 10's crate at z = -1.8.
local function wreck(batch: Batch)
	local random = Random.new(77)
	batch.Detail = 1
	local function curl(top: boolean, z: number, wide: number, long: number, bend: number)
		local start = if top then upper(z) + 5 else lower(z) - 5
		local base = on(start, 0, 0.05)
		local along = v(math.sin(rad(start)), -math.cos(rad(start)), 0) * (if top then 1 else -1)
		local inwards = -v(math.cos(rad(start)), math.sin(rad(start)), 0)
		Forms.Rag(batch, if top then "White" else "Hull", if top then "Hull" else "White", 12, 8, function(x: number, y: number): Vector3
			local angle = bend * y * (0.7 + 0.5 * x)
			local radius = long / bend
			local place = base + along * (radius * math.sin(angle)) + inwards * (radius * (1 - math.cos(angle)))
			return place + v(0, 0, z + (x - 0.5) * wide * (1 - 0.25 * y))
		end, 0.026, 0.45, 0.07)
	end
	for _, one in { { 0.6, 1.3, 1.1, 1.9 }, { -3.0, 1.1, 1.5, 1.5 }, { -5.2, 1.7, 1.2, 2.3 }, { -8.3, 1.4, 1.7, 1.7 }, { -11.6, 1.9, 1.5, 2.1 } } do
		curl(true, one[1], one[2], one[3], one[4])
	end
	for _, one in { { -3.9, 1.5, 1.1, 1.8 }, { -6.6, 1.2, 1.5, 1.4 }, { -9.4, 1.8, 1.3, 2.2 }, { -12.7, 1.5, 1.4, 1.6 } } do
		curl(false, one[1], one[2], one[3], one[4])
	end
	for index = 1, 13 do
		local z = -3.3 - index * 0.85 + random:NextNumber(-0.3, 0.3)
		local from = on(upper(z) + random:NextNumber(3, 34), z, 0.38)
		local drop = random:NextNumber(0.7, 2.3)
		local drift = v(random:NextNumber(-0.25, 0.45), 0, random:NextNumber(-0.5, 0.5))
		Kit.Piece(batch)
		Shape.Cable(batch, if index % 4 == 0 then "Red" elseif index % 4 == 1 then "Copper" else "Rubber", {
			from,
			from + v(0, -drop * 0.3, 0) + drift * 0.2,
			from + v(0, -drop * 0.7, 0) + drift * 0.8,
			from + v(0, -drop, 0) + drift * 1.6 + v(0.15, 0.12, 0),
		}, random:NextNumber(0.008, 0.02))
	end
	for _, place in {
		at(3.3, 0.35, -5.2) * turned(0.5, 0.4, -0.7),
		at(4.6, -0.7, -7.6) * turned(-0.9, 1.1, 0.4),
		at(2.4, 0.9, -11.2) * turned(1.2, 0.2, 0.9),
	} do
		Kit.Piece(batch)
		Shape.Plate(batch, "Grating", Shape.FlatPatch(place, 0.62, 0.62), 0, 0, 0.62, 0.62, 0.02, 0.004)
		Shape.Plate(batch, "Metal", Shape.FlatPatch(place * turned(0, math.pi, 0), 0.62, 0.62), 0, 0, 0.62, 0.62, 0.004, 0.001)
	end
end

-- One frame: a plain web with a slot here and there and a flange on its inner edge, from `low`
-- to `high` degrees. Past `sound` it is bent out of its plane, up to `wild` metres at its end,
-- buckled, and burnt where it broke.
local function frame(batch: Batch, z: number, low: number, high: number, sound: number?, wild: Vector3?)
	local random = batch.Random
	local deep = 0.27
	local long = rad(high - low) * RADIUS
	local begins = if sound ~= nil then sound else high
	local throw = wild or Vector3.zero
	local flips = if begins > low and sound ~= nil and throw.Z < 0 then true else false
	local function place(u: number, w: number, h: number): Vector3
		local degrees = low + (high - low) * u / long
		local past = if sound == nil then 0 elseif flips then math.max(0, (begins - degrees) / (begins - low)) else math.max(0, (degrees - begins) / math.max(high - begins, 1))
		-- It twists towards its end as well, or it would stay a flat strip.
		local twist = past * past * 1.1
		local across = v(0, 0, 1) * (h * math.cos(twist) + (w - deep / 2) * math.sin(twist))
		return on(degrees, z, 0.04 + deep / 2 + (w - deep / 2) * math.cos(twist) - h * math.sin(twist)) + across + v(throw.X, throw.Y, math.abs(throw.Z)) * (past * past) + v(0, 0, 0.16 * past * math.sin(past * 9))
	end
	Kit.Piece(batch)
	local cells = math.max(2, math.round(long / 0.5))
	local broken = if sound == nil then nil elseif flips then 0 else cells - 1
	-- Slots come in twos and threes with long plain lengths between them.
	local slots, run = {}, random:NextInteger(-5, 0)
	for cell = 0, cells - 1 do
		slots[cell] = run > 0
		run = if run == 1 then -random:NextInteger(4, 9) elseif run == 0 then random:NextInteger(1, 3) elseif run > 0 then run - 1 else run + 1
	end
	Forms.Web(batch, "White", place, long, deep, 0.022, cells, Vector2.new(0.46, 0.4), function(cell: number): (boolean, string?)
		if cell == broken then
			return false, "Burnt"
		end
		return slots[cell], nil
	end)
	-- The flange, a flat bar that follows the web.
	local points, along = {}, {}
	local steps = math.max(4, math.ceil(long / 0.25 * math.min(1, batch.Detail * 1.4)))
	for step = 0, steps do
		local u = long * step / steps
		local here = place(u, deep, 0)
		local on2 = (place(math.min(u + 0.02, long), deep, 0) - place(math.max(u - 0.02, 0), deep, 0)).Unit
		local inwards = (here - place(u, 0, 0)).Unit
		inwards = (inwards - on2 * inwards:Dot(on2)).Unit
		points[step + 1] = CFrame.fromMatrix(here, inwards:Cross(on2).Unit, inwards, inwards:Cross(on2).Unit:Cross(inwards))
		along[step + 1] = u
	end
	Shape.Sweep(batch, "White", points, along, Shape.BevelledOutline({
		Vector2.new(-0.075, -0.012),
		Vector2.new(0.075, -0.012),
		Vector2.new(0.075, 0.012),
		Vector2.new(-0.075, 0.012),
	}, 0.004, true), { Caps = true })
end

local function frames(batch: Batch, dressed: Batch)
	local random = Random.new(209)
	-- Takes the frames behind the cameras, so that the rest break where they always did.
	local spare, shown = Kit.Batch(0.3, 32), batch
	local index = 0
	local z = NEAR - 0.8
	while z > FAR + 0.5 do
		index += 1
		batch = if z > UNSEEN then spare else shown
		batch.Detail = if z > -9.5 then 0.5 else 0.3
		dressed.Detail = if z > -4 then 0.6 else 0.35
		if z > TEAR_END then
			-- Broken a little past the skin. Every third one hangs far out over the planet.
			local free = if index % 3 == 1 then upper(z) - random:NextNumber(34, 58) else upper(z) - random:NextNumber(4, 20)
			frame(batch, z, free, 204, upper(z) + 6, v(random:NextNumber(0.1, 0.7), random:NextNumber(-0.5, 0.2), -random:NextNumber(0.1, 0.8)))
			frame(batch, z, 204, lower(z) + random:NextNumber(2, 26), lower(z) - 6, v(random:NextNumber(0, 0.5), random:NextNumber(-0.4, 0.2), random:NextNumber(0.1, 0.6)))
			-- What hung on its end: a rag of plate, foil and wires.
			local tip = on(free, z, 0.2)
			-- The plate it carried, torn along with it.
			local heading = rad(free)
			local around, outwards = v(math.sin(heading), -math.cos(heading), 0), v(math.cos(heading), math.sin(heading), 0)
			local wide, tall, bow = random:NextNumber(0.5, 0.9), random:NextNumber(0.5, 0.95), random:NextNumber(-1.1, 1.1)
			Forms.Rag(dressed, "White", "Burnt", 7, 6, function(x: number, y: number): Vector3
				return tip - around * (0.35 - y * tall) + outwards * (0.1 + bow * y * y * 0.35) + v(0, 0, (x - 0.4) * wide)
			end, 0.022, 0.6, 0.06)
			for _ = 1, 2 do
				Forms.Shard(dressed, "White", "Burnt", at(tip + Forms.Anywhere(random) * 0.2) * turned(random:NextNumber(0, 6), random:NextNumber(0, 6), 0), random:NextNumber(0.25, 0.55), random:NextNumber(0.15, 0.3), 0.012)
			end
			Forms.Wires(dressed, "Rubber", tip, v(0.4, -1, 0.2), 0.9, 0.7, 5, 0.006, "Copper")
			if index % 6 == 4 then
				Forms.Blanket(dressed, Forms.Facing(tip, LENS, 0.6, 0.2), 0.9, 1.3)
			end
		else
			frame(batch, z, 70, 430)
		end
		z -= BAY
	end
end

-- A plate of the hull's inside with soot in its joins, blots and runs of dirt on it, and a row of
-- rivets along both ends when it is near enough for them. u of the patch runs up or down.
local function plated(batch: Batch, surface: string, patch: Patch, rivets: boolean, blots: number)
	local random = batch.Random
	Kit.Piece(batch)
	Forms.Sooty(batch, surface, patch, 0.006, 0.006, patch.Width - 0.006, patch.Height - 0.006, 0.022, 0.13)
	local face = Kit.Greeble.Part(patch, 0, 0, patch.Width, patch.Height, 0.022)
	for _ = 1, blots do
		local size = random:NextNumber(0.05, 0.3)
		Forms.Stain(batch, "InkOrange", face, random:NextNumber(0.1, patch.Width - 0.1), random:NextNumber(0.08, patch.Height - 0.08), size * random:NextNumber(0.8, 2.6), size * random:NextNumber(0.25, 0.8))
	end
	if rivets then
		for _, u in { 0.045, patch.Width - 0.045 } do
			for step = 0, 9 do
				Forms.Rivet(batch, "Metal", face.At(u, 0.05 + (patch.Height - 0.1) * step / 9, 0), 0.012)
			end
		end
	end
end

-- Plain plates on the inside of the shell between two frames, from `low` degrees up to `high`,
-- about 1.5 m each. One in eight is gone.
local function plates(batch: Batch, low: number, high: number, zNear: number, zFar: number)
	local random = batch.Random
	local count = math.max(1, math.round(rad(high - low) * RADIUS / 1.5))
	for index = 0, count - 1 do
		local a, b = low + (high - low) * index / count, low + (high - low) * (index + 1) / count
		if random:NextNumber() > 0.12 then
			plated(batch, if random:NextNumber() < 0.7 then "Hull" else "Metal", wall(b - 0.3, a + 0.3, zFar + 0.08, zNear - 0.08, 0.06), false, 2)
		end
	end
end

-- Bays whose orange panel is off its screws, and bays with nothing over it.
local PEELED: { [number]: boolean } = { [3] = true, [7] = true, [8] = true, [13] = true }
local BARE: { [number]: boolean } = { [2] = true, [5] = true, [7] = true, [9] = true, [12] = true }

-- The left wall between two frames: a kicking panel, the orange band, a pale panel above and
-- stringers with some lining left over the head. Bays differ by their number.
local function bay(batch: Batch, index: number, zNear: number, zFar: number)
	local random = batch.Random
	local whole = zNear <= TEAR_END + 0.1
	local gap = 0.09
	local from, to = zFar + gap, zNear - gap
	local function panel(surface: string, low: number, high: number, inwards: number, rivets: boolean)
		local patch = wall(low, high, from, to, inwards)
		plated(batch, surface, patch, rivets, if rivets then 5 else 2)
		return patch
	end
	local close = index >= FIRST_BAY and zNear > -14
	-- The bottom of the hull, which is torn off at the right.
	if index >= FIRST_BAY then
		plates(batch, 205, if whole then 291 else math.min(lower(zNear), lower(zFar)) - 7, zNear, zFar)
	end
	panel("White", 203, 182, 0.09, close)
	if PEELED[index] then
		-- The panel hangs off the wall by its lower edge, over burnt lining and loose wires.
		panel("Burnt", 181.6, 160.5, 0.03, false)
		Kit.Piece(batch)
		local lean = random:NextNumber(0.35, 0.8)
		Forms.Sheet(batch, "White", "Orange", 6, 8, function(x: number, y: number): Vector3
			return on(181.6 - 20 * y, from + (to - from) * x, 0.1 + lean * y * y * (0.45 + 0.55 * x) + 0.03 * math.sin(x * 5 + index) * y)
		end, 0.014, nil, 0.2)
		Forms.Wires(batch, "Rubber", on(171, (from + to) / 2, 0.08), v(1, -0.5, 0), 0.8, 0.8, 5, 0.006, "Copper")
	else
		panel("Orange", 181.6, 160.5, 0.09, close)
	end
	if not BARE[index] then
		panel("White", 160, 134, 0.09, close and index % 2 == 0)
	end
	-- Over the head the lining is gone here and there, and one sees stringers and skin.
	for strip = 0, 4 do
		local low = 133 - strip * 11
		if low - 11 < upper((from + to) / 2) + 2 and not whole then
			break
		end
		if random:NextNumber() < (if whole then 0.8 else 0.55) then
			panel(if strip % 2 == 0 then "Metal" else "White", low, low - 10.4, 0.1, false)
		end
		Shape.Pipe(batch, "Metal", { on(low, from, 0.14), on(low, to, 0.14) }, 0.022, { Sides = 6, Caps = false })
	end

	local middle = (zNear + zFar) / 2
	if PEELED[index] or index < FIRST_BAY then
		return
	end
	local ink = if index % 4 == 1 then "KR-209" elseif index % 4 == 3 then "BAY " .. tostring(20 - index) else ""
	local text = readable(172, middle, 1.3, 1.2, 0.11)
	if ink ~= "" then
		Mark.Text(batch, text, 0.65, 0.72, ink, { Height = 0.3, Weight = 0.17, Lift = 0.008 })
		if index % 4 == 1 then
			Mark.Text(batch, text, 0.65, 0.42, "HALCYON", { Height = 0.11, Lift = 0.004 })
		end
	elseif index % 4 == 2 then
		Mark.Warning(batch, "InkBlack", text, 0.65, 0.6, 0.62)
	else
		Mark.Text(batch, text, 0.65, 0.82, "NO STEP", { Height = 0.1, Lift = 0.004 })
		Mark.Barcode(batch, "InkBlack", text, 0.4, 0.42, 0.5, 0.14)
	end
	-- Things on the wall at knee and hip height, never two alike side by side.
	local low = readable(190, middle, 1.36, 1.1, 0.11)
	if index % 3 == 0 then
		Kit.Greeble.Pipes(batch, "Red", low, 0.05, 1.3, 0.78, 0.016, 3)
		Kit.Greeble.Vent(batch, "Metal", Kit.Greeble.Part(low, 0.2, 0.2, 0.75, 0.55), 0.04)
	elseif index % 3 == 1 then
		Kit.Piece(batch)
		Shape.Plate(batch, "Sage", low, 0.3, 0.35, 0.8, 0.9, 0.13, 0.015)
		Shape.Plate(batch, "Black", low, 0.38, 0.62, 0.72, 0.82, 0.145, 0.008)
		Mark.Text(batch, low, 0.55, 0.48, "VALVE 3", { Height = 0.045, Ink = "InkWhite", Lift = 0.135 })
		Kit.Greeble.Pipes(batch, "Rubber", low, 0.82, 1.36, 0.7, 0.014, 2)
	else
		Kit.Greeble.Pipes(batch, "Copper", low, 0, 1.36, 0.3, 0.018, 2)
		Shape.Pipe(batch, "Yellow", { low.At(0.3, 0.85, 0).Position, low.At(0.3, 0.85, 0.09).Position, low.At(0.95, 0.85, 0.09).Position, low.At(0.95, 0.85, 0).Position }, 0.017)
	end
end

-- What covers the right wall of a bay past the tear, from the top down: degrees and surface.
-- A bay without a panel shows its stringers and loose wires instead.
local STARBOARD: { { { number | string } } } = {
	{ { 60, 28, "White" }, { 27, -2, "Orange" }, { -3, -23, "White" }, { -31, -48, "White" }, { -49, -68, "Metal" } },
	{ { 60, 45, "Metal" }, { 27, -2, "Orange" }, { -3, -23, "White" }, { -31, -48, "Metal" }, { -49, -68, "White" } },
	{ { 60, 28, "White" }, { 27, 13, "White" }, { -3, -23, "Orange" }, { -31, -48, "White" } },
	{ { 44, 28, "Sage" }, { 27, -2, "Orange" }, { -3, -23, "White" }, { -49, -68, "Metal" } },
}

-- The right wall past the tear, which shot 11 looks at over the rail: panels, a ledge of
-- cables below them and pipes above. `index` counts from the tear.
local function starboard(batch: Batch, index: number, zNear: number, zFar: number)
	local random = batch.Random
	local from, to, middle = zFar + 0.09, zNear - 0.09, (zNear + zFar) / 2
	for _, row in STARBOARD[(index - 1) % 4 + 1] do
		local high, low, surface = row[1] :: number, row[2] :: number, row[3] :: string
		local patch = wall(high, low, from, to, 0.09)
		plated(batch, surface, patch, false, 3)
	end
	for _, degrees in { 52, 36, 20, 6, -39, -58 } do
		Shape.Pipe(batch, "Metal", { on(degrees, from, 0.07), on(degrees, to, 0.07) }, 0.024, { Sides = 6, Caps = false })
	end
	local kind = index % 4
	local band = facing(12, middle, 1.36, 1.6, 0.115)
	if kind == 1 then
		Mark.Text(batch, band, 0.5, 0.9, "KR-209", { Height = 0.17, Weight = 0.18, Lift = 0.008 })
	elseif kind == 2 then
		Mark.Warning(batch, "InkBlack", band, 0.5, 0.82, 0.55)
	elseif kind == 0 then
		Mark.Text(batch, band, 0.5, 0.9, "BAY " .. tostring(4 + index), { Height = 0.2, Weight = 0.18, Lift = 0.008 })
	else
		Forms.Wires(batch, "Rubber", on(5, middle, 0.12), v(-1, -0.6, 0), 0.9, 0.8, 5, 0.012, "Copper")
	end
	-- A cabinet or a vent on the white below, by turns.
	local low = facing(-13, middle, 1.36, 1.2, 0.115)
	if index % 2 == 0 then
		Kit.Greeble.Vent(batch, "Metal", Kit.Greeble.Part(low, 0.15, 0.25, 0.8, 0.85), 0.06)
	else
		Kit.Piece(batch)
		Shape.Plate(batch, "Sage", low, 0.55, 0.2, 1.2, 0.95, 0.16, 0.02)
		Shape.Plate(batch, "Black", low, 0.63, 0.55, 1.12, 0.86, 0.175, 0.01)
	end
	-- Cables that sag from frame to frame under the ledge, some of them red.
	for strand = 0, 4 do
		Shape.Cable(batch, if strand % 3 == 2 then "Rubber" else "Red", {
			on(-27 - strand * 0.8, zNear, 0.3),
			on(-29 - strand * 1.1, middle, 0.36 + 0.03 * strand) + v(0, -random:NextNumber(0.02, 0.12), 0),
			on(-27 - strand * 0.8, zFar, 0.3),
		}, 0.017)
	end
end

-- A caged lamp that lies at the foot of the wall: a dark trough with a tube in it, open to the
-- room behind five bars. The tube is a part of its own surface, so all lamps are one draw.
local function footLamp(batch: Batch, place: CFrame, burns: boolean, dull: boolean?)
	local dish, bare = if dull then "Rubber" else "Aluminium", if dull then "Rubber" else "Metal"
	Kit.Piece(batch)
	Shape.Box(batch, "Black", place * at(0.0, 0.025, 0), v(0.18, 0.05, 0.42), 0.01)
	Shape.Box(batch, "Black", place * at(-0.07, 0.12, 0), v(0.03, 0.2, 0.42), 0.008)
	Shape.Box(batch, bare, place * at(-0.02, 0.215, 0) * turned(0, 0, -0.25), v(0.15, 0.014, 0.42), 0.004)
	-- The dish behind the tube, and the two caps that hold it.
	Shape.Box(batch, dish, place * at(-0.045, 0.12, 0) * turned(0, 0, 0.18), v(0.01, 0.13, 0.36), 0.003)
	for side = -1, 1, 2 do
		Shape.Box(batch, "Black", place * at(0, 0.115, side * 0.185), v(0.09, 0.15, 0.03), 0.006)
	end
	Shape.Pipe(batch, if burns then "LampAmber" else "Black", { (place * at(0.0, 0.118, -0.165)).Position, (place * at(0.0, 0.118, 0.165)).Position }, 0.02, { Sides = 10 })
	for step = -2, 2 do
		local z = step * 0.07
		Shape.Pipe(batch, bare, { (place * at(0.045, 0.2, z)).Position, (place * at(0.085, 0.045, z)).Position }, 0.0065, { Sides = 6 })
	end
	Shape.Pipe(batch, bare, { (place * at(0.068, 0.12, -0.19)).Position, (place * at(0.068, 0.12, 0.19)).Position }, 0.0065, { Sides = 6 })
end

-- Painted plates with slots or rows of holes in them. The holes are paint: they are seen from
-- three metres and more, and what is under them is black.
local function pierce(batch: Batch, plate: Patch, slots: boolean, coarse: boolean)
	local wide, long = plate.Width, plate.Height
	if slots then
		for bar = 0, 4 do
			local w = 0.13 + bar * (long - 0.26) / 4
			Mark.Band(batch, "InkBlack", plate, 0.11, w - 0.017, wide - 0.11, w + 0.017)
		end
		return
	end
	local rows, columns = if coarse then 4 else 8, if coarse then 4 else 6
	for row = 0, rows - 1 do
		local w = 0.09 + row * (long - 0.18) / (rows - 1)
		for column = 0, columns - 1 do
			local u = 0.13 + (column + (if row % 2 == 0 then 0 else 0.5)) * (wide - 0.26) / (columns - 0.5)
			Mark.Band(batch, "InkBlack", plate, u - 0.032, w - 0.014, u + 0.032, w + 0.014)
		end
	end
end

-- The floor on its beams: plates with slots down the middle, pierced plates and open grating
-- to the sides, striped edges. `tread` takes what is painted: dark steel alone is a black
-- hole at night, however near the lamp.
local function floor(batch: Batch, tread: Batch)
	local random = batch.Random
	local tile = 0.8
	local z = NEAR
	local row = 0
	while z - tile > FAR do
		row += 1
		local near = z < -1.5 and z > -11
		batch.Detail = if near then 1 else 0.3
		tread.Detail = batch.Detail
		local columns = { { WALK_LEFT, -0.45, 1 }, { -0.45, 0.35, 0 }, { 0.35, WALK_RIGHT, 2 } }
		for index, column in columns do
			local left, right = column[1], column[2]
			-- A few are gone and show the beams, away from where the astronaut walks.
			if index == 1 and row % 9 == 5 then
				continue
			end
			local wide = right - left
			local lift = if index == 1 and row % 7 == 3 then rad(random:NextNumber(2, 5)) else 0
			local ground = Shape.FlatPatch(at((left + right) / 2, -0.02, z - tile / 2) * turned(-math.pi / 2, 0, 0) * turned(0, lift, 0), wide, tile)
			-- Which plate lies here: middle ones have slots, side ones holes or are open.
			local open = index ~= 2 and (row + index) % 3 == 0
			local studs = index == 2 and row % 4 == 1
			Kit.Piece(batch)
			Kit.Piece(tread)
			if open or studs then
				Shape.Plate(batch, if open then "Grating" else "Hull", ground, 0.006, 0.006, wide - 0.006, tile - 0.006, 0.02, 0.004)
				if near then
					for _, bar in { { 0.006, 0.006, wide - 0.006, 0.05 }, { 0.006, tile - 0.05, wide - 0.006, tile - 0.006 }, { 0.006, 0.05, 0.05, tile - 0.05 }, { wide - 0.05, 0.05, wide - 0.006, tile - 0.05 } } do
						Shape.Plate(tread, "White", ground, bar[1], bar[2], bar[3], bar[4], 0.026, 0.004)
					end
				end
			else
				Forms.Sooty(tread, "White", ground, 0.006, 0.006, wide - 0.006, tile - 0.006, 0.02, 0.09)
				if near then
					local face = Kit.Greeble.Part(ground, 0, 0, wide, tile, 0.0206)
					for _ = 1, 3 do
						local size = random:NextNumber(0.08, 0.34)
						Forms.Stain(tread, "InkOrange", face, random:NextNumber(0.05, wide - 0.05), random:NextNumber(0.05, tile - 0.05), size, size * random:NextNumber(0.3, 1))
					end
				end
				if z < UNSEEN then
					pierce(tread, Kit.Greeble.Part(ground, 0, 0, wide, tile, 0.02), index == 2, not near)
				end
			end
			if near and z > -8.5 then
				for _, u in { 0.04, wide - 0.04 } do
					for _, w in { 0.05, tile - 0.05 } do
						Shape.Screw(batch, "Metal", ground.At(u, w, 0.02), 0.012)
					end
				end
			end
			if index == 2 and row % 3 == 0 then
				-- Two chevrons that point along the way.
				for step = 0, 1 do
					for side = -1, 1, 2 do
						local tip = v(-0.05, 0.004, z - 0.3 - step * 0.16)
						local mid = tip + v(side * 0.14, 0, 0.07)
						local angle = side * 0.46
						Shape.Box(batch, "InkWhite", at(mid) * turned(0, -angle, 0), v(0.31, 0.003, 0.055), 0.001)
					end
				end
			end
		end
		-- Stripes along both edges of the middle, and a kerb at the drop.
		if z < UNSEEN then
			Kit.Piece(tread)
			Shape.Box(tread, "Hazard", at(0.35, 0.004, z - tile / 2), v(0.085, 0.014, tile - 0.01), 0.003)
			if row % 5 ~= 2 then
				Shape.Box(tread, "Hazard", at(-0.45, 0.004, z - tile / 2), v(0.085, 0.014, tile - 0.01), 0.003)
			end
			if z < -2.4 then
				Shape.Box(tread, "Hazard", at(WALK_RIGHT, 0.03, z - tile / 2), v(0.03, 0.1, tile - 0.01), 0.004)
			end
		end
		z -= tile
	end
	-- Beams along the way, seen only through the grating.
	batch.Detail = 0.3
	for _, x in { WALK_LEFT + 0.03, -0.45, 0.35, WALK_RIGHT - 0.02 } do
		Kit.Piece(batch)
		local long = NEAR - FAR
		Forms.Web(batch, "Metal", function(u: number, w: number, h: number): Vector3
			return v(x + h, -0.04 - w, NEAR - u)
		end, long, 0.3, 0.014, 30, Vector2.new(0.5, 0.45))
		Shape.Box(batch, "Metal", at(x, -0.35, (NEAR + FAR) / 2), v(0.11, 0.016, long), 0.003)
		Shape.Box(batch, "Metal", at(x, -0.045, (NEAR + FAR) / 2), v(0.11, 0.012, long), 0.003)
	end
	z = NEAR - 0.8
	while z > FAR do
		Shape.Box(batch, "Metal", at((WALK_LEFT + WALK_RIGHT) / 2, -0.26, z), v(WALK_RIGHT - WALK_LEFT + 0.5, 0.09, 0.07), 0.006)
		-- A strut down to the shell under the walkway.
		Shape.Pipe(batch, "Metal", { v(WALK_RIGHT, -0.3, z), on(222, z, 0.1) }, 0.03, { Sides = 8 })
		z -= BAY
	end
end

-- The loading ledge on the right of the walkway: two rows of plates that end at the tear.
local LEDGE_FAR, LEDGE_NEAR, LEDGE_RIGHT = -2.3, 4.2, 2.35
local function ledge(batch: Batch, dressed: Batch, foil: Batch)
	local random = batch.Random
	batch.Detail = 1
	local tile = 0.65
	local rows = math.round((LEDGE_NEAR - LEDGE_FAR) / tile)
	for row = 0, rows - 1 do
		local z = LEDGE_FAR + (row + 0.5) * tile
		batch.Detail = if z > UNSEEN then 0.3 else 1
		for column = 0, 1 do
			local x = WALK_RIGHT + 0.06 + (column + 0.5) * 0.6
			local torn = column == 1 and (row == 5 or row == 7)
			local tilt = if torn then turned(random:NextNumber(-0.25, 0.05), 0, -random:NextNumber(0.15, 0.4)) else CFrame.identity
			local ground = Shape.FlatPatch(at(x, if torn then -0.1 else -0.02, z) * tilt * turned(-math.pi / 2, 0, 0), 0.6, tile)
			Kit.Piece(batch)
			local open = (row + column) % 3 == 1
			if open then
				Shape.Plate(batch, "Grating", ground, 0.006, 0.006, 0.594, tile - 0.006, 0.02, 0.004)
			else
				Forms.Sooty(batch, if (row + column) % 3 == 0 then "White" else "Hull", ground, 0.006, 0.006, 0.594, tile - 0.006, 0.02, 0.08)
				pierce(batch, Kit.Greeble.Part(ground, 0, 0, 0.6, tile, 0.02), (row + column) % 2 == 0, z > UNSEEN)
			end
			for _, u in { 0.04, 0.56 } do
				for _, w in { 0.05, 0.32, 0.6 } do
					Shape.Screw(batch, "Metal", ground.At(u, w, 0.02), 0.011)
				end
			end
		end
	end
	-- The striped edge between walkway and ledge, and along the far end.
	local middle = (LEDGE_FAR + LEDGE_NEAR) / 2
	Kit.Piece(batch)
	Shape.Box(batch, "Hazard", at(WALK_RIGHT + 0.03, 0.003, middle), v(0.09, 0.012, LEDGE_NEAR - LEDGE_FAR), 0.003)
	Shape.Box(batch, "Hazard", at((WALK_RIGHT + LEDGE_RIGHT) / 2, 0.003, LEDGE_FAR), v(LEDGE_RIGHT - WALK_RIGHT, 0.012, 0.1), 0.003)
	for index = 0, 4 do
		local z = LEDGE_FAR + 0.1 + index * 1.55
		batch.Detail = if z > UNSEEN then 0.3 else 1
		Kit.Piece(batch)
		Forms.Web(batch, "White", function(u: number, w: number, h: number): Vector3
			-- The free end sags and twists.
			local free = math.max(0, u - 1.1)
			return v(WALK_RIGHT + u, -0.05 - w - free * free * (0.2 + 0.1 * (index % 3)), z + h + free * free * 0.3 * (index % 2))
		end, 1.55 + 0.25 * (index % 3), 0.28, 0.016, 4, Vector2.new(0.55, 0.45))
		Shape.Box(batch, "White", at(WALK_RIGHT + 0.62, -0.04, z), v(1.24, 0.014, 0.1), 0.003)
	end
	-- The edge itself: plates bent down and out, foil and wires.
	local lip: Patch = {
		Width = LEDGE_NEAR - LEDGE_FAR,
		Height = 0.1,
		Step = 0.3,
		At = function(u: number, w: number, h: number): CFrame
			return CFrame.fromMatrix(v(LEDGE_RIGHT - 0.12 + w, -0.02 + h, LEDGE_NEAR - u), -Vector3.zAxis, Vector3.xAxis, Vector3.yAxis)
		end,
	}
	batch.Detail, dressed.Detail = 1, 0.6
	Shape.Torn(dressed, "White", lip, { Curl = 0.5, Reach = 0.65, Thickness = 0.014, BackSurface = "Burnt" })
	Shape.Torn(dressed, "Burnt", lip, { Curl = -0.8, Reach = 0.5, Thickness = 0.01 })
	dressed.Detail = 1
	for index = 0, 1 do
		local z = LEDGE_FAR + 0.3 + index * 0.95
		Forms.Wires(dressed, "Rubber", v(LEDGE_RIGHT - 0.05, -0.05, z), v(1, 0.35, 0), 0.8, 0.9, 4, 0.005, "Copper")
	end
	-- A length of insulation that slid half over the edge.
	Forms.Blanket(foil, at(LEDGE_RIGHT - 0.35, 0.06, LEDGE_FAR + 0.75) * turned(0, math.pi / 2 - 0.45, 0) * turned(-1.0, 0, 0), 0.85, 1.0, 0.13)
	-- The thick red bundle that lies over the plates and goes off the edge.
	dressed.Detail = 0.5
	for strand = 0, 8 do
		local off = v(random:NextNumber(-0.05, 0.05), 0.02 + random:NextNumber(0, 0.07), random:NextNumber(-0.05, 0.05))
		local apart = off * 2.4
		Kit.Piece(dressed)
		Shape.Cable(dressed, if strand % 5 == 4 then "Rubber" else "Red", {
			v(WALK_RIGHT + 0.12, 0, 4.1) + off,
			v(1.5, 0, 2.7) + off,
			v(1.62, 0, 1.4) + off,
			v(1.95, 0.02, 0.35) + off,
			v(2.42, -0.02, -0.35) + apart,
			v(2.95, -0.22, -0.7) + apart * 2,
			v(3.3 + random:NextNumber(-0.2, 0.3), -0.35 + random:NextNumber(-0.2, 0.3), -0.8 + random:NextNumber(-0.4, 0.4)),
		}, random:NextNumber(0.011, 0.017))
	end
	for _, place in { v(1.55, 0, 2.2), v(1.78, 0, 0.85) } do
		Shape.Box(dressed, "Metal", at(place + v(0, 0.045, 0)) * turned(0, -0.35, 0), v(0.2, 0.1, 0.05), 0.008)
	end
	dressed.Detail = 1
end

-- The work light somebody left on the deck. Its frame has +Z where it shines.
local FLOODLIGHT = at(0.02, 0, -7.35) * turned(0, 0.12, 0)

-- What lies on the walkway: a bundle of cables that goes over the edge where the rail is
-- gone, a panel off the wall, torn plate and foil. All of it left of the astronaut's way.
local function litter(batch: Batch, dressed: Batch)
	local random = Random.new(512)
	dressed.Detail = 0.6
	for strand = 0, 6 do
		local off = v(random:NextNumber(-0.06, 0.06), 0.02 + random:NextNumber(0, 0.05), random:NextNumber(-0.1, 0.1))
		local apart = off * 2.2
		Kit.Piece(dressed)
		Shape.Cable(dressed, if strand % 4 == 3 then "Rubber" else "Red", {
			v(-1.25, 0, -2.4) + off,
			v(-0.72, 0, -3.7) + apart,
			v(-0.9, 0, -5.3) + off,
			v(-0.45, 0, -6.6) + apart,
			v(-0.7, 0, -8.2) + off,
			v(0.1, 0, -9.3) + apart,
			v(0.95, 0.01, -9.9) + off,
			v(1.35, -0.1, -10.15) + apart,
			v(1.7, -0.9 + random:NextNumber(-0.3, 0.3), -10.4) + apart * 2,
		}, random:NextNumber(0.013, 0.021))
	end
	-- The orange panel, bent where it struck.
	Kit.Piece(dressed)
	Forms.Sheet(dressed, "Orange", "White", 8, 6, function(x: number, y: number): Vector3
		local bow = 0.05 * math.sin(x * 3.1) + 0.3 * math.max(0, y - 0.55)
		return v(-1.12 + 0.72 * x + 0.1 * y, 0.035 + bow, -7.0 - 0.95 * y + 0.12 * x)
	end, 0.016, nil, 0.3)
	for _, one in {
		{ -0.15, -4.9, 0.3 }, { 0.12, -5.9, 0.24 }, { -1.0, -6.4, 0.42 }, { -0.35, -8.6, 0.5 }, { 0.2, -8.3, 0.22 },
		{ -0.95, -9.6, 0.55 }, { 0.75, -9.2, 0.45 }, { 1.05, -10.6, 0.7 }, { 0.3, -11.0, 0.4 }, { -0.6, -11.8, 0.5 }, { -0.2, -13.4, 0.55 },
	} do
		local place = at(one[1], 0.05, one[2]) * turned(0, random:NextNumber(0, 6), 0) * turned(-math.pi / 2 + random:NextNumber(-0.25, 0.25), random:NextNumber(-0.2, 0.2), 0)
		Forms.Shard(dressed, "White", "Burnt", place, one[3], one[3] * random:NextNumber(0.4, 0.8), 0.012)
	end
	for _, one in { { -0.6, -5.9 }, { 0.45, -10.2 }, { -0.75, -10.7 } } do
		Forms.Wires(dressed, "Rubber", v(one[1], 0.05, one[2]), v(0.2, 0.5, 0.3), 0.5, 0.9, 4, 0.006, "Copper")
	end
	-- Insulation off the wall, in a heap against its foot.
	Forms.Blanket(dressed, at(-1.12, 0.5, -10.4) * turned(0, 1.1, 0) * turned(-0.55, 0, 0.2), 1.1, 0.9)
	dressed.Detail = 1
	-- The work light: a box on two feet, two round-cornered lamps deep in it behind a grille,
	-- and a hood. Bars and gaps are wide enough to be seen from eight metres.
	batch.Detail = 1
	Kit.Piece(batch)
	Shape.Box(batch, "Yellow", FLOODLIGHT * at(0, 0.17, -0.06), v(0.42, 0.25, 0.1), 0.02)
	Shape.Box(batch, "Black", FLOODLIGHT * at(0, 0.17, 0.0), v(0.39, 0.22, 0.03), 0.01)
	for _, rim in { { 0, 0.283, 0.42, 0.024 }, { 0, 0.057, 0.42, 0.024 }, { -0.198, 0.17, 0.024, 0.2 }, { 0.198, 0.17, 0.024, 0.2 }, { 0, 0.17, 0.034, 0.2 } } do
		Shape.Box(batch, "Yellow", FLOODLIGHT * at(rim[1], rim[2], 0.03), v(rim[3], rim[4], 0.09), 0.006)
	end
	for side = -1, 1, 2 do
		local cell = FLOODLIGHT * at(side * 0.1015, 0.17, 0.016)
		Forms.Prism(batch, "LampWhite", cell, Forms.Octagon(0.125, 0.145, 0.035), 0.012, 0.004)
		for bar = -1, 1 do
			Shape.Box(batch, "Black", cell * at(0, bar * 0.052, 0.05), v(0.17, 0.014, 0.012), 0.003)
		end
		Shape.Box(batch, "Black", cell * at(0, 0, 0.044), v(0.014, 0.2, 0.012), 0.003)
	end
	for side = -1, 1, 2 do
		Shape.Pipe(batch, "Metal", { (FLOODLIGHT * at(side * 0.23, 0.17, -0.04)).Position, (FLOODLIGHT * at(side * 0.23, 0.015, -0.04)).Position }, 0.012, { Sides = 8 })
		Shape.Box(batch, "Metal", FLOODLIGHT * at(side * 0.23, 0.012, -0.02), v(0.04, 0.02, 0.3), 0.005)
	end
	Shape.Pipe(batch, "Black", { (FLOODLIGHT * at(-0.15, 0.28, -0.04)).Position, (FLOODLIGHT * at(-0.15, 0.36, -0.04)).Position, (FLOODLIGHT * at(0.15, 0.36, -0.04)).Position, (FLOODLIGHT * at(0.15, 0.28, -0.04)).Position }, 0.012, { Bend = 0.04, Sides = 8 })
end

-- The yellow rail: whole along the walkway but for one gap, with red sleeves on it, and a
-- thick one across the far end of the ledge, which the astronaut holds in shot 10.
local function rails(batch: Batch)
	local x = 1.0
	local first, gap = LEDGE_FAR - 0.25, -8.6
	local bay2 = first + (gap - first) / 5
	Shape.Rail(batch, "Yellow", { v(x, 0, first), v(x, 0, gap) }, 1.03, { Radius = 0.022, Apart = 1.28, Middle = 0 })
	-- The hand of shot 11 runs along the top from the first post on, so that length is straight.
	-- Before it the rail is torn off and bent up, and the lower bar of the first bay hangs.
	Shape.Pipe(batch, "Yellow", { v(x, 0.515, bay2), v(x, 0.515, gap) }, 0.0154, { Caps = false })
	Kit.Piece(batch)
	Shape.Pipe(batch, "Yellow", { v(x, 1.03, first), v(x + 0.02, 1.03, first + 0.16), v(x - 0.05, 1.13, first + 0.36), v(x - 0.2, 1.36, first + 0.47) }, 0.0215, { Bend = 0.12 })
	Forms.Shard(batch, "Metal", "Burnt", at(x - 0.21, 1.375, first + 0.475) * turned(0.4, 0.3, 0.5), 0.09, 0.045, 0.003)
	Kit.Piece(batch)
	Shape.Pipe(batch, "Yellow", { v(x, 0.515, bay2), v(x + 0.01, 0.5, bay2 + 0.3), v(x + 0.1, 0.36, bay2 + 0.6), v(x + 0.13, 0.1, bay2 + 0.72) }, 0.0154, { Bend = 0.15 })
	Shape.Pipe(batch, "Yellow", { v(x, 0.515, first), v(x + 0.03, 0.5, first - 0.13), v(x + 0.09, 0.56, first - 0.2) }, 0.0154, { Bend = 0.06 })
	-- Paint gone where boots and wreckage struck: most of it towards the walkway and on top.
	local chips = Random.new(88)
	for index = 1, 26 do
		local z = first - 0.05 - (index - 1) * 0.17 + chips:NextNumber(-0.06, 0.06)
		local out = v(-1, chips:NextNumber(-0.3, 1.4), 0).Unit
		Forms.Chip(batch, if index % 3 == 0 then "Burnt" else "Metal", v(x, 1.03, z), Vector3.zAxis, out, 0.022, chips:NextNumber(0.03, 0.15), chips:NextNumber(0.4, 1.2))
	end
	for post = 0, 3 do
		for _ = 1, 4 do
			local out = v(-1, 0, chips:NextNumber(-0.4, 1.2)).Unit
			Forms.Chip(batch, "Metal", v(x, chips:NextNumber(0.2, 0.95), first + (gap - first) * post / 5), Vector3.yAxis, out, 0.0198, chips:NextNumber(0.03, 0.12), chips:NextNumber(0.4, 1.1))
		end
	end
	batch.Detail = 0.5
	Shape.Rail(batch, "Yellow", { v(x, 0, -11.2), v(x, 0, FAR + 1) }, 1.03, { Radius = 0.022, Apart = 1.5 })
	for _, z in { -3.4, -6.1, -12.6 } do
		Shape.Pipe(batch, "Red", { v(x, 1.03, z), v(x, 1.03, z - 0.7) }, 0.0245)
	end
	batch.Detail = 1
	-- The broken length, bent out over the edge with a post still on it.
	Kit.Piece(batch)
	Shape.Pipe(batch, "Yellow", { v(x, 1.03, -8.6), v(1.25, 1.0, -9.2), v(1.9, 0.78, -9.8), v(2.7, 0.7, -10.1) }, 0.022, { Bend = 0.4 })
	Shape.Pipe(batch, "Yellow", { v(1.95, 0.78, -9.82), v(2.12, -0.2, -9.66) }, 0.02)
	Shape.Box(batch, "Metal", at(2.12, -0.2, -9.66) * turned(0.2, 0, 0.2), v(0.12, 0.012, 0.12), 0.003)
	-- The thick rail across.
	Kit.Piece(batch)
	local z = LEDGE_FAR + 0.02
	Shape.Pipe(batch, "Yellow", { v(1.28, 0, z), v(1.28, 1.07, z), v(2.2, 1.07, z), v(2.2, 0, z) }, 0.024, { Bend = 0.13 })
	Shape.Pipe(batch, "Yellow", { v(1.28, 0.55, z), v(2.2, 0.55, z) }, 0.018)
	for index = 1, 12 do
		local up = index % 2 == 0
		local side = if index % 4 < 2 then 1.28 else 2.2
		Forms.Chip(batch, if index % 3 == 0 then "Burnt" else "Metal", if up then v(side, chips:NextNumber(0.2, 0.9), z) else v(chips:NextNumber(1.45, 2.05), 1.07, z), if up then Vector3.yAxis else Vector3.xAxis, v(-0.4, if up then 0 else 0.6, if index % 4 == 1 then 1 else -0.5).Unit, 0.024, chips:NextNumber(0.04, 0.14), chips:NextNumber(0.4, 1.1))
	end
	for _, foot in { 1.28, 2.2 } do
		Shape.Cylinder(batch, "Black", at(foot, 0.05, z), 0.045, 0.1, { Bevel = 0.012 })
		Shape.Box(batch, "Metal", at(foot, 0.008, z), v(0.15, 0.016, 0.13), 0.004)
	end
end

-- A torn length of hull seen from far off: curved plate, three frames and what hung on them.
-- Its middle is at the origin, the inside of the curve faces +Z.
--
-- @param eye Where it is seen from, in its own frame: its gold side is turned that way.
function Hull.Torn(batch: Batch, eye: Vector3)
	local random = batch.Random
	local function bent(x: number, y: number, inwards: number): Vector3
		local angle = (y - 0.5) * 1.25
		return v(math.sin(angle) * (RADIUS - inwards), 2.9 - math.cos(angle) * (RADIUS - inwards) + 1, (x - 0.5) * 5.2)
	end
	-- Two halves that broke apart along the middle.
	for _, way in { 1, -1 } do
		Forms.Rag(batch, "White", "Hull", 12, 9, function(x: number, y: number): Vector3
			return bent(0.5 - way * (x - 0.5), 0.5 + way * (y * 0.56 - 0.03), 0.02 * way)
		end, 0.05, 0.6, 0.16)
	end
	for _, x in { 0.24, 0.5, 0.74 } do
		local long = 1.35 * RADIUS * random:NextNumber(0.8, 1.05)
		Forms.Web(batch, "White", function(u: number, w: number, h: number): Vector3
			local y = 0.5 + (u / long - 0.5) * 1.08
			local past = math.max(0, math.abs(y - 0.5) - 0.3) * 5
			return bent(x, y, 0.03 + w) + v(0.2 * past * past, 0, h + (w - 0.14) * past * 0.8 + 0.3 * past * past)
		end, long, 0.28, 0.024, 9, Vector2.new(0.46, 0.4), function(cell: number): (boolean, string?)
			return cell == 3 or cell == 4, if cell == 0 or cell == 8 then "Burnt" else nil
		end)
	end
	for _, one in { { 0.24, 0.02 }, { 0.5, 1 }, { 0.74, 0.03 }, { 0.95, 0.5 } } do
		local tip = bent(one[1], one[2], 0.15)
		Forms.Wires(batch, "Rubber", tip, v(random:NextNumber(-1, 1), 1, 0.4), 1.6, 0.8, 4, 0.014)
	end
	-- What lined it: one long sheet that still hangs on a frame, and a short one.
	Forms.Blanket(batch, Forms.Facing(bent(0.3, 0.86, 0.3), eye, 0.6, 0.5), 1.25, 1.6)
	Forms.Blanket(batch, Forms.Facing(bent(0.72, 0.2, 0.3), eye, -0.6, 0.9), 0.9, 1.0)
end

-- What stands close to the lens of shot 11 alone, right of the astronaut: a tongue of hull
-- torn up through the deck, cables over it, and curled plates beyond the rail. In shot 10 it
-- would stand between the camera and the crate.
local function nearWreck(batch: Batch)
	local random = batch.Random
	-- Deck plate torn up beside the rail and folded back over itself.
	local function tongue(foot: Vector3, across: Vector3, out: Vector3, wide: number, tall: number, bend: number, front: string, back: string)
		Forms.Rag(batch, front, back, 12, 10, function(x: number, y: number): Vector3
			local angle = 0.25 + bend * y * (0.75 + 0.5 * x)
			local radius = tall / bend
			return foot + across.Unit * ((x - 0.5) * wide) + Vector3.yAxis * (radius * (math.sin(angle) - math.sin(0.25))) + out.Unit * (radius * (math.cos(0.25) - math.cos(angle)))
		end, 0.022, 0.4, 0.045)
	end
	tongue(v(0.66, -0.02, -2.0), v(0.9, 0, 0.35), v(0.35, 0, -0.9), 0.75, 0.7, 2.1, "White", "Burnt")
	tongue(v(0.98, -0.02, -1.75), v(0.6, 0, 0.8), v(0.8, 0, -0.6), 0.5, 0.42, 1.6, "White", "Metal")
	-- The skin of the hull, peeled up along the drop beyond the rail.
	local peeled: Patch = {
		Width = 2.4,
		Height = 0.12,
		Step = 0.3,
		At = function(u: number, w: number, h: number): CFrame
			return CFrame.fromMatrix(v(2.5 + 0.35 * w + h, -0.62 + w, -2.3 - u) + v(0.12 * math.sin(u * 3), 0, 0), -Vector3.zAxis, Vector3.yAxis, Vector3.xAxis)
		end,
	}
	Shape.Torn(batch, "Burnt", peeled, { Curl = 0.7, Reach = 0.95, Thickness = 0.016, BackSurface = "White" })
	Shape.Torn(batch, "Metal", peeled, { Curl = -0.5, Reach = 0.4, Thickness = 0.012, BackSurface = "Burnt" })
	-- Close to the lens: with less detail the bends show their straight pieces.
	batch.Detail = 1
	for strand = 0, 5 do
		local off = v(random:NextNumber(-0.03, 0.03), random:NextNumber(-0.03, 0.05), random:NextNumber(-0.03, 0.03))
		Kit.Piece(batch)
		Shape.Cable(batch, if strand % 3 == 2 then "Rubber" elseif strand % 3 == 1 then "Copper" else "Red", {
			v(0.3, 0.02, -1.8) + off * 3,
			v(0.5, 0.72, -1.93) + off,
			v(0.78, 0.98, -2.05) + off,
			v(1.12, 0.62, -2.2) + off * 2,
			v(1.7, 0.42 + random:NextNumber(-0.15, 0.15), -2.45) + off * 4,
			v(2.5, 0.1 + random:NextNumber(-0.3, 0.3), -2.7) + off * 5,
		}, random:NextNumber(0.007, 0.013))
	end
	batch.Detail = 0.5
	-- A rail that runs from beside the lens to where it was torn off, on one post.
	Kit.Piece(batch)
	Shape.Pipe(batch, "Yellow", { v(1.12, 1.03, -0.1), v(1.44, 1.03, -1.5), v(1.52, 1.05, -1.82), v(1.49, 1.17, -2.02) }, 0.026, { Bend = 0.1 })
	Forms.Shard(batch, "Metal", "Burnt", at(1.485, 1.185, -2.03) * turned(0.4, 0.3, 0.5), 0.1, 0.05, 0.003)
	Shape.Pipe(batch, "Yellow", { v(1.41, 0, -1.37), v(1.41, 1.03, -1.37) }, 0.022)
	Shape.Box(batch, "Metal", at(1.41, 0.008, -1.37), v(0.14, 0.016, 0.14), 0.004)
	for index = 1, 9 do
		local t = 0.25 + index * 0.08
		Forms.Chip(batch, if index % 3 == 0 then "Burnt" else "Metal", v(1.12, 1.03, -0.1):Lerp(v(1.44, 1.03, -1.5), t), v(-0.223, 0, 0.975), v(-0.8, random:NextNumber(-0.2, 1.2), -0.18).Unit, 0.0265, random:NextNumber(0.04, 0.14), random:NextNumber(0.4, 1.1))
	end
	Forms.Wires(batch, "Rubber", v(0.72, 1.0, -2.02), v(0.2, 1, -0.4), 0.45, 0.8, 5, 0.004, "Copper")
end

-- Cables, ducts and loops under the ceiling on the left, some of them down.
local function overhead(batch: Batch, dressed: Batch)
	local random = batch.Random
	batch.Detail, dressed.Detail = 0.5, 0.5
	for index, degrees in { 146, 142, 137, 131 } do
		Kit.Piece(batch)
		local line = {}
		local z = NEAR
		while z >= FAR do
			table.insert(line, on(degrees, z, 0.42 + 0.02 * (index % 2)))
			z -= 4.4
		end
		Shape.Pipe(batch, ({ "Metal", "Copper", "Rubber", "Metal" })[index], line, 0.05 - index * 0.007, { Sides = 10, Caps = false })
	end
	for index = 0, 9 do
		local z = 3 - index * 1.9
		local a, b = on(random:NextNumber(96, 128), z, 0.4), on(random:NextNumber(84, 120), z - random:NextNumber(0.8, 1.8), 0.4)
		Kit.Piece(dressed)
		Shape.Cable(dressed, if index % 3 == 0 then "Red" else "Rubber", { a, b }, random:NextNumber(0.008, 0.016), random:NextNumber(0.25, 0.8))
		if index % 2 == 0 then
			Forms.Wires(dressed, "Rubber", on(upper(z) + 8, z, 0.3), v(0.6, -1, 0), 1.3, 0.6, 4, 0.007, "Copper")
		end
	end
end

-- The end of the whole tunnel: a dark wall with a door in it, dead tubes over it and a lamp
-- on the floor to either side. It must stay darker than what is in front of it.
local LOBBY_LAMPS = { -0.85, 2.6 }
local function lobby(batch: Batch)
	local back = FAR + 0.3
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", at(AXIS.X, AXIS.Y, FAR), v(8, 8, 0.2), 0.02)
	local door = at(0, 1.05, back)
	Shape.Doorway(batch, door, 1.0, 2.05, { Surface = "Metal", Depth = 0.4 })
	Kit.Piece(batch)
	Shape.Box(batch, "Orange", door * at(0, 0, -0.12), v(1.0, 2.05, 0.06), 0.02)
	Shape.Panel(batch, "Black", door * at(0, 0.45, -0.09), 0.42, 0.28, { Rim = 0.04, RimSurface = "Metal", Screws = 0 })
	Shape.Box(batch, "LampAmber", door * at(0, 1.24, 0.12), v(0.5, 0.07, 0.08), 0.02)
	local wallPatch = Shape.FlatPatch(at(AXIS.X, AXIS.Y, FAR + 0.1), 7, 6)
	Kit.Greeble.Cover(batch, Kit.Greeble.Part(wallPatch, 2.0, 1.4, 6.6, 4.9), { Scale = 1.1, Density = 0.4, Panels = { "Metal", "Metal", "Burnt" }, LampChance = 0 })
	-- What stands out from it: posts, a duct with its clamps and boxes of several depths. The lamps on
	-- the floor and the hauler graze them, and their shadows and lit edges give the wall its depth.
	for index = 0, 3 do
		Kit.Piece(batch)
		Shape.Box(batch, "Metal", at(1.0 + index * 1.35, 1.9, FAR + 0.25), v(0.14, 3.8, 0.3), 0.03)
	end
	for index, y in { 1.35, 2.45, 3.3 } do
		Shape.Box(batch, "Hull", at(3.0, y, FAR + 0.2), v(4.2, 0.1, 0.2), 0.02)
		Shape.Pipe(batch, if index == 2 then "Copper" else "Metal", { v(0.85, y - 0.22, FAR + 0.36), v(2.2 + index * 0.5, y - 0.22, FAR + 0.36), v(2.2 + index * 0.5, 0.1, FAR + 0.36) }, 0.05, { Bend = 0.15, Sides = 8 })
	end
	for _ = 1, 11 do
		local wide, tall, deep = batch.Random:NextNumber(0.25, 0.7), batch.Random:NextNumber(0.2, 0.55), batch.Random:NextNumber(0.15, 0.42)
		Kit.Piece(batch)
		Shape.Box(batch, if batch.Random:NextNumber() < 0.3 then "Hull" else "Metal", at(batch.Random:NextNumber(1.2, 4.9), batch.Random:NextNumber(0.4, 3.4), FAR + 0.1 + deep / 2), v(wide, tall, deep), 0.025)
	end
	Mark.Text(batch, wallPatch, 1.3, 3.75, "LOCK 4", { Height = 0.2, Lift = 0.01 })
	for index = 0, 2 do
		Shape.Box(batch, "LampOff", at(1.6 + index * 1.4, 3.9, FAR + 0.7), v(0.9, 0.05, 0.12), 0.02)
	end
	-- A sooty plate behind the lamp beside the door: the bare metal would mirror its light straight
	-- into the lens of shot 10.
	Shape.Box(batch, "Burnt", at(-1.05, 0.8, FAR + 0.12), v(0.95, 1.6, 0.06), 0.01)
	for _, x in LOBBY_LAMPS do
		-- These two look into the lens, and a bright dish would mirror their own light into it.
		footLamp(batch, at(x, 0, back + 0.25) * turned(0, -math.pi / 2, 0), true, true)
	end
	Shape.Box(batch, "DiamondPlate", at(AXIS.X, -0.03, FAR + 1.6), v(7.2, 0.05, 3.2), 0.01)
end

-- The bays whose foot lamp burns: every other one, so that dark deck lies between their pools.
local LIT: { [number]: boolean } = { [4] = true, [6] = true, [8] = true, [10] = true, [12] = true, [14] = true, [17] = true }
-- The bays whose lamp also lights what is round it, by shot. The film may burn 16 lamps at
-- once, so each shot has those it sees and the rest only glow.
local BURNS: { [number]: { number } } = { [10] = { 4, 6, 8, 10, 12, 14, 17 }, [11] = { 4, 6, 8 } }
-- The same for the lamps on the right wall past the tear, counted from there.
local FAR_BURNS: { [number]: { number } } = { [10] = {}, [11] = { 1, 2, 4 } }
-- Past this one the tubes are dead: from the walkway they lie one behind the other, and
-- together burn a hole in the picture.
local FAR_LIT = 2
local AMBER = Color3.new(1, 0.56, 0.25)

-- A lamp of the hull and the one shot it burns in, or none for both.
export type Lamp = { Light: Light, Shot: number? }
-- `Loose` are those with a bad contact.
-- `Near` is what only shot 11 shows.
-- `Fill` are the sides of the ribs that look at the planet, with how strongly it lights them.
export type Lamps = { All: { Lamp }, Loose: { Light }, Near: { [string]: MeshPart }, Fill: { { Part: MeshPart, Glow: number } } }

-- Builds the hull and answers its lamps, nearest first.
function Hull.Build(parent: Instance, origin: CFrame): Lamps
	local model = Instance.new("Model")
	model.Name = "Hull"
	model.Parent = parent

	local shell = Kit.Batch(1, 31)
	skin(shell)
	tear(shell)
	task.wait()

	local ribs, rags = Kit.Batch(0.6, 32), Kit.Batch(1, 33)
	frames(ribs, rags)
	task.wait()

	local lining = Kit.Batch(1, 34)
	local index, z = 0, NEAR - 0.8
	local past = 0
	-- Where a lamp stands in a bay, to the left and past the tear to the right.
	local feet: { Vector3 }, sills: { Vector3 } = {}, {}
	while z - BAY > FAR do
		index += 1
		lining.Detail = if index < FIRST_BAY then 0.3 elseif z > -14 then 0.5 else 0.3
		bay(lining, index, z, z - BAY)
		local foot = v(WALK_LEFT + 0.1, 0, z - BAY / 2)
		footLamp(lining, at(foot), LIT[index] == true)
		feet[index] = foot + v(0.24, 0.22, 0)
		if z <= TEAR_END then
			past += 1
			lining.Detail = 0.5
			starboard(lining, past, z, z - BAY)
			lining.Detail = 0.4
			local sill = on(-25.5, z - BAY / 2, 0.24)
			footLamp(lining, at(sill) * turned(0, math.pi, 0), past <= FAR_LIT)
			sills[past] = sill + v(-0.4, 0.35, 0)
		end
		z -= BAY
	end
	task.wait()

	local deck, tread = Kit.Batch(1, 35), Kit.Batch(1, 37)
	floor(deck, tread)
	-- The foil before the feet of shot 10 lies under its key lamp, so it is a part of its own that can be
	-- darker. It shares the numbers of the rags, or all that comes after it would break another way.
	local foil = Kit.Batch(1, 39)
	foil.Random = rags.Random
	ledge(deck, rags, foil)
	rails(deck)
	overhead(deck, rags)
	task.wait()
	wreck(rags)
	litter(deck, rags)
	local hall = Kit.Batch(0.3, 36)
	lobby(hall)
	local jobs: { () -> () } = {}
	local batches: { [string]: Batch } = { Shell = shell, Frames = ribs, Lining = lining, Deck = deck, Tread = tread, Lobby = hall, Rags = rags }
	for name, batch in batches do
		-- Each light with shadows draws all that casts them. The lining lies flat before the shell,
		-- which casts for both, and nothing stands behind the lobby.
		local casts = name ~= "Lining" and name ~= "Lobby" and name ~= "Tread"
		table.insert(jobs, function()
			Forms.Put(batch, model, origin, { Name = name, Shadow = casts, Tints = WORN[name], Glows = if name == "Deck" then { LampWhite = 1.5 } elseif name == "Lining" then { LampAmber = 2.4 } else nil })
		end)
	end
	-- The planet is as wide as the tear and lights every rib a little, which no lamp of the sixteen can.
	-- So the sides that look at it glow faintly in its colour, in three steps. It stands low on the
	-- right: the left of a rib gets more than its top, and the ribs past the tear less and less.
	local planet = v(0.8, -0.56, -0.2).Unit
	local function gets(normal: Vector3, place: Vector3): number
		local web = math.max(normal.Z, 0) * (0.3 - 0.25 * place.X / RADIUS)
		return math.max(normal:Dot(planet), web) * math.clamp(1 + (place.Z - TEAR_END) / 14, 0.25, 1)
	end
	local fill: { { Part: MeshPart, Glow: number } } = {}
	local function glows(batch: Batch, name: string, least: number, most: number, glow: number, share: (normal: Vector3, place: Vector3) -> number)
		local seen = Forms.Lit(batch, "White", share, least, most)
		table.insert(jobs, function()
			local part = Forms.Put(seen, model, origin, { Name = name, Shadow = name == "Frames", Tints = WORN[name] }).White
			part.EmissiveTint = Color3.new(0.45, 0.64, 1)
			table.insert(fill, { Part = part, Glow = glow })
		end)
	end
	glows(ribs, "Frames", 0.5, 2, 0.034, gets)
	glows(ribs, "Frames", 0.25, 0.5, 0.022, gets)
	glows(ribs, "Frames", 0.1, 0.25, 0.011, gets)
	-- The plates of the roof stay under the ribs, and the walls have lamps enough.
	glows(lining, "Lining", 0.15, 2, 0.012, function(normal: Vector3, place: Vector3): number
		return if normal.Y < -0.3 then gets(normal, place) else 0
	end)
	table.insert(jobs, function()
		local sheet = Forms.Put(foil, model, origin, { Name = "Rags", Tints = { Foil = Color3.new(0.5, 0.34, 0.2), Cloth = Color3.new(0.3, 0.29, 0.27), Burnt = Color3.new(0.8, 0.8, 0.8) } })
		sheet.Foil:SetMaterialParameter("dirt", 1)
	end)
	local near: { [string]: MeshPart } = {}
	table.insert(jobs, function()
		local batch = Kit.Batch(1, 38)
		nearWreck(batch)
		near = Forms.Put(batch, model, origin, { Name = "Near", Shadow = false, Tints = WORN.Near })
	end)
	Kit.Together(jobs)

	-- At most one here casts shadows in a shot: each draws the whole set again.
	local lamps: Lamps = { All = {}, Loose = {}, Near = near, Fill = fill }
	local function lamp(shot: number?, place: Vector3, colour: Color3, bright: number, range: number): Light
		local light = Kit.Lamp(model, origin * at(place), colour, bright, range)
		table.insert(lamps.All, { Light = light, Shot = shot })
		return light
	end
	local function spot(shot: number?, from: Vector3, to: Vector3, colour: Color3, angle: number, bright: number, range: number, shadows: boolean)
		local light = Kit.Lamp(model, origin * CFrame.lookAt(from, to), colour, bright, range, { Angle = angle, Shadows = shadows })
		table.insert(lamps.All, { Light = light, Shot = shot })
	end
	for shot, bays in BURNS do
		for order, number in bays do
			local light = lamp(shot, feet[number], AMBER, Hull.FootBright[shot], if shot == 10 then 2.8 else 2.3)
			if order == 2 then
				table.insert(lamps.Loose, light)
			end
		end
	end
	for shot, bays in FAR_BURNS do
		for _, number in bays do
			lamp(shot, sills[number], AMBER, 1.9, 3.7)
		end
	end
	for index, x in LOBBY_LAMPS do
		lamp(if index == 1 then nil else 10, v(x, 0.4, FAR + 1.3), Color3.fromRGB(255, 166, 88), 2.2, 2.9)
	end
	-- The work light on the deck. It lies low and looks at the camera, so nearly all it gives the deck
	-- is glare: weak, or the slots and stripes before it are lost.
	for shot, bright in { [10] = 1, [11] = 0.4 } do
		spot(shot, (FLOODLIGHT * at(0, 0.2, 0.06)).Position, (FLOODLIGHT * at(0, 0.1, 1)).Position, Color3.fromRGB(255, 226, 190), 130, bright, 6, false)
	end
	-- A lost one that lies in the bottom of the hull and lights the torn shell.
	lamp(nil, v(2.1, -1.2, -12.4), Color3.fromRGB(255, 214, 168), 5, 4.5)
	-- The torn end of the ledge, which passes the right edge of shot 11 as it begins. It hangs over
	-- the rails there: from below or beside them they mirror it into the camera as a white streak.
	lamp(11, v(2, 2.2, -0.9), Color3.fromRGB(255, 196, 140), 2, 2.8)
	-- What the far wreck of shot 11 catches.
	lamp(11, v(10.5, 5.5, -5), Color3.fromRGB(190, 214, 255), 14, 11)
	-- A work light on the ribs behind the camera, for the crate and whoever moves it. It has the
	-- shadow of the shot: that of the palm on the crate, and of the boots on the ledge.
	spot(10, v(-0.45, 3.55, 1.95), v(2.2, 0.7, -2), Color3.new(1, 0.72, 0.46), 60, 3.3, 14, true)
	-- The key only grazes the side with the name, so a weak one under the drone looks at that. It is
	-- mirrored down and away from the camera.
	spot(10, v(3.35, 2.15, -0.15), v(2.87, 1.1, -1.4), Color3.new(1, 0.84, 0.64), 58, 0.35, 4, false)
	-- What the planet throws up through the tear: the blue edge on suit, crate and ribs.
	spot(10, v(8.5, -0.6, -5.5), v(0.8, 1.6, -4.5), Color3.fromRGB(116, 164, 255), 74, 45, 16, false)
	-- In 11 it comes from further ahead, so that it draws only the edge of who walks away from the
	-- camera. Nothing stands between it and the walkway, so it needs no shadow.
	spot(11, v(6.4, 1.5, -8.6), v(0.6, 1.15, -4.8), Color3.fromRGB(116, 164, 255), 40, 65, 14, false)
	-- The key of 11: a warm lamp behind the crate and above it, that looks over its edge at whoever
	-- holds it. So visor, chest and hands are lit from where they face, and the crate's front is not.
	spot(11, v(-0.75, 2.5, -4.2), v(0.2, 0.75, -3.5), Color3.new(1, 0.66, 0.38), 62, 3.4, 7, true)
	-- The lamp beside the camera of 11 that makes the crate its bright thing, and reaches the one who
	-- holds it. Its cone meets the deck only at the boots. Nearly white, or the crate's yellow turns
	-- to brown.
	spot(11, v(0.45, 2.1, -0.8), v(-0.42, 1.16, -3.1), Color3.new(1, 0.86, 0.67), 54, 3.5, 6, false)
	return lamps
end

return Hull
