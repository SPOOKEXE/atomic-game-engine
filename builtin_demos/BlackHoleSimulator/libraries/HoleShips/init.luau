--!strict
-- What is near the hole of BlackHoleSimulator.luau: a ring ship, a planet, and a wormhole to
-- another sky. Returns what moves them.
local DemoSet = require((script.Parent :: any).DemoSet)

local v = Vector3.new

local SHIP = v(-54, 17, 40)
local MODULES = 12
local RING = 3.4
local MOUTH = v(56, 16, 52)
local MOUTH_RADIUS = 2.6
local OTHER_SKY = v(0, -3000, 0)

return function(parent: Instance): (number) -> ()
	local set = DemoSet.New(parent)
	local STEEL = set:Finish("Steel", 110, 160)
	local PAINT = set:Finish("Paint", 150, 0)
	local ICE = set:Finish("Ice", 70, 0)
	local HULL, DARK = Color3.fromRGB(196, 198, 204), Color3.fromRGB(42, 44, 52)
	local BLUE = Color3.fromRGB(120, 176, 255)

	-- The ship turns about its own Z. `At` is where a piece is in it.
	local parts: { Instance }, places: { CFrame }, frames: { CFrame } = {}, {}, {}
	local function put(part: Part, at: CFrame)
		part.CanCollide = false
		table.insert(parts, part)
		table.insert(places, at)
	end
	local function piece(size: Vector3, at: CFrame, colour: Color3, material: Material)
		put(set:Block("Ship", size, at, colour, material), at)
	end
	for index = 0, MODULES - 1 do
		local out = CFrame.Angles(0, 0, index / MODULES * math.pi * 2)
		local at = out * CFrame.new(0, RING, 0)
		local thick = index % 3 == 0
		piece(if thick then v(1.25, 0.8, 1.3) else v(1.05, 0.6, 0.95), at, HULL, PAINT)
		piece(v(0.9, 0.16, 0.6), at * CFrame.new(0, if thick then 0.46 else 0.36, 0), DARK, STEEL)
		piece(v(0.24, 0.3, 1.5), at * CFrame.new(0.32, -0.1, 0), DARK, STEEL)
		piece(v(0.95, 0.24, 0.24), out * CFrame.Angles(0, 0, math.pi / MODULES) * CFrame.new(0, RING - 0.05, 0), DARK, STEEL)
		if thick then
			piece(v(0.22, RING - 1, 0.22), out * CFrame.new(0, RING / 2, 0), HULL, STEEL)
			local lamp = at * CFrame.new(-0.3, 0, 0.7)
			put(set:Neon("ShipLamp", v(0.34, 0.2, 0.1), lamp, BLUE, 14), lamp)
		end
		if index % 2 == 0 then
			local window = at * CFrame.new(0.2, 0.1, 0.68)
			put(set:Neon("Window", v(0.4, 0.07, 0.04), window, Color3.fromRGB(255, 214, 160), 3), window)
		end
	end
	piece(v(0.9, 0.9, 2.6), CFrame.new(), HULL, PAINT)
	piece(v(1.3, 1.3, 0.5), CFrame.new(0, 0, -0.9), DARK, STEEL)
	for _, side in { -1, 1 } do
		piece(v(1, 0.5, 1.9), CFrame.new(side * 0.95, 0, 0.7), HULL, PAINT)
		piece(v(0.5, 0.12, 1.5), CFrame.new(side * 1.5, 0, 0.5), DARK, STEEL)
		local burner = CFrame.new(side * 0.95, 0, -0.32)
		put(set:Neon("ShipLamp", v(0.5, 0.26, 0.08), burner, BLUE, 10), burner)
	end

	-- The ship's own lamps light it from its middle and from before it.
	for _, at in { v(0, 0, 2.6), v(-1.8, 1.4, 3.6) } do
		local lamp = Instance.new("PointLight")
		lamp.Color = Color3.fromRGB(170, 205, 255)
		lamp.Brightness = 14
		lamp.Range = 9
		lamp.Shadows = false
		local holder = set:Block("Lamp", v(0.05, 0.05, 0.05), CFrame.new(at), DARK)
		lamp.Parent = holder
		put(holder, CFrame.new(at))
	end

	local planet = set:Ball("Planet", 2.4, v(-20, 7, 20), Color3.fromRGB(92, 88, 86), PAINT)
	planet.CanCollide = false

	-- The wormhole is a ball of another sky, with a rim of light about it.
	local mouth = Instance.new("Wormhole")
	mouth.Name = "Far Mouth"
	mouth.CFrame = CFrame.new(MOUTH)
	mouth.Shape = Enum.WormholeShape.Sphere
	mouth.Size = Vector3.one * MOUTH_RADIUS
	mouth.Depth = 0.6
	mouth.Softness = 0.3
	mouth.Parent = parent
	local there = Instance.new("Wormhole")
	there.Name = "Other Mouth"
	there.CFrame = CFrame.new(OTHER_SKY)
	there.Parent = parent
	mouth.Destination = there

	-- What a lens program finds where the mouth is, which itself has no depth.
	set:Ball("Core", MOUTH_RADIUS * 1.99, MOUTH, Color3.new()).CanCollide = false

	local rim = set:Block("Rim", Vector3.one * MOUTH_RADIUS * 2, CFrame.new(MOUTH), BLUE)
	rim.CanCollide = false
	rim.Visible = false
	local halo = Instance.new("LightEmitter")
	halo.Name = "Mouth Glow"
	halo.Color = BLUE
	halo.Brightness = 0.35
	halo.Range = MOUTH_RADIUS * 2.2
	halo.ShapeStyle = Enum.LightEmitterShapeStyle.Surface
	halo.Parent = rim
	-- The light of the other sun that comes through.
	local through = Instance.new("PointLight")
	through.Color = Color3.fromRGB(150, 200, 255)
	through.Brightness = 60
	through.Range = 40
	through.Shadows = false
	through.Parent = rim

	-- The other sky: an ice world with rings and moons under a near blue sun.
	local function other(at: Vector3): Vector3
		return OTHER_SKY + at
	end
	set:Ball("IceWorld", 26, other(v(6, -5, -24)), Color3.fromRGB(150, 196, 226), ICE).CanCollide = false
	local tilt = CFrame.new(other(v(6, -5, -24))) * CFrame.Angles(0.35, 0, 0.3)
	for index = 0, 143 do
		local lane = index % 3
		local place = tilt * CFrame.Angles(0, index / 144 * math.pi * 2, 0) * CFrame.new(17 + lane * 2.4, 0, 0)
		set:Block("IceRing", v(1.9, 0.2, 2.6 + lane), place, Color3.fromRGB(214, 226, 240):Lerp(Color3.fromRGB(150, 140, 170), lane / 3), ICE)
	end
	for index = 0, 5 do
		local angle = index * 1.7
		set:Ball("Moon", 1.4 + index % 3, other(v(math.cos(angle) * 22, 5 + index * 2, -18 + math.sin(angle) * 14)), Color3.fromRGB(190, 170, 160), PAINT)
	end
	set:Neon("OtherSun", Vector3.one * 7, CFrame.new(other(v(-26, 18, -30))), Color3.fromRGB(190, 220, 255), 12).Shape = Enum.PartType.Ball
	local sun = Instance.new("PointLight")
	sun.Color = Color3.fromRGB(210, 230, 255)
	sun.Brightness = 9000
	sun.Range = 160
	sun.Shadows = false
	sun.Parent = set:Neon("SunLight", v(0.1, 0.1, 0.1), CFrame.new(other(v(-18, 14, -18))), Color3.new(), 0)

	-- A blue cloud far behind it all.
	for index = 0, 219 do
		local up, round = math.asin(1 - 2 * (index + 0.5) / 220), index * 2.39996
		local way = v(math.cos(up) * math.cos(round), math.sin(up), math.cos(up) * math.sin(round))
		local thick = math.max(0, 1 - math.abs(way.Y + 0.35 * way.X)) ^ 3
		local colour = Color3.fromRGB(10, 22, 60):Lerp(Color3.fromRGB(90, 150, 255), thick)
		set:Neon("Cloud", v(44, 44, 1), CFrame.lookAt(other(way * 90), OTHER_SKY) * CFrame.Angles(0, 0, index), colour, 0.12 + thick * 0.9)
	end

	return function(seconds: number)
		local ship = CFrame.new(SHIP + v(0, 0.4 * math.sin(seconds * 0.3), 0)) * CFrame.Angles(-0.25, -0.5, 0) * CFrame.Angles(0, 0, seconds * 0.35)
		for index, at in places do
			frames[index] = ship * at
		end
		workspace:BulkMoveTo(parts, frames)
		local angle = 2.2 + seconds * 0.01
		planet.Position = v(math.cos(angle) * 60, 8, math.sin(angle) * 60)
	end
end
