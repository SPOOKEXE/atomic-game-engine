--!strict
-- What a cast does to the floor: circles of signs, a ring of light that runs from her over the dais and down the room,
-- and ice that shoots up where it passes. The light is painted on the floor as it is, steps and all.

local Beat = require(script.Parent.Beat)
local Pieces = require(script.Parent.Pieces)

local Ground = {}
Ground.__index = Ground

local v = Vector3.new

type Grown = { Thing: Pieces.Thing, At: Vector3, Turn: CFrame, High: number, Wait: number, Sinks: number }
export type Ground = typeof(setmetatable(
	{} :: { _scale: number, _middle: Vector3, _ring: ProjectedDecal, _echo: ProjectedDecal, _circle: ProjectedDecal, _feet: ProjectedDecal, _halo: ProjectedDecal, _grown: { Grown } },
	Ground
))

-- Turns a decal's picture up, so it lies on a floor.
local UP = CFrame.Angles(math.pi / 2, 0, 0)

local function painted(parent: Instance, name: string, picture: string, tint: Color3, order: number): ProjectedDecal
	local decal = Instance.new("ProjectedDecal")
	decal.Name = name
	-- Its alpha cuts the light out; its white stays off the floor.
	decal.ColorMap = `demoassets/IceThrone/image/ice/{picture}.atex`
	decal.ColorWeight, decal.NormalWeight = 0, 0
	decal.EmissiveTint = tint
	decal.EmissiveStrength = 0
	decal.DepthFade = 0
	decal.AngleFadeStart, decal.AngleFadeEnd = 40, 65
	decal.FadeInTime, decal.FadeOutTime = 0, 0
	decal.SortOrder = order
	decal.Enabled = false
	decal.Parent = parent
	return decal
end

-- Ice that grows where the ring passes: place in the room in metres and size. The way along the middle stays free.
local GROWS = {
	{ v(1.9, 0, 6.1), 0.42 }, { v(-1.9, 0, 6.1), 0.36 }, { v(3.9, 0, 5.0), 0.7 }, { v(-4.1, 0, 4.8), 0.82 },
	{ v(5.7, 0, 2.6), 0.95 }, { v(-5.9, 0, 2.2), 0.72 }, { v(6.3, 0, -0.8), 0.7 }, { v(-6.2, 0, -1.2), 1.0 },
	{ v(5.4, 0, -3.6), 1.1 }, { v(-5.2, 0, -3.9), 0.8 }, { v(3.4, 0, -5.4), 0.62 }, { v(-3.3, 0, -5.5), 0.74 },
	{ v(5.2, 0, -8.4), 0.9 }, { v(-5.3, 0, -8.2), 1.05 },
}

function Ground.new(pool: Pieces.Pool, parent: Instance, middle: Vector3, scale: number): Ground
	local dice = Random.new(41)
	local host = Instance.new("Part")
	host.Name = "GroundLight"
	host.Anchored, host.CanCollide, host.CanQuery, host.CanTouch, host.CastShadow, host.Visible = true, false, false, false, false, false
	host.Parent = parent
	local grown: { Grown } = {}
	for _, row in GROWS do
		local at, size = row[1] :: Vector3, row[2] :: number
		table.insert(grown, {
			Thing = pool:Add("ice/show-spikes", 1.35 * size * scale),
			At = at,
			Turn = CFrame.Angles(0, dice:NextNumber(0, 2 * math.pi), 0),
			High = 1.35 * 1.3 * size,
			Wait = Beat.Passes(((at - middle) * v(1, 0, 1)).Magnitude),
			Sinks = Beat.SETTLE + dice:NextNumber(0, 1),
		})
	end
	-- A ring of them round her feet.
	table.insert(grown, {
		Thing = pool:Add("ice/show-crown", scale),
		At = middle,
		Turn = CFrame.identity,
		High = 0.75,
		Wait = Beat.BURST + 0.03,
		Sinks = Beat.SETTLE + 0.5,
	})
	return setmetatable({
		_scale = scale,
		_middle = middle,
		_ring = painted(host, "Ring", "fx-ring", Color3.fromRGB(120, 214, 255), 3),
		_echo = painted(host, "Echo", "fx-ring", Color3.fromRGB(140, 110, 255), 2),
		_circle = painted(host, "Circle", "fx-ring", Color3.fromRGB(96, 200, 255), 1),
		_feet = painted(host, "Feet", "fx-runes", Color3.fromRGB(150, 130, 255), 1),
		_halo = painted(host, "Halo", "fx-ring", Color3.fromRGB(110, 205, 255), 2),
		_grown = grown,
	}, Ground)
end

-- Lays one light on the floor; at no strength it is off.
local function lay(decal: ProjectedDecal, at: Vector3, wide: number, deep: number, turn: number, strength: number)
	local on = strength > 0.01 and wide > 0.05
	if decal.Enabled ~= on then
		decal.Enabled = on
	end
	if on then
		decal.Size = v(wide, wide, deep)
		decal.CFrame = CFrame.new(at) * CFrame.Angles(0, turn, 0) * UP
		decal.EmissiveStrength = strength
	end
end

-- `risen` is how far she is on her way to the cast, 0..1.
function Ground.Step(self: Ground, pool: Pieces.Pool, clock: number, at: number, risen: number)
	local scale, middle = self._scale, self._middle
	local front, power = Beat.Front(at), Beat.Ring(at)
	-- Its line stands at 0.76 of the picture's half width. It reaches from over the dais to under the floor of the room.
	local deep = (middle.Y + 0.6) * scale * 2
	-- The band widens with the ring, so it pales as it goes or it floods the room.
	local thin = 4 / (4 + math.max(front, 0))
	lay(self._ring, middle * v(1, 0, 1) * scale + v(0, middle.Y * 0.5 * scale, 0), front / 0.76 * 2 * scale, deep, 0.4, 7 * thin * power)
	local late = Beat.Front(at - 0.22)
	lay(self._echo, middle * v(1, 0, 1) * scale + v(0, middle.Y * 0.5 * scale, 0), late / 0.76 * 2 * scale, deep, -0.9, 4 * thin * Beat.Ring(at - 0.22))
	-- The medallion is carved and has signs of its own, so only a plain ring lies on it.
	lay(self._circle, v(0, 0, 0), 5.2 / 0.76 * 2 * scale, 0.7 * scale, clock * 0.07, 0.8 * Beat.Circle(at, risen))
	local feet = 0.9 * Beat.Charge(at) + 1.2 * Beat.Flash(at)
	lay(self._feet, middle * scale, (3.2 + 2 * Beat.Smooth(0, Beat.BURST, at)) * scale, 0.5 * scale, -0.5 * at - clock * 0.1, 2 * feet)

	-- What stays of it round her for as long as the shards hang, along the inner edge of the spikes.
	local hangs = Beat.Smooth(Beat.BURST, Beat.BURST + 0.3, at) * (1 - Beat.Smooth(Beat.SETTLE - 0.4, Beat.SETTLE + 1, at))
	lay(self._halo, middle * scale, 2.05 / 0.76 * 2 * scale, 0.5 * scale, clock * 0.15, hangs * (1.5 + 0.3 * math.sin(clock * 2.1)))

	for _, one in self._grown do
		local own = at - one.Wait
		if own <= 0 or at < Beat.BURST then
			pool:Hide(one.Thing)
			continue
		end
		local up = Beat.Snap(0, 0.42, own) * (1 - Beat.Smooth(one.Sinks, one.Sinks + 1.6, at))
		if up <= 0.01 then
			pool:Hide(one.Thing)
			continue
		end
		-- It comes up through the floor instead of swelling, never all the way, and is brightest as it does.
		local place = (one.At + v(0, one.High * (0.9 * up - 1), 0)) * scale
		pool:Put(one.Thing, CFrame.new(place) * one.Turn, 1, 2.6 * math.exp(-2.4 * own))
	end
end

return Ground
