--!strict
-- The bridge over the canyon: great logs that a storm has laid across it, with the stubs of their branches still on.

local Fracture = require(script.Parent.Fracture)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)
local Skins = require(script.Parent.Parent.TuftNature.Skins)

local Bridge = {}

local chance = Fracture.Chance
local TAU = 2 * math.pi

export type Log = { From: Vector3, To: Vector3, Radius: number, Stubs: number }

local function build(b: Shapes.Builder, log: Log, seed: number)
	local way = log.To - log.From
	local long = way.Magnitude
	local ahead = way.Unit
	local side = ahead:Cross(Vector3.yAxis).Unit
	local up = side:Cross(ahead)
	local count = math.ceil(long / 0.45)
	local colour = Vector3.one * (0.85 + 0.3 * chance(seed, 1, 5))
	local function middle(t: number): Vector3
		local bend = math.sin(t * math.pi) * -0.22 + 0.1 * math.sin(t * 7 + seed)
		return log.From + way * t + up * bend + side * 0.14 * math.sin(t * 5 + seed * 2)
	end
	local function radius(t: number): number
		-- Wide where the roots were.
		return log.Radius * (1 - 0.26 * t + 0.4 * math.exp(-t * 14))
	end
	local knots: { Shapes.Knot } = {}
	for index = 0, count do
		knots[index + 1] = { At = middle(index / count), Radius = radius(index / count) }
	end
	-- Where branches were the wood swells.
	local stubs = {}
	for index = 1, log.Stubs do
		local at = 0.06 + 0.88 * (index - 0.5 + (chance(seed, index, 11) - 0.5) * 0.8) / log.Stubs
		-- Most of them hang down, where the lens goes by.
		stubs[index] = { At = at, Turn = if index % 3 == 0 then 0.25 + (chance(seed, index, 12) - 0.5) * 0.3 else 0.75 + (chance(seed, index, 12) - 0.5) * 0.42 }
	end
	Shapes.Tube(b, knots, {
		Sides = 40,
		Close = true,
		Colour = colour,
		Relief = function(turn: number, along: number): number
			local x, z = math.cos(turn * TAU), math.sin(turn * TAU)
			local cords = math.abs(math.noise(x * 4.5 + seed, along * 0.35, z * 4.5)) * 0.17
			local bulk = math.noise(x * 1.4, along * 0.5, z * 1.4 + seed) * 0.16
			return (cords + bulk - 0.05) * log.Radius
		end,
		Paint = function(turn: number, along: number): (number, number)
			local x, z = math.cos(turn * TAU), math.sin(turn * TAU)
			local crack = math.clamp(0.13 - math.abs(math.noise(x * 4.5 + seed, along * 0.35, z * 4.5)), 0, 0.13) * 4
			return math.noise(along * 0.45, turn * 3, seed) * 0.5, crack
		end,
	})
	for index, stub in stubs do
		local angle = stub.Turn * TAU
		local out = side * math.cos(angle) + up * math.sin(angle)
		local thick = log.Radius * (0.1 + 0.11 * chance(seed, index, 13))
		local reach = 0.35 + 1.0 * chance(seed, index, 14)
		local root = middle(stub.At)
		local lean = ahead * (chance(seed, index, 15) - 0.35) * 0.9
		local bend = ahead * (chance(seed, index, 16) - 0.5) * 1.3 - Vector3.yAxis * 0.3
		local r = radius(stub.At)
		Shapes.Tube(b, {
			{ At = root + out * r * 0.8, Radius = thick * 1.9 },
			{ At = root + out * (r + 0.07), Radius = thick * 1.25 },
			{ At = root + out * (r + reach * 0.4) + lean * reach * 0.4, Radius = thick * 0.95 },
			{ At = root + out * (r + reach * 0.75) + lean * reach * 0.7 + bend * reach * 0.12, Radius = thick * 0.75 },
			{ At = root + out * (r + reach) + lean * reach * 0.85 + bend * reach * 0.42, Radius = thick * 0.5 },
		}, { Sides = 10, Close = true, Colour = colour * (0.75 + 0.35 * chance(seed, index, 17)), Paint = function(): (number, number)
			return -0.4, 0
		end })
	end
end

function Bridge.Build(logs: { Log }, at: CFrame, parent: Instance)
	local b = Shapes.New(16000)
	for index, log in logs do
		build(b, log, index * 7 + 2)
	end
	local bridge = Shapes.Part("Bridge", Shapes.Finish(b, "CoastBridge", true), Skins.Make({ Skin = "Redwood", Metres = 3.2, Along = true, Moss = 0.56, Relief = 1.4, Points = true, Tint = Color3.new(0.98, 1.32, 1.34) }), at, parent)
	-- The sun stands behind the lens, so the logs would throw their shade on Tuft only when they are out of the picture,
	-- and it would look as if the light flickered.
	bridge.CastShadow = false
end

return Bridge
