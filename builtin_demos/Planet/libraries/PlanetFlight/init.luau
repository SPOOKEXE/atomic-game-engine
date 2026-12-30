--!strict
-- One flight over a round world: down from space, low along the ground, and out again. The way and the
-- speed are worked out before it starts, so it is the same flight on every machine.
--
-- The whole way lies on one great circle, which goes through `Course.Latitude`, `Course.Longitude` with the
-- compass at `Course.Heading`. That is where the low part of the flight begins.
local Lighting = game:GetService("Lighting")

local PlanetFlight = {}

export type Course = { Latitude: number, Longitude: number, Heading: number }
-- Metres over the middle of the way at each step, how far along it, and how far the eye looks up.
export type Path = { Course: Course, Radius: number, Seconds: number, Along: { number }, Height: { number }, Clear: { number }, Pitch: { number } }
export type Pose = { Latitude: number, Longitude: number, Altitude: number, Clear: number, Speed: number, Ahead: Vector3, Pitch: number }

type Way = { number }

-- Seconds, metres over the ground, metres a second along it, degrees the eye looks up.
local KEYS = {
	{ 0, 2300000, 180000, -82 },
	{ 8, 370000, 32000, -58 },
	{ 18, 32000, 3500, -26 },
	{ 28, 2600, 500, -14 },
	{ 38, 130, 150, -7 },
	{ 60, 60, 140, -5 },
	{ 72, 420, 900, -9 },
	{ 92, 2600, 6000, -12 },
	{ 104, 120000, 45000, -38 },
	{ 118, 2300000, 150000, -80 },
}
local STEP = 0.1
-- The ground is not asked for its height above this, and counts in full below a tenth of it.
local NEAR = 30000

PlanetFlight.Seconds = KEYS[#KEYS][1]
-- When the low part begins, and with it the great circle's own zero.
PlanetFlight.Low = 38

-- Up, and the way ahead, where a course is `turned` radians along its circle. In numbers and not in a
-- `Vector3`, whose steps would be a tenth of a metre on a planet of 1,000 km.
local function ways(course: Course, turned: number): (Way, Way)
	local latitude, longitude, heading = math.rad(course.Latitude), math.rad(course.Longitude), math.rad(course.Heading)
	local up = { math.cos(latitude) * math.sin(longitude), math.sin(latitude), math.cos(latitude) * math.cos(longitude) }
	local north = { -math.sin(latitude) * math.sin(longitude), math.cos(latitude), -math.sin(latitude) * math.cos(longitude) }
	local east = { math.cos(longitude), 0, -math.sin(longitude) }
	local here, ahead = table.create(3, 0), table.create(3, 0)
	for axis = 1, 3 do
		local forward = north[axis] * math.cos(heading) + east[axis] * math.sin(heading)
		here[axis] = up[axis] * math.cos(turned) + forward * math.sin(turned)
		ahead[axis] = forward * math.cos(turned) - up[axis] * math.sin(turned)
	end
	return here, ahead
end

local function degreesOf(way: Way): (number, number)
	return math.deg(math.atan2(way[2], math.sqrt(way[1] ^ 2 + way[3] ^ 2))), math.deg(math.atan2(way[1], way[3]))
end

-- Each number the mean of those up to `reach` steps to both sides.
local function softened(numbers: { number }, reach: number): { number }
	local soft = table.create(#numbers, 0)
	for index = 1, #numbers do
		local sum = 0
		for near = index - reach, index + reach do
			sum += numbers[math.clamp(near, 1, #numbers)]
		end
		soft[index] = sum / (reach * 2 + 1)
	end
	return soft
end

-- The place `turned` radians along a course, as latitude and longitude.
function PlanetFlight.Place(course: Course, turned: number): (number, number)
	return degreesOf((ways(course, turned)))
end

-- Which way the sun has to stand to be `high` degrees over the low part, `aside` degrees to the right of the
-- way ahead.
function PlanetFlight.Sun(course: Course, high: number, aside: number): Vector3
	local up, ahead = ways(course, 0)
	local above, forward = Vector3.new(up[1], up[2], up[3]), Vector3.new(ahead[1], ahead[2], ahead[3])
	local right = forward:Cross(above)
	return above * math.sin(math.rad(high))
		+ (forward * math.cos(math.rad(aside)) + right * math.sin(math.rad(aside))) * math.cos(math.rad(high))
end

-- Works a flight out. `ground` gives the metres of the land or the sea over the planet's zero height, and may wait.
function PlanetFlight.Plan(course: Course, radius: number, ground: (number, number) -> number): Path
	local steps = PlanetFlight.Seconds / STEP
	local height: { number }, speed: { number }, pitch: { number } = {}, {}, {}
	local key = 1
	for index = 0, steps do
		local seconds = index * STEP
		while key < #KEYS - 1 and seconds >= KEYS[key + 1][1] do
			key += 1
		end
		local from, to = KEYS[key], KEYS[key + 1]
		local part = (seconds - from[1]) / (to[1] - from[1])
		-- Between two heights it goes by shares and not by metres, so it slows down as the ground comes near.
		height[index + 1] = math.log(from[2]) + (math.log(to[2]) - math.log(from[2])) * part
		speed[index + 1] = math.log(from[3]) + (math.log(to[3]) - math.log(from[3])) * part
		pitch[index + 1] = from[4] + (to[4] - from[4]) * part
	end
	height = softened(softened(height, 12), 12)
	speed = softened(softened(speed, 12), 12)
	pitch = softened(softened(pitch, 16), 16)

	local along: { number } = { 0 }
	for index = 1, steps do
		along[index + 1] = along[index] + (math.exp(speed[index]) + math.exp(speed[index + 1])) * 0.5 * STEP
	end
	local zero = along[PlanetFlight.Low / STEP + 1]

	local land: { number }, clear: { number } = {}, {}
	for index = 1, steps + 1 do
		along[index] -= zero
		clear[index] = math.exp(height[index])
		if clear[index] < NEAR then
			local latitude, longitude = PlanetFlight.Place(course, along[index] / radius)
			land[index] = ground(latitude, longitude) * math.clamp(1 - math.log10(clear[index] / NEAR * 10), 0, 1)
		else
			land[index] = 0
		end
	end
	-- The highest land within a second and a half to both sides, then rounded off by less than that: never
	-- under the ground, and never a sharp climb.
	local top: { number } = {}
	for index = 1, #land do
		top[index] = -math.huge
		for near = math.max(index - 15, 1), math.min(index + 15, #land) do
			top[index] = math.max(top[index], land[near])
		end
	end
	top = softened(softened(top, 7), 7)
	for index = 1, #top do
		height[index] = top[index] + clear[index]
	end
	return { Course = course, Radius = radius, Seconds = PlanetFlight.Seconds, Along = along, Height = height, Clear = clear, Pitch = pitch }
end

-- A curve through the steps, whose slope has no jumps.
local function read(numbers: { number }, at: number): number
	local index = math.clamp(math.floor(at), 0, #numbers - 2)
	local t = at - index
	local b, c = numbers[index + 1], numbers[index + 2]
	local a, d = numbers[index] or b * 2 - c, numbers[index + 3] or c * 2 - b
	return ((b * 2) + (c - a) * t + (a * 2 - b * 5 + c * 4 - d) * t ^ 2 + (b * 3 - a - c * 3 + d) * t ^ 3) * 0.5
end

-- Where the eye is after so many seconds.
function PlanetFlight.At(path: Path, seconds: number): Pose
	local at = math.clamp(seconds, 0, path.Seconds) / STEP
	local turned = read(path.Along, at) / path.Radius
	local up, ahead = ways(path.Course, turned)
	local latitude, longitude = degreesOf(up)
	return {
		Latitude = latitude,
		Longitude = longitude,
		Altitude = read(path.Height, at),
		Clear = read(path.Clear, at),
		Speed = (read(path.Along, at + 0.5) - read(path.Along, at - 0.5)) / STEP,
		Ahead = Vector3.new(ahead[1], ahead[2], ahead[3]),
		Pitch = math.rad(read(path.Pitch, at)),
	}
end

-- Where the sun stands since `TurnSun`.
PlanetFlight.Sunward = Vector3.yAxis

-- Puts the sun in a direction, by the clock and the latitude that turn it about the world's own axes.
function PlanetFlight.TurnSun(sun: Vector3)
	PlanetFlight.Sunward = sun
	local side = if sun.Y >= 0 then 1 else -1
	local across = math.sqrt(sun.Y ^ 2 + sun.Z ^ 2) * side
	Lighting.ClockTime = (12 + math.atan2(sun.X, across) * 12 / math.pi) % 24
	Lighting.GeographicLatitude = math.deg(math.atan2(sun.Z * side, sun.Y * side))
end

return PlanetFlight
