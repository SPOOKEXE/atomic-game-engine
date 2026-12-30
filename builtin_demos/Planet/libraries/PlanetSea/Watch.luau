--!strict
-- Keeps the eye beside an animal of the water. Where the animals are follows from the planet's seed and the clock that all
-- share, so a dive goes to the home of a group and finds it there at any time.
--
--     local watch = Watch.new(life, planet, ground, camera)
--     if watch:Find("Orca", 18, -4, clock, sunward) then
--         -- once a frame, after `life:Step`
--         watch:Step(delta, sunward)
--     end

local Watch = {}

-- What it needs of the kit of `PlanetLife`.
type Life = {
	Settle: (self: any, clock: number, eye: Vector3) -> (),
	Nearest: (self: any, eye: Vector3, wanted: string?) -> (Vector3?, Vector3, Vector3, any),
	Group: (self: any, eye: Vector3, wanted: string?) -> { Vector3 },
}

export type Watch = {
	-- Goes to the group of a kind that lives round the eye, `off` metres beside one of it and `under` metres below the water,
	-- or over it if that is below zero: then beside the one that comes up first. False if there is none.
	Find: (self: Watch, kind: string, off: number, under: number, clock: number, sunward: Vector3) -> boolean,
	-- True while the eye goes along with one.
	Step: (self: Watch, delta: number, sunward: Vector3) -> boolean,
	Stop: (self: Watch) -> (),
}

-- Seconds within which one has to come up, and how near its middle is to the surface then.
local SOON, UP = 8, -0.9
-- Metres a second that a boat makes.
local BOAT = 6

function Watch.new(life: Life, planet: TerrainPlanet, ground: Terrain, camera: Camera): Watch
	-- All places are counted from the eye, since the world's zero moves.
	local kind: string?, off, under = nil, 0, 0
	local place, aim, way = Vector3.zero, Vector3.zero, Vector3.zAxis

	-- The one of a group that is nearest to the surface.
	local function highest(places: { Vector3 }): (Vector3?, number)
		local best, high = nil :: Vector3?, -math.huge
		for _, at in places do
			local over = planet:GetAltitudeAt(at) - planet.SeaLevel
			if over > high then
				best, high = at, over
			end
		end
		return best, high
	end

	-- Where the eye belongs for an animal at `at`: beside it and a little ahead, and not against the light.
	local function stand(at: Vector3, sunward: Vector3): Vector3
		local up = workspace:GetUpAt(at)
		local side = way:Cross(up).Unit
		side *= if side:Dot(sunward) < 0 then -1 else 1
		local eye = at + side * off + way * off * 0.35
		eye += up * (planet.SeaLevel - under - planet:GetAltitudeAt(eye))
		local bed = ground:GetDistance(eye)
		return eye + up * (if bed ~= nil then math.max(2 - bed, 0) else 0)
	end

	local function face(eye: Vector3, at: Vector3)
		camera.CFrame = CFrame.lookAt(eye, at, workspace:GetUpAt(eye))
	end

	local self = {} :: Watch
	function self.Find(_: Watch, wanted: string, metres: number, deep: number, clock: number, sunward: Vector3): boolean
		kind, off, under = nil, metres, deep
		local home = camera.CFrame.Position
		local up = workspace:GetUpAt(home)
		local north = (Vector3.yAxis - up * up.Y).Unit
		local east = north:Cross(up)
		-- A group goes round its home, and may be too far from it to be drawn.
		for try = 0, 3 do
			local turn = try * math.pi * 2 / 3
			local from = if try == 0 then home else home + (north * math.cos(turn) + east * math.sin(turn)) * 260
			local found: Vector3? = nil
			for soon = 0, if deep < 0 then SOON else 0, 2 do
				life:Settle(clock + soon, from)
				if deep >= 0 then
					found = life:Nearest(from, wanted)
				else
					local best, high = highest(life:Group(from, wanted))
					found = if high > UP then best else nil
				end
				if found ~= nil then
					break
				end
			end
			if found ~= nil then
				life:Settle(clock, found)
				local at, ahead = life:Nearest(found, wanted)
				if at ~= nil then
					way = ahead
					local eye = stand(found, sunward)
					face(eye, found)
					kind, place, aim = wanted, at - eye, found - eye
					return true
				end
			end
		end
		return false
	end

	function self.Step(_: Watch, delta: number, sunward: Vector3): boolean
		if kind == nil then
			return false
		end
		local before = camera.CFrame.Position
		local at, ahead = life:Nearest(before + place, kind)
		if at == nil or (at - before - place).Magnitude > 60 then
			-- It has gone where nobody draws it, and the eye stays.
			kind = nil
			return false
		end
		if under < 0 and planet:GetAltitudeAt(at) - planet.SeaLevel < -2.5 then
			-- From a boat, whoever is up is worth a look, and not the one that has gone down.
			local other, high = highest(life:Group(at, kind))
			if other ~= nil and high > UP then
				at = other
			end
		end
		way = way:Lerp(ahead, 1 - math.exp(-delta * 0.4)).Unit
		local look = (before + aim):Lerp(at, 1 - math.exp(-delta * (if under < 0 then 1.5 else 3)))
		local go = stand(at, sunward) - before
		local step = go * (1 - math.exp(-delta * 1.2))
		if under < 0 and step.Magnitude > BOAT * delta then
			step = step.Unit * BOAT * delta
		end
		local eye = before + step
		if under < 0 then
			-- A boat stays on its water, however far it has to go.
			eye += workspace:GetUpAt(eye) * (planet.SeaLevel - under - planet:GetAltitudeAt(eye)) * math.min(delta * 4, 1)
		end
		place, aim = at - eye, look - eye
		face(eye, look)
		return true
	end

	function self.Stop(_: Watch)
		kind = nil
	end
	return self
end

return Watch
