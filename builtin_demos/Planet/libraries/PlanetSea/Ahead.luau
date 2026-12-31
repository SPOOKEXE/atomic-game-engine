--!native
--!strict
--!optimize 2
-- Where the eye will be in the next seconds if it goes on as it does, so that what it is about to see stands before it is there.
-- On its way down it stops at the sea, for whoever dives slows down there.

local Ahead = {}

export type Spot = {
	-- In degrees.
	Latitude: number,
	Longitude: number,
	-- Metres over the sea, and over whatever is below: lakes and rivers lie high.
	Over: number,
	Low: number,
	-- Seconds until the eye is there, 0 for where it is now.
	Later: number,
}

export type Way = {
	-- The first one is where the eye is. One that hardly moves has no other.
	Spots: { Spot },
	-- Metres a second along the ground.
	Speed: number,
	-- Whether it comes down to the water or the ground within that time.
	Lands: boolean,
	-- Whether the eye has just been put here. There was no picture before this one, so nothing has to grow into it.
	Fresh: () -> boolean,
	-- Goes on by a frame. True if the eye was put somewhere else.
	Step: (delta: number, latitude: number, longitude: number, over: number, low: number) -> boolean,
	-- Metres on the ground from a spot to a place, to the east and to the north.
	From: (spot: Spot, latitude: number, longitude: number) -> (number, number),
}

-- How far it looks ahead, in seconds, the seconds and the metres between two spots, and the metres of one frame that are a jump.
local LONGEST, EACH, APART, JUMP = 2.5, 0.5, 8, 200
-- Seconds that a place is fresh.
local FRESH = 0.4
-- Spots over that height, in metres, are of no use to anybody.
local HIGH = 1500

function Ahead.new(radius: number): Way
	local metres = math.rad(1) * radius
	local north, east, climb = 0, 0, 0
	local came = -math.huge
	local now: Spot = { Latitude = 0, Longitude = 0, Over = math.huge, Low = math.huge, Later = 0 }
	local self: Way
	self = {
		Spots = { now },
		Speed = 0,
		Lands = false,
		Fresh = function()
			return time() - came < FRESH
		end,
		From = function(spot: Spot, latitude: number, longitude: number): (number, number)
			return ((longitude - spot.Longitude + 540) % 360 - 180) * metres * math.cos(math.rad(latitude)), (latitude - spot.Latitude) * metres
		end,
		Step = function(delta: number, latitude: number, longitude: number, over: number, low: number): boolean
			local x, z = self.From(now, latitude, longitude)
			local y = over - now.Over
			local jumped = not (math.abs(x) < JUMP and math.abs(z) < JUMP and math.abs(y) < JUMP * 5)
			now = { Latitude = latitude, Longitude = longitude, Over = over, Low = low, Later = 0 }
			if jumped then
				north, east, climb = 0, 0, 0
				came = time()
			elseif delta > 0 then
				local share = 1 - math.exp(-delta * 8)
				east += (x / delta - east) * share
				north += (z / delta - north) * share
				climb += (y / delta - climb) * share
			end
			local speed = math.sqrt(north * north + east * east)
			self.Speed = speed
			local spots = { now }
			self.Spots, self.Lands = spots, false
			if speed * LONGEST < APART and math.abs(climb) * LONGEST < APART then
				return jumped
			end
			-- Down as far as the sea, and no further on than that. The ground is no end: whoever is low goes over the hills.
			local last = if climb < 0 and over > 0 then math.min(over / -climb, LONGEST) else LONGEST
			local least = math.min(over, low)
			self.Lands = climb < 0 and least < LONGEST * -climb
			local before = 0
			for step = 1, math.ceil(last / EACH) do
				local later = math.min(step * EACH, last)
				local far = math.max(speed, math.abs(climb)) * (later - before)
				if far < APART or least + climb * later > HIGH then
					continue
				end
				before = later
				table.insert(spots, {
					Latitude = latitude + north * later / metres,
					Longitude = longitude + east * later / (metres * math.max(math.cos(math.rad(latitude)), 1e-3)),
					Over = over + climb * later,
					Low = low + climb * later,
					Later = later,
				})
			end
			return jumped
		end,
	}
	return self
end

return Ahead
