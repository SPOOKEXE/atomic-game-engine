--!strict
-- The eye that flies free between the bodies.
--
-- W A S D go along the look and across it, E and Q up and down. The right mouse button held turns the look. The wheel
-- sets the speed, from a walk to 1,000 km a second. Whatever it is set to, the eye goes no faster than the nearest
-- ground allows: four fifths of the way to it in a second, in which workers can make finer ground. So it slows down on
-- its way in, by itself, and nobody dives through. It comes to rest a hand over the ground, on a slope and on the bed of
-- a sea too. The surface of a sea, a lake or a river is as slow, but lets the eye through, and it can stop half in.
--
-- The engine moves the camera when it moves the world's origin, so each step begins at `camera.CFrame` and nothing
-- here remembers a place.
local UserInputService = game:GetService("UserInputService")

local PlanetFree = {}
PlanetFree.__index = PlanetFree

type Fields = {
	Camera: Camera,
	Ground: Terrain,
	Bodies: { TerrainPlanet },
	-- What the wheel is set to, and what the eye flies at, in metres a second.
	Wish: number,
	Velocity: Vector3,
	-- The way up at the last step, and the body it was of.
	Up: Vector3?,
	Body: TerrainPlanet?,
}
export type Free = typeof(setmetatable({} :: Fields, PlanetFree))

PlanetFree.Slowest = 1.5
PlanetFree.Fastest = 1e6
-- The eye comes no nearer to the ground than this many metres, measured straight at it, or a little more where the near
-- plane of a very wide lens needs that. The ground is drawn some centimetres off what it is asked for.
PlanetFree.Eye = 0.25
local STEP = 1.45 -- times as fast for a notch of the wheel
local NEARING = 0.8 -- of the way to the ground in a second
local LEAST = 3 -- metres a second along the ground, however near that is
local THROUGH = 0.45 -- metres a second through the surface of water
local RIDE = 5 -- of what is left to its height over the ground, or lacks, in a second
local TURN = math.rad(0.16) -- for each pixel of the mouse

local KEYS: { [Enum.KeyCode]: Vector3 } = {
	[Enum.KeyCode.W] = Vector3.new(0, 0, 1),
	[Enum.KeyCode.S] = Vector3.new(0, 0, -1),
	[Enum.KeyCode.D] = Vector3.new(1, 0, 0),
	[Enum.KeyCode.A] = Vector3.new(-1, 0, 0),
	[Enum.KeyCode.E] = Vector3.new(0, 1, 0),
	[Enum.KeyCode.Q] = Vector3.new(0, -1, 0),
}
PlanetFree.Keys = KEYS

function PlanetFree.new(camera: Camera, ground: Terrain, bodies: { TerrainPlanet }): Free
	return setmetatable({ Camera = camera, Ground = ground, Bodies = bodies, Wish = 300, Velocity = Vector3.zero } :: Fields, PlanetFree)
end

-- The body whose ground is nearest to a place, and how high the place is over its zero height.
function PlanetFree.Nearest(self: Free, eye: Vector3): (TerrainPlanet, number)
	local nearest, least = self.Bodies[1], math.huge
	for _, body in self.Bodies do
		local altitude = body:GetAltitudeAt(eye)
		if altitude < least then
			nearest, least = body, altitude
		end
	end
	return nearest, least
end

-- Metres over the still surface of the sea, lake or river there, below zero in it. Nil where there is none.
local function overWater(body: TerrainPlanet, eye: Vector3, altitude: number): number?
	-- Nothing but the sea is asked for from far up.
	local water = if altitude < body.Relief * 2 then workspace:GetWaterAt(eye) else nil
	if water ~= nil then
		return altitude - water.RestHeight
	end
	return if body.HasSea and altitude > body.SeaLevel then altitude - body.SeaLevel else nil
end

-- Metres straight down to the ground, below zero inside. Without its map nobody knows it, and the highest land counts.
local function overGround(self: Free, eye: Vector3): number
	local clear = self.Ground:GetDistance(eye)
	if clear ~= nil then
		return clear
	end
	local body, altitude = self:Nearest(eye)
	return altitude - body.Relief
end

-- Metres straight down from a place to the ground, below zero inside, and to the ground or the water below it.
function PlanetFree.Clearance(self: Free, eye: Vector3): (number, number)
	local body, altitude = self:Nearest(eye)
	local clear, over = overGround(self, eye), overWater(body, eye, altitude)
	return clear, if over ~= nil and over > 0 then math.min(clear, over) else clear
end

local ASIDE = { Vector3.new(1, 1, 1), Vector3.new(1, -1, -1), Vector3.new(-1, 1, -1), Vector3.new(-1, -1, 1) }

-- Metres from a place to the nearest ground, below zero inside, the way out of it, and how often that goes into the way
-- straight down. `GetDistance` tells the latter, and on a slope the ground beside is nearer than that.
function PlanetFree.Nearness(self: Free, eye: Vector3): (number, Vector3, number)
	local clear, up = overGround(self, eye), workspace:GetUpAt(eye)
	if clear > 40 then
		return clear, up, 1
	end
	local wide = math.clamp(math.abs(clear) * 0.3, 0.3, 4)
	local rises = Vector3.zero
	for _, way in ASIDE do
		rises += way * (self.Ground:GetDistance(eye + way * wide) or clear)
	end
	rises /= 4 * wide
	local steep = math.max(rises.Magnitude, 1)
	-- From high up it is the height that counts, or each hill below would make the eye go by fits and starts.
	steep += (1 - steep) * math.clamp((clear - 15) / 25, 0, 1)
	return clear / steep, if rises.Magnitude > 0.1 then rises.Unit else up, steep
end

-- How near the ground may come so that no corner of the near plane is in it.
function PlanetFree.Keep(self: Free): number
	local camera = self.Camera
	local near, tall, picture = camera.NearPlaneZ, math.tan(math.rad(camera.FieldOfView or 60) / 2), camera.ViewportSize
	local wide = if picture ~= nil and picture.Y > 0 then tall * picture.X / picture.Y else tall * 16 / 9
	return math.max(PlanetFree.Eye, 1.4 * math.abs(near or 0.1) * math.sqrt(1 + tall * tall + wide * wide))
end

-- One notch of the wheel up or down.
function PlanetFree.Wheel(self: Free, notches: number)
	self.Wish = math.clamp(self.Wish * STEP ^ notches, PlanetFree.Slowest, PlanetFree.Fastest)
end

-- Begins from where the camera is.
function PlanetFree.Begin(self: Free)
	self.Velocity, self.Up, self.Body = Vector3.zero, nil, nil
end

-- A frame of the flight. `wanted` is the way the keys ask for, as right, up and ahead, and `turned` the pixels the mouse went.
function PlanetFree.Step(self: Free, delta: number, wanted: Vector3, turned: Vector2): number
	local camera = self.Camera
	local frame = camera.CFrame
	local eye = frame.Position
	local body, altitude = self:Nearest(eye)
	local up = workspace:GetUpAt(eye)
	-- 1 near the ground and 0 a radius over it, where there is no more up and down.
	local near = 1 - math.clamp(altitude / body.Radius, 0, 1)
	near = near * near * (3 - 2 * near)

	-- The horizon stays where it is in the picture while the eye goes round a body.
	local turn = CFrame.identity
	local last = self.Up
	if last ~= nil and self.Body == body then
		local axis = last:Cross(up)
		if axis.Magnitude > 1e-7 then
			turn = CFrame.fromAxisAngle(axis.Unit, math.asin(math.min(axis.Magnitude, 1)) * near)
		end
	end
	self.Up, self.Body = up, body
	local look, over = turn:VectorToWorldSpace(frame.LookVector), turn:VectorToWorldSpace(frame.UpVector)
	local pole = over:Lerp(up, near).Unit
	local right = look:Cross(over).Unit
	look = CFrame.fromAxisAngle(pole, -turned.X * TURN):VectorToWorldSpace(look)
	right = CFrame.fromAxisAngle(pole, -turned.X * TURN):VectorToWorldSpace(right)
	-- Nobody looks further up or down than straight, where up and down mean something.
	local pitched = CFrame.fromAxisAngle(right, -turned.Y * TURN):VectorToWorldSpace(look)
	if near < 0.5 or math.abs(pitched:Dot(up)) < 0.995 or math.abs(pitched:Dot(up)) < math.abs(look:Dot(up)) then
		look = pitched
	end
	over = right:Cross(look).Unit
	-- Near a body the head comes upright within a second or so, unless it looks straight up or down.
	local level = (up - look * up:Dot(look))
	if level.Magnitude > 0.05 then
		over = over:Lerp(level.Unit, near * (1 - math.exp(-delta * 3))).Unit
	end

	local way = look * wanted.Z + look:Cross(over).Unit * wanted.X + over:Lerp(up, near).Unit * wanted.Y
	if way.Magnitude > 0 then
		way = way.Unit
	end
	local keep = self:Keep()
	local off, out = self:Nearness(eye)
	local wet = overWater(body, eye, altitude)
	-- The nearer to the ground or the water the slower. Faster on the way out than on the way in, for what is ahead is empty,
	-- but not before there is some room, or nobody could go up by a metre.
	local room = math.max(if wet ~= nil and wet > 0 then math.min(off - keep, wet) else off - keep, 0)
	local rising = way:Dot(up)
	local most = LEAST + NEARING * room * (1 + 9 * math.max(rising, 0) * math.clamp((room - 4) / 40, 0, 1))
	self.Velocity = self.Velocity:Lerp(way * math.min(self.Wish, most), 1 - math.exp(-delta * 7))
	if self.Velocity.Magnitude > most then
		self.Velocity = self.Velocity.Unit * most
	elseif self.Velocity.Magnitude < 0.01 then
		self.Velocity = Vector3.zero
	end
	-- Slowly through the surface, both ways, and on along it as fast as before.
	if wet ~= nil then
		local slow = THROUGH + NEARING * math.abs(wet) * (if wet > 0 and rising > 0 then 1 + 9 * math.clamp((wet - 4) / 40, 0, 1) else 1)
		local climbs = self.Velocity:Dot(up)
		self.Velocity += up * (math.clamp(climbs, -slow, slow) - climbs)
	end
	-- Toward the ground it slows down until it only goes along it, and from too near it is lifted as gently. The ground
	-- lifts it straight up, so that nobody who only goes down slides off along a slope, but for a wall.
	local go = self.Velocity * delta
	if off < 40 then
		local least = (keep - off) * (1 - math.exp(-RIDE * delta))
		local gains = go:Dot(out)
		if gains < least then
			local lift = out:Lerp(up, math.clamp((out:Dot(up) - 0.2) / 0.3, 0, 1))
			lift /= lift:Dot(out)
			go += lift * (least - gains)
			-- What the ground takes of the way is no speed that anybody has.
			self.Velocity += lift * ((math.min(least, 0) - gains) / delta)
			-- Up a slope it goes as slowly as on the level.
			local much = math.max(self.Velocity.Magnitude / most, 1)
			go /= much
			self.Velocity /= much
		end
	end
	-- A long frame does not take the eye through either.
	local furthest = math.max(off * 0.5, 0.2)
	if go:Dot(up) <= 0 and go.Magnitude > furthest then
		go = go.Unit * furthest
	end
	eye += go
	-- Ground that stands up at once, and an eye that was put too low.
	for _ = 1, 3 do
		local still, _, steep = self:Nearness(eye)
		local lacks = 0.75 * keep - still
		if lacks <= 0 then
			break
		end
		eye += workspace:GetUpAt(eye) * (lacks * steep)
	end
	camera.CFrame = CFrame.lookAlong(eye, look, over)
	return self.Velocity.Magnitude
end

-- The way the keys that are held ask for, as `Step` wants it.
function PlanetFree.Wanted(): Vector3
	local way = Vector3.zero
	for key, one in KEYS do
		if UserInputService:IsKeyDown(key) then
			way += one
		end
	end
	return way
end

return PlanetFree
