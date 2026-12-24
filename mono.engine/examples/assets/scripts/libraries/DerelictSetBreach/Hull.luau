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

local Hull = { Radius = RADIUS, Axis = AXIS, Bay = BAY, Far = FAR }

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
		local ragged: { number } = {}
		for index = 0, 14 do
			ragged[index] = random:NextNumber(0.6, 1.05)
		end
		Kit.Piece(batch)
		Forms.Sheet(batch, if top then "White" else "Hull", if top then "Hull" else "White", 14, 10, function(x: number, y: number): Vector3
			local reach = long * ragged[math.floor(x * 14 + 0.5)]
			local angle = bend * y * (0.7 + 0.5 * x)
			local radius = reach / bend
			local place = base + along * (radius * math.sin(angle)) + inwards * (radius * (1 - math.cos(angle)))
			return place + v(0, 0, z + (x - 0.5) * wide * (1 - 0.35 * y) + 0.05 * math.sin(y * 9 + x * 4))
		end, 0.014, nil, 0.25)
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

-- One frame: a web with oval holes and a flange on its inner edge, from `low` to `high`
-- degrees. Past `sound` it is bent out of its plane, up to `wild` metres at its end.
local function frame(batch: Batch, z: number, low: number, high: number, sound: number?, wild: Vector3?)
	local deep = 0.34
	local long = rad(high - low) * RADIUS
	local begins = if sound ~= nil then sound else high
	local throw = wild or Vector3.zero
	local flips = if begins > low and sound ~= nil and throw.Z < 0 then true else false
	local function place(u: number, w: number, h: number): Vector3
		local degrees = low + (high - low) * u / long
		local past = if sound == nil then 0 elseif flips then math.max(0, (begins - degrees) / (begins - low)) else math.max(0, (degrees - begins) / math.max(high - begins, 1))
		return on(degrees, z + h, 0.04 + w) + v(throw.X, throw.Y, math.abs(throw.Z)) * (past * past) + v(0, 0, 0.12 * past * math.sin(past * 7))
	end
	Kit.Piece(batch)
	Forms.Web(batch, "White", place, long, deep, 0.02, math.max(2, math.round(long / 0.62)), Vector2.new(0.52, 0.42))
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
	local index = 0
	local z = NEAR - 0.8
	while z > FAR + 0.5 do
		index += 1
		batch.Detail = if z > -5 then 0.75 elseif z > -11 then 0.5 else 0.3
		dressed.Detail = if z > -4 then 1 else 0.4
		if z > TEAR_END then
			-- Broken a little past the skin. Every third one hangs far out over the planet.
			local free = if index % 3 == 1 then upper(z) - random:NextNumber(34, 58) else upper(z) - random:NextNumber(4, 20)
			frame(batch, z, free, 204, upper(z) + 6, v(random:NextNumber(0.1, 0.7), random:NextNumber(-0.5, 0.2), -random:NextNumber(0.1, 0.8)))
			frame(batch, z, 204, lower(z) + random:NextNumber(2, 26), lower(z) - 6, v(random:NextNumber(0, 0.5), random:NextNumber(-0.4, 0.2), random:NextNumber(0.1, 0.6)))
			-- What hung on its end: a rag of plate, foil and wires.
			local tip = on(free, z, 0.2)
			for _ = 1, 3 do
				Forms.Shard(dressed, "White", "Burnt", at(tip + Forms.Anywhere(random) * 0.2) * turned(random:NextNumber(0, 6), random:NextNumber(0, 6), 0), random:NextNumber(0.25, 0.55), random:NextNumber(0.15, 0.3), 0.012)
			end
			Forms.Wires(dressed, "Rubber", tip, v(0.4, -1, 0.2), 0.9, 0.7, 5, 0.006, "Copper")
			if index % 3 == 1 then
				Forms.Crumple(dressed, "Foil", at(tip) * turned(0, random:NextNumber(0, 6), math.pi), 0.5, 0.6, 0.05)
			end
		else
			frame(batch, z, 70, 430)
		end
		z -= BAY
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
	local function panel(surface: string, low: number, high: number, inwards: number, screws: boolean)
		local patch = wall(low, high, from, to, inwards)
		Kit.Piece(batch)
		Shape.Plate(batch, surface, patch, 0.008, 0.008, patch.Width - 0.008, patch.Height - 0.008, 0.02, 0.006)
		if screws then
			for _, u in { 0.05, patch.Width - 0.05 } do
				for step = 0, 4 do
					Shape.Screw(batch, "Metal", patch.At(u, 0.06 + (patch.Height - 0.12) * step / 4, 0.02), 0.011)
				end
			end
		end
		return patch
	end
	local close = zNear > -9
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
	if whole then
		-- The far tunnel is lined on its right side too, coarsely.
		panel("White", 60, 20, 0.1, false)
		panel("Orange", 19, -2, 0.1, false)
		panel("White", -3, -24, 0.1, false)
	end

	local middle = (zNear + zFar) / 2
	if PEELED[index] then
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

-- A caged lamp that lies at the foot of the wall. The glass is a part of its own surface, so
-- all lamps are one draw.
local function footLamp(batch: Batch, place: CFrame, burns: boolean)
	Kit.Piece(batch)
	Shape.Box(batch, "Black", place * at(0, 0.03, 0), v(0.17, 0.06, 0.4), 0.012)
	Shape.Box(batch, "Metal", place * at(-0.06, 0.13, 0), v(0.05, 0.18, 0.4), 0.01)
	Shape.Box(batch, if burns then "LampAmber" else "Black", place * at(0.0, 0.115, 0), v(0.08, 0.09, 0.32), 0.02)
	for step = -2, 2 do
		local z = step * 0.075
		Shape.Pipe(batch, "Metal", { (place * at(-0.05, 0.21, z)).Position, (place * at(0.075, 0.2, z)).Position, (place * at(0.085, 0.03, z)).Position }, 0.006, { Bend = 0.03, Sides = 6 })
	end
	Shape.Pipe(batch, "Metal", { (place * at(0.084, 0.12, -0.17)).Position, (place * at(0.084, 0.12, 0.17)).Position }, 0.006, { Sides = 6 })
end

-- The floor: grating and tread plates on beams with holes, and paint on them.
local function floor(batch: Batch)
	local random = batch.Random
	local top = Shape.FlatPatch
	local tile = 0.8
	local z = NEAR
	local row = 0
	while z - tile > FAR do
		row += 1
		local near = z > -6.5
		batch.Detail = if near then 1 else 0.3
		local columns = { { WALK_LEFT, -0.45, "Grating" }, { -0.45, 0.35, "DiamondPlate" }, { 0.35, WALK_RIGHT, "Grating" } }
		for index, column in columns do
			local left, right, surface = column[1] :: number, column[2] :: number, column[3] :: string
			-- A few are gone and show the beams, away from where the astronaut walks.
			if index == 1 and row % 9 == 5 then
				continue
			end
			local lift = if index == 1 and row % 7 == 3 then rad(random:NextNumber(2, 5)) else 0
			local ground = top(at((left + right) / 2, -0.02, z - tile / 2) * turned(-math.pi / 2, 0, 0) * turned(0, lift, 0), right - left, tile)
			Kit.Piece(batch)
			Shape.Plate(batch, surface, ground, 0.006, 0.006, right - left - 0.006, tile - 0.006, 0.02, 0.004)
			if near then
				for _, u in { 0.04, right - left - 0.04 } do
					for _, w in { 0.05, tile - 0.05 } do
						Shape.Screw(batch, "Metal", ground.At(u, w, 0.02), 0.012)
					end
				end
				-- Grating sits in a frame of flat bar.
				if surface == "Grating" then
					Shape.Plate(batch, "Metal", ground, 0.006, 0.006, right - left - 0.006, 0.05, 0.026, 0.004)
					Shape.Plate(batch, "Metal", ground, 0.006, 0.05, 0.05, tile - 0.006, 0.026, 0.004)
					Shape.Plate(batch, "Metal", ground, right - left - 0.05, 0.05, right - left - 0.006, tile - 0.006, 0.026, 0.004)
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
local function ledge(batch: Batch, dressed: Batch)
	local random = batch.Random
	batch.Detail = 1
	local tile = 0.65
	local rows = math.round((LEDGE_NEAR - LEDGE_FAR) / tile)
	for row = 0, rows - 1 do
		local z = LEDGE_FAR + (row + 0.5) * tile
		for column = 0, 1 do
			local x = WALK_RIGHT + 0.06 + (column + 0.5) * 0.6
			local torn = column == 1 and (row == 5 or row == 7)
			local tilt = if torn then turned(random:NextNumber(-0.25, 0.05), 0, -random:NextNumber(0.15, 0.4)) else CFrame.identity
			local ground = Shape.FlatPatch(at(x, if torn then -0.1 else -0.02, z) * tilt * turned(-math.pi / 2, 0, 0), 0.6, tile)
			Kit.Piece(batch)
			Shape.Plate(batch, if (row + column) % 3 == 0 then "White" elseif (row + column) % 3 == 1 then "Grating" else "DiamondPlate", ground, 0.006, 0.006, 0.594, tile - 0.006, 0.02, 0.004)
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
	Shape.Torn(dressed, "White", lip, { Curl = 0.5, Reach = 0.65, Thickness = 0.014, BackSurface = "Burnt" })
	Shape.Torn(dressed, "Burnt", lip, { Curl = -0.8, Reach = 0.5, Thickness = 0.01 })
	for index = 0, 6 do
		local z = LEDGE_FAR + 0.3 + index * 0.95
		Forms.Crumple(dressed, "Foil", at(LEDGE_RIGHT - 0.1, -0.06, z) * turned(0, random:NextNumber(-0.5, 0.5), 0) * turned(0, 0, -math.pi / 2 - random:NextNumber(0, 0.9)), 0.55, random:NextNumber(0.3, 0.6), 0.05)
		Forms.Wires(dressed, "Rubber", v(LEDGE_RIGHT - 0.05, -0.05, z), v(1, 0.35, 0), 0.8, 0.9, 4, 0.005, "Copper")
	end
	-- The thick red bundle that lies over the plates and goes off the edge.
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
end

-- The yellow rail: whole along the walkway but for one gap, with red sleeves on it, and a
-- thick one across the far end of the ledge, which the astronaut holds in shot 10.
local function rails(batch: Batch)
	local x = 1.0
	Shape.Rail(batch, "Yellow", { v(x, 0, LEDGE_FAR - 0.25), v(x, 0, -8.6) }, 1.03, { Radius = 0.022, Apart = 1.28 })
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
	for _, foot in { 1.28, 2.2 } do
		Shape.Cylinder(batch, "Black", at(foot, 0.05, z), 0.045, 0.1, { Bevel = 0.012 })
		Shape.Box(batch, "Metal", at(foot, 0.008, z), v(0.15, 0.016, 0.13), 0.004)
	end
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
	Kit.Greeble.Cover(batch, Kit.Greeble.Part(wallPatch, 2.0, 1.4, 6.6, 4.9), { Scale = 1.1, Density = 0.4, Panels = { "Metal", "Sage", "Burnt" }, LampChance = 0 })
	Mark.Text(batch, wallPatch, 1.3, 3.75, "LOCK 4", { Height = 0.2, Lift = 0.01 })
	for index = 0, 2 do
		Shape.Box(batch, "LampOff", at(1.6 + index * 1.4, 3.9, FAR + 0.7), v(0.9, 0.05, 0.12), 0.02)
	end
	for _, x in LOBBY_LAMPS do
		footLamp(batch, at(x, 0, back + 0.25) * turned(0, -math.pi / 2, 0), true)
	end
	Shape.Box(batch, "DiamondPlate", at(AXIS.X, -0.03, FAR + 1.6), v(7.2, 0.05, 3.2), 0.01)
end

-- The bays whose foot lamp still burns, two thirds of them do not.
local ALIVE: { [number]: boolean } = { [2] = true, [4] = true, [5] = true, [9] = true, [10] = true, [13] = true, [15] = true, [17] = true }

export type Lamps = { Foot: { PointLight }, Far: { Light } }

-- Builds the hull and answers its lamps, nearest first.
function Hull.Build(parent: Instance, origin: CFrame): Lamps
	local model = Instance.new("Model")
	model.Name = "Hull"
	model.Parent = parent

	local shell = Kit.Batch(1, 31)
	skin(shell)
	tear(shell)

	local ribs, rags = Kit.Batch(0.6, 32), Kit.Batch(1, 33)
	frames(ribs, rags)

	local lining = Kit.Batch(1, 34)
	local lamps: Lamps = { Foot = {}, Far = {} }
	local index, z = 0, NEAR - 0.8
	local places: { Vector3 } = {}
	while z - BAY > FAR do
		index += 1
		lining.Detail = if z > -7 then 1 elseif z > -14 then 0.5 else 0.25
		bay(lining, index, z, z - BAY)
		local place = v(WALK_LEFT + 0.1, 0.0, z - BAY / 2)
		footLamp(lining, at(place), ALIVE[index] == true)
		if ALIVE[index] then
			table.insert(places, place + v(0.24, 0.24, 0))
		end
		z -= BAY
	end
	task.wait()

	local deck = Kit.Batch(1, 35)
	floor(deck)
	ledge(deck, rags)
	rails(deck)
	overhead(deck, rags)
	wreck(rags)
	local hall = Kit.Batch(0.3, 36)
	lobby(hall)
	local jobs: { () -> () } = {}
	local batches: { [string]: Batch } = { Shell = shell, Frames = ribs, Lining = lining, Deck = deck, Lobby = hall, Rags = rags }
	for name, batch in batches do
		-- Each light with shadows draws all that casts them. The lining lies flat before the shell,
		-- which casts for both, and nothing stands behind the lobby.
		local casts = name ~= "Lining" and name ~= "Lobby"
		table.insert(jobs, function()
			Forms.Put(batch, model, origin, { Name = name, Shadow = casts })
		end)
	end
	Forms.Together(jobs)

	-- Lights sit on small unseen parts of their own.
	-- None casts shadows: a point light has six of them, and each draws the whole set again.
	local function lamp(place: Vector3, colour: Color3, bright: number, range: number): PointLight
		local holder = Instance.new("Part")
		holder.Name = "LightHolder"
		holder.Size = Vector3.one * 0.02
		holder.Transparency = 1
		holder.Anchored = true
		holder.CanCollide = false
		holder.CastShadow = false
		holder.CFrame = origin * at(place)
		holder.Parent = model
		local light = Instance.new("PointLight")
		light.Color = colour
		light.Brightness = bright
		light.Range = range
		light.Shadows = false
		light.Parent = holder
		return light
	end
	for _, place in places do
		table.insert(lamps.Foot, lamp(place, Color3.fromRGB(255, 172, 98), 3.2, 3.8))
	end
	for _, x in LOBBY_LAMPS do
		table.insert(lamps.Far, lamp(v(x, 0.3, FAR + 0.9), Color3.fromRGB(255, 166, 88), 2.2, 2.6))
	end
	local function spot(from: Vector3, to: Vector3, colour: Color3, angle: number, bright: number, range: number, shadows: boolean)
		local mount = Instance.new("Part")
		mount.Name = "LightHolder"
		mount.Size = Vector3.one * 0.02
		mount.Transparency = 1
		mount.Anchored = true
		mount.CanCollide = false
		mount.CastShadow = false
		mount.CFrame = origin * CFrame.lookAt(from, to)
		mount.Parent = model
		local light = Instance.new("SpotLight")
		light.Face = Enum.NormalId.Front
		light.Color, light.Angle, light.Brightness, light.Range = colour, angle, bright, range
		light.Shadows = shadows
		light.Parent = mount
		table.insert(lamps.Far, light)
	end
	-- A work light on the ribs behind the camera, for the crate and whoever moves it.
	spot(v(-0.45, 3.55, 1.95), v(2.6, 1.1, -2), Color3.fromRGB(255, 214, 172), 48, 3, 9, false)
	-- What the planet throws up through the tear: the blue edge on suit, crate and ribs.
	spot(v(8.5, -0.6, -5.5), v(0.8, 1.6, -4.5), Color3.fromRGB(116, 164, 255), 74, 45, 16, true)
	return lamps
end

return Hull
