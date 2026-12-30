--!strict
-- The eye that flies free between the bodies.
--
-- W A S D go along the look and across it, E and Q up and down. The right mouse button held turns the look. The wheel
-- sets the speed, from a walk to 1,000 km a second. Whatever it is set to, the eye goes no faster than the nearest
-- ground allows: four fifths of the way to it in a second, in which workers can make finer ground. So it slows down on
-- its way in, by itself, and nobody dives through. The surface of a sea is as slow, but lets the eye through.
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
-- The eye stays this many metres over the ground.
PlanetFree.Eye = 1.7
local STEP = 1.45 -- times as fast for a notch of the wheel
local NEARING = 0.8 -- of the way to the ground in a second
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

-- Metres from a place to the ground, below zero inside, and to the ground or the sea's surface below it.
function PlanetFree.Clearance(self: Free, eye: Vector3): (number, number)
	local body, altitude = self:Nearest(eye)
	local clear = self.Ground:GetDistance(eye) or altitude - body.Relief
	local over = altitude - body.SeaLevel
	return clear, if body.HasSea and over > 0 then math.min(clear, over) else clear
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
	-- The nearer to the sea the slower, so that nobody falls into it, and slowly through it.
	local _, clear = self:Clearance(eye)
	-- Faster on the way out than on the way in: what is ahead is empty.
	local most = 3 + NEARING * math.max(clear, 0) * (1 + 9 * math.max(way:Dot(up), 0))
	self.Velocity = self.Velocity:Lerp(way * math.min(self.Wish, most), 1 - math.exp(-delta * 7))
	if self.Velocity.Magnitude > most then
		self.Velocity = self.Velocity.Unit * most
	elseif self.Velocity.Magnitude < 0.01 then
		self.Velocity = Vector3.zero
	end
	-- A long frame does not take the eye through either.
	local go = self.Velocity * delta
	local furthest = math.max(clear * 0.5, 0.2)
	if go:Dot(up) <= 0 and go.Magnitude > furthest then
		go = go.Unit * furthest
	end
	eye += go
	for _ = 1, 3 do
		local lacks = PlanetFree.Eye - (self:Clearance(eye))
		if lacks <= 0 then
			break
		end
		eye += workspace:GetUpAt(eye) * lacks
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
