--!strict
-- What floats about the queen: the ring of shards that is always there, the fan of rapiers behind the throne, and what
-- one cast throws out: larger shards, snowflakes that open, petals, and the orb she gathers the light in.
--
-- All places are in drawn metres. A piece is where a formula says it is at this moment, so nothing is carried from one
-- frame to the next.

local Beat = require(script.Parent.Beat)
local Pieces = require(script.Parent.Pieces)

local Court = {}
Court.__index = Court

local v = Vector3.new
local TURN = 2 * math.pi

type Orbiting = {
	Thing: Pieces.Thing,
	Angle: number, -- from the front
	Far: number,
	Low: number, -- its height over the dais at her sides
	High: number, -- and behind the throne
	Axis: Vector3,
	Lean: CFrame,
	Rate: number,
	Spins: number, -- whole tumbles in a cast
}
type Thrown = {
	Thing: Pieces.Thing,
	To: Vector3,
	Lean: CFrame,
	Axis: Vector3,
	Wait: number,
	Sinks: number, -- when it begins to melt
}
type Flake = { Thing: Pieces.Thing, At: Vector3, Lean: CFrame, Wait: number, Spin: number, Sinks: number }
type Petal = { Thing: Pieces.Thing, Way: Vector3, Axis: Vector3, Phase: number, Sinks: number }
type Rapier = { Thing: Pieces.Thing, Side: number, Row: number, Phase: number }

export type Court = typeof(setmetatable(
	{} :: {
		_scale: number,
		_seat: Vector3,
		_orbit: { Orbiting },
		_snow: { Orbiting },
		_thrown: { Thrown },
		_flakes: { Flake },
		_petals: { Petal },
		_rapiers: { Rapier },
		_orb: Pieces.Thing,
	},
	Court
))

-- How long each shard is at size 1.
local LONG: { [string]: number } = { a = 0.45, b = 0.8, c = 1.2 }

-- The ring at rest: kind, length, angle from the front in degrees, distance, height at her sides, height behind. Four
-- long ones stand a quarter apart, a middling one between each two, and small ones keep them company.
local RING = {
	{ "c", 1.2, 45, 3.9, 0.8, 4.3 }, { "a", 0.34, 57, 3.5, 0.5, 3.4 }, { "a", 0.26, 66, 4.2, 1.5, 5.0 },
	{ "b", 0.68, 90, 3.5, 1.1, 4.9 }, { "a", 0.3, 113, 4.0, 0.6, 3.7 },
	{ "c", 1.1, 135, 3.8, 0.9, 4.4 }, { "a", 0.36, 158, 3.4, 1.6, 5.3 },
	{ "b", 0.62, 180, 3.5, 1.0, 4.8 }, { "a", 0.28, 204, 4.1, 0.5, 3.6 },
	{ "c", 1.2, 225, 3.9, 0.8, 4.2 }, { "a", 0.32, 246, 3.5, 1.5, 5.1 },
	{ "b", 0.7, 270, 3.5, 1.1, 4.9 }, { "c", 1.05, 315, 3.8, 0.9, 4.4 }, { "a", 0.34, 337, 3.4, 0.6, 3.5 },
}

-- The hoop a cast throws up round her, standing towards the visitor: kind, length, angle from her left hand's side going
-- up in degrees, how far out against the hoop, and how far before her. The long ones hang low and at the sides, small ones
-- over her, and none before her or her skirt.
local HOOP = {
	{ "c", 1.55, -27, 1.05, 1.2 }, { "b", 0.75, -9, 1.26, 0.6 }, { "c", 1.2, 8, 1.0, 0.2 }, { "a", 0.45, 21, 1.32, -0.3 },
	{ "b", 0.7, 35, 1.05, -0.4 }, { "a", 0.35, 49, 1.22, -0.6 }, { "a", 0.5, 67, 1.08, -0.7 }, { "a", 0.32, 91, 1.2, -0.8 },
	{ "b", 0.55, 111, 1.06, -0.7 }, { "a", 0.42, 127, 1.26, -0.6 }, { "b", 0.9, 146, 1.02, -0.4 }, { "a", 0.36, 160, 1.32, 0 },
	{ "c", 1.05, 176, 1.0, 0.3 }, { "b", 0.65, 189, 1.26, 0.7 }, { "c", 1.7, 206, 1.05, 1.1 }, { "a", 0.5, 220, 1.32, 1.4 },
	{ "c", 1.15, 230, 1.1, 1.2 }, { "a", 0.4, 239, 1.35, 1.5 }, { "b", 0.75, 197, 1.5, 0.5 }, { "a", 0.42, 79, 1.36, -0.8 },
	{ "b", 0.7, -17, 1.5, 0.4 }, { "c", 1.3, 313, 1.12, 1.2 }, { "a", 0.4, 322, 1.4, 1.5 }, { "b", 0.6, 331, 1.55, 0.9 },
}

-- Where the snowflakes of a cast open, from the place where she stands, and how wide they are. The last ones hang over
-- the great medallion, where the visitor is.
local OPEN = {
	{ v(-3.5, 4.4, 0.1), 1.7 }, { v(3.2, 4.9, 0), 1.2 }, { v(4.4, 1.5, 1.3), 1.9 }, { v(-4.6, 2.3, 1.1), 1.4 },
	{ v(2.2, 0.75, 1.9), 0.8 }, { v(-1.7, 5.7, -0.4), 0.8 }, { v(5.9, 4.6, 0.4), 1.0 }, { v(-6.1, 5.0, 0.6), 1.0 },
	{ v(-2.9, 2.2, 14.2), 1.0 }, { v(3.6, 3.4, 12.6), 1.3 }, { v(-4.6, 4.4, 10.8), 1.5 }, { v(1.7, 5.4, 9.4), 1.1 },
}
-- Not all of one light.
local CYAN = { Color3.fromRGB(235, 250, 255), Color3.fromRGB(255, 255, 255), Color3.fromRGB(205, 238, 255) }
-- How high the ring passes before her, over the dais.
local OVER = 3.5
-- The lances behind her and the small flakes of the ring shine less than what else is round her.
local QUIET = Color3.fromRGB(150, 172, 190)
-- The flakes are cut from her own ice: the large ones a cast opens, and the small ones of the ring, where the smallest have
-- the fewest twigs.
local OPENS = { "a", "b", "c" }
local KINDS = { "a", "c", "b", "c" }

local function turnOf(dice: Random): Vector3
	local up, around = dice:NextNumber(-1, 1), dice:NextNumber(0, TURN)
	local flat = math.sqrt(1 - up * up)
	return v(math.cos(around) * flat, up, math.sin(around) * flat)
end

-- `seat` is the floor under the throne.
function Court.new(pool: Pieces.Pool, seat: Vector3, scale: number): Court
	local dice = Random.new(29)
	local function shard(kind: string, long: number): Pieces.Thing
		return pool:Add(`ice/show-shard-{kind}`, long / LONG[kind] * scale, CYAN[dice:NextInteger(1, #CYAN)])
	end

	local orbit: { Orbiting } = {}
	for _, row in RING do
		local lean = CFrame.Angles(dice:NextNumber(-0.5, 0.5), dice:NextNumber(0, TURN), dice:NextNumber(-0.5, 0.5))
		table.insert(orbit, {
			Thing = shard(row[1] :: any, row[2] :: any),
			Angle = math.rad(row[3] :: any),
			Far = row[4] :: any,
			Low = row[5] :: any,
			High = row[6] :: any,
			Axis = (v(0, 1.6, 0) + turnOf(dice)).Unit,
			Lean = lean,
			Rate = dice:NextNumber(0.16, 0.34) * (if dice:NextNumber() < 0.5 then -1 else 1),
			Spins = dice:NextInteger(2, 4),
		})
	end

	local snow: { Orbiting } = {}
	for index, row in { { 0.55, 100, 3.6, 0.5, 4.9 }, { 0.42, 150, 4.4, 0.4, 3.1 }, { 0.6, 220, 4.5, 0.5, 5.2 }, { 0.38, 280, 3.4, 0.4, 4.2 } } do
		table.insert(snow, {
			Thing = pool:Add(`ice/show-flake-{KINDS[index]}`, row[1] * scale, QUIET),
			Angle = math.rad(row[2]),
			Far = row[3],
			Low = row[4],
			High = row[5],
			Axis = v(0.15, 0, 1).Unit,
			Lean = CFrame.Angles(0, dice:NextNumber(-0.4, 0.4), 0),
			Rate = 0.12 * (if index % 2 == 0 then -1 else 1),
			Spins = 1,
		})
	end

	local thrown: { Thrown } = {}
	for _, row in HOOP do
		local angle, out = math.rad(row[3] :: number), row[4] :: number
		local at = v(math.cos(angle) * 3.1 * out, 2.15 + math.sin(angle) * (if math.sin(angle) < 0 then 1.65 else 2.5) * out, row[5] :: number)
		local along = CFrame.fromRotationBetweenVectors(Vector3.yAxis, ((at - v(0, 2.15, 0)) * v(1, 1, 0.3)).Unit)
		table.insert(thrown, {
			Thing = shard(row[1] :: any, row[2] :: any),
			To = at,
			Lean = along * CFrame.Angles(dice:NextNumber(-0.4, 0.4), dice:NextNumber(0, TURN), dice:NextNumber(-0.6, 0.6)),
			Axis = turnOf(dice),
			Wait = dice:NextNumber(0, 0.12),
			Sinks = dice:NextNumber(Beat.SETTLE, Beat.END - 1.3),
		})
	end

	local flakes: { Flake } = {}
	for index, row in OPEN do
		local at = row[1] :: Vector3
		-- They face down the room, so she and those who look from the medallion see them open.
		local lean = CFrame.Angles(dice:NextNumber(-0.25, 0.25), math.atan2(-at.X, 20) + dice:NextNumber(-0.3, 0.3), 0)
		table.insert(flakes, {
			Thing = pool:Add(`ice/show-flake-{OPENS[index % #OPENS + 1]}`, (row[2] :: number) * scale),
			At = at,
			Lean = lean,
			Wait = if at.Z > 5 then Beat.Passes(at.Magnitude) else Beat.BURST + 0.1 + 0.05 * index,
			Spin = dice:NextNumber(1.2, 2.2) * (if index % 2 == 0 then -1 else 1),
			Sinks = dice:NextNumber(Beat.SETTLE + 0.4, Beat.END - 1.2),
		})
	end

	local petals: { Petal } = {}
	for index = 1, 12 do
		local around = (index + dice:NextNumber(-0.3, 0.3)) / 12 * TURN
		table.insert(petals, {
			Thing = pool:Add("ice/show-petal", dice:NextNumber(0.7, 1.3) * scale),
			Way = v(math.cos(around) * dice:NextNumber(5, 9), dice:NextNumber(-0.4, 3.2), math.sin(around) * 3 + 3),
			Axis = turnOf(dice),
			Phase = dice:NextNumber(0, TURN),
			Sinks = dice:NextNumber(Beat.SETTLE - 0.8, Beat.END - 1),
		})
	end

	local rapiers: { Rapier } = {}
	for row = 1, 4 do
		for _, side in { -1, 1 } do
			table.insert(rapiers, { Thing = pool:Add("ice/show-lance", (1.2 - 0.06 * row) * scale, QUIET), Side = side, Row = row, Phase = dice:NextNumber(0, TURN) })
		end
	end

	return setmetatable({
		_scale = scale,
		_seat = seat,
		_orbit = orbit,
		_snow = snow,
		_thrown = thrown,
		_flakes = flakes,
		_petals = petals,
		_rapiers = rapiers,
		_orb = pool:Add("queen/orb", 1.25 * scale),
	}, Court)
end

-- Where she stands before the throne, and the middle that everything is thrown from.
function Court.Stands(self: Court): Vector3
	return self._seat + v(0, 0, 0.95)
end

-- One moment. `at` is the beat's time, 0 when nothing is cast, `lift` raises the ring over somebody who has come close
-- (0..1), and the hands are in metres.
function Court.Step(self: Court, pool: Pieces.Pool, clock: number, at: number, lift: number, left: Vector3, right: Vector3)
	local scale, seat = self._scale, self._seat
	local glow, spread, turned = Beat.Glow(at), Beat.Spread(at), Beat.Turn(at) * TURN
	local tumble = TURN * (0.25 * Beat.Smooth(0, Beat.HOLD, at) + 0.75 * Beat.Out(Beat.BURST, Beat.END, at))
	local heart = seat + v(0, 1.35, 0.5)
	-- A held breath: even the drift is nearly still, and catches up with the burst.
	for _, list in { self._orbit, self._snow } do
		for _, one in list do
			local angle = one.Angle + clock * 0.1 + turned
			-- The way dips at her sides and climbs over her head before her and over the throne behind, so nothing ever
			-- comes between her and who looks at her.
			local side = math.sin(angle) ^ 2
			local over = OVER + (one.High - OVER) * (0.5 - 0.5 * math.cos(angle))
			local height = over + (one.Low + 2.7 * lift - over) * side * side + 0.07 * math.sin(clock * 0.7 + one.Angle * 5)
			local off = (seat + v(math.sin(angle) * one.Far, height, 0.2 + math.cos(angle) * one.Far) - heart) * spread
			local place = heart + v(off.X, math.max(off.Y, 0.35 - 1.35), off.Z)
			local own = CFrame.fromAxisAngle(one.Axis, clock * one.Rate + tumble * one.Spins)
			pool:Put(one.Thing, CFrame.new(place * scale) * own * one.Lean, 1, glow)
		end
	end

	-- They stand still at rest and only breathe in a cast.
	local fan = Beat.Fan(at)
	local live = Beat.Smooth(0, 0.5, at) * (1 - Beat.Smooth(Beat.END - 0.6, Beat.END, at))
	for _, one in self._rapiers do
		local open = math.rad(13 + fan * (12 + 27 * (one.Row - 1)) + 1.6 * live * math.sin(clock * 0.9 + one.Phase))
		local far = 1 + 0.12 * math.max(fan - Beat.FAN, 0)
		local place = seat + v(one.Side * math.sin(open) * 2.5 * far, 1.9 + math.cos(open) * 3.1 * far, -0.95 - 0.12 * one.Row)
		pool:Put(one.Thing, CFrame.new(place * scale) * CFrame.Angles(0, 0, -one.Side * open), 1, glow * 0.6)
	end

	-- The orb between her hands, then over the raised one, and gone with the flash.
	local raised = Beat.Smooth(0.85, 1.4, at)
	local held = (left:Lerp(right, 0.5) + v(0, 0.24, 0.14)):Lerp(right + v(0, 0.3, 0.08), raised)
	local whole = Beat.Smooth(0.15, 0.8, at) * (1 + 0.35 * Beat.Smooth(Beat.HOLD, Beat.BURST, at)) * (1 - Beat.Smooth(Beat.BURST, Beat.BURST + 0.09, at))
	if at <= 0 or whole <= 0 then
		pool:Hide(self._orb)
	else
		pool:Put(self._orb, CFrame.new(held * scale) * CFrame.Angles(0, at * 5 + at * at * 3, 0), whole, 2.5 * whole)
	end

	local since = at - Beat.BURST
	local stands = self:Stands()
	local from = stands + v(-0.3, 1.9, 0.2)
	for _, one in self._thrown do
		local flown = Beat.Out(one.Wait, one.Wait + 0.95, since)
		if flown <= 0 then
			pool:Hide(one.Thing)
			continue
		end
		local gone = Beat.Smooth(one.Sinks, one.Sinks + 1.3, at)
		-- They go on turning and outwards for as long as they hang, and sink as they melt.
		local to = stands + one.To * v(1, 1, 1) + (one.To - v(0, 1.75, 0)) * 0.085 * math.max(since, 0) - v(0, 0.9 * gone * gone, 0)
		local place = from:Lerp(to, flown) + v(0, 0.05 * math.sin(clock * 0.8 + one.Wait * 60), 0)
		local spin = 5.5 * math.exp(-2 * since) - 0.55 * since
		local size = Beat.Snap(one.Wait, one.Wait + 0.4, since) * (1 - gone)
		pool:Put(one.Thing, CFrame.new(place * scale) * CFrame.fromAxisAngle(one.Axis, spin) * one.Lean, size, glow)
	end

	for _, one in self._flakes do
		local own = at - one.Wait
		if own <= 0 or since <= 0 then
			pool:Hide(one.Thing)
			continue
		end
		local gone = Beat.Smooth(one.Sinks, one.Sinks + 1.2, at)
		local size = Beat.Snap(0, 0.55, own) * (1 - gone)
		local spin = one.Spin * (Beat.Out(0, 1.2, own) + 0.17 * own)
		local place = stands + one.At + one.At * v(0.055, 0.03, 0.01) * own + v(0.08 * math.sin(clock * 0.5 + one.Wait * 9), -0.12 * own - 0.8 * gone, 0)
		pool:Put(one.Thing, CFrame.new(place * scale) * one.Lean * CFrame.Angles(0, 0, spin), size, glow * 0.5)
	end

	for _, one in self._petals do
		if since <= 0 then
			pool:Hide(one.Thing)
			continue
		end
		-- Thrown hard, then they flutter down like leaves.
		local flown = (1 - math.exp(-2.1 * since)) / 2.1
		local fall = 0.32 * math.max(since - 0.5, 0)
		local sway = math.sin(clock * 1.9 + one.Phase)
		local place = from + one.Way * flown + v(0.22 * sway * math.min(since, 1), -fall, 0)
		local own = CFrame.fromAxisAngle(one.Axis, one.Phase + 7 * flown + 0.5 * since) * CFrame.Angles(0.5 * sway, 0, 0.4 * sway)
		pool:Put(one.Thing, CFrame.new(place * scale) * own, Beat.Smooth(0, 0.2, since) * (1 - Beat.Smooth(one.Sinks, one.Sinks + 0.9, at)), glow * 0.5)
	end
end

return Court
