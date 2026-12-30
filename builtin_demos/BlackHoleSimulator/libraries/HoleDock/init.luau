--!strict
-- The people's side of BlackHoleSimulator.luau: a dock over the disk, a gate to a garden, a ship
-- that goes round, and a planet with a ring. Returns what moves the ship and the planet.
local DemoSet = require((script.Parent :: any).DemoSet)

local v = Vector3.new

local DECK = CFrame.new(24, 5, 22) * CFrame.Angles(0, math.rad(35), 0)
local GARDEN = CFrame.new(0, -400, 0)
local GATE, GATE_HEIGHT = 5, 5.4

return function(): (number) -> ()
	local set = DemoSet.New(workspace)
	local PAINT = set:Finish("Paint", 120, 0)
	local STEEL = set:Finish("Steel", 90, 220)
	local HULL = Color3.fromRGB(150, 156, 170)
	local DARK = Color3.fromRGB(46, 50, 62)
	local AMBER = Color3.fromRGB(255, 150, 50)
	local CYAN = Color3.fromRGB(70, 210, 255)

	local function deck(name: string, size: Vector3, place: CFrame, colour: Color3, material: Material?): Part
		return set:Block(name, size, DECK * place, colour, material)
	end

	-- The deck, its rails and two masts.
	deck("Deck", v(18, 0.6, 14), CFrame.new(0, -0.3, 0), HULL, STEEL)
	for index = 0, 5 do
		deck("Plate", v(2.6, 0.08, 13), CFrame.new(-7.5 + index * 3, 0.04, 0), DARK, PAINT)
	end
	for _, side in { -1, 1 } do
		deck("Keel", v(1, 2.4, 12), CFrame.new(side * 7, -1.7, 0), DARK, PAINT)
		deck("Rail", v(0.2, 0.2, 14), CFrame.new(side * 8.9, 1.2, 0), AMBER, PAINT)
		for index = 0, 4 do
			deck("Post", v(0.2, 1.2, 0.2), CFrame.new(side * 8.9, 0.6, -6.6 + index * 3.3), HULL, STEEL)
		end
		deck("Mast", v(0.5, 7, 0.5), CFrame.new(side * 7.6, 3.5, 5.6), HULL, STEEL)
		set:Neon("MastLight", v(0.6, 0.6, 0.6), DECK * CFrame.new(side * 7.6, 7.3, 5.6), CYAN, 5)
		-- The gate takes the room of the crates on its side.
		for index = 0, if side > 0 then 2 else -1 do
			local box = 1 + index * 0.35
			deck("Crate", Vector3.one * box, CFrame.new(side * 6.2, box / 2 + 0.08, 0.5 - index * 1.9) * CFrame.Angles(0, index * 0.7, 0), if index % 2 == 0 then AMBER else HULL, PAINT)
		end
	end

	-- The gate stands at the side: the lens bends what is before the hole as well.
	local gate = DECK * CFrame.new(-7.6, 0.08, -1) * CFrame.Angles(0, -math.pi / 2, 0)
	for _, side in { -1, 1 } do
		set:Block("Gate", v(0.9, GATE_HEIGHT + 1, 0.9), gate * CFrame.new(side * (GATE / 2 + 0.45), GATE_HEIGHT / 2 + 0.5, 0), DARK, STEEL)
		set:Neon("GateLight", v(0.12, GATE_HEIGHT, 0.12), gate * CFrame.new(side * (GATE / 2 + 0.06), GATE_HEIGHT / 2, -0.5), CYAN, 4)
	end
	set:Block("Gate", v(GATE, 1, 0.9), gate * CFrame.new(0, GATE_HEIGHT + 0.5, 0), DARK, STEEL)

	-- The garden: a lawn of blocks, trees and a lamp under a roof of light.
	local GREEN = Color3.fromRGB(86, 158, 62)
	for row = -4, 4 do
		for column = 0, 8 do
			local high = 0.6 + 0.35 * ((row * 7 + column * 5) % 3) * math.min(column / 3, 1)
			set:Block("Lawn", v(2, high, 2), GARDEN * CFrame.new(row * 2, high / 2 - 0.6, -column * 2 - 1), GREEN:Lerp(Color3.fromRGB(150, 190, 70), ((row + column) % 3) / 4))
		end
	end
	for index, place in { v(-5, 0, -8), v(4.4, 0, -11), v(-1.6, 0, -15), v(6.6, 0, -5.4) } do
		local tall = 3 + index * 0.4
		set:Block("Trunk", v(0.7, tall, 0.7), GARDEN * CFrame.new(place + v(0, tall / 2, 0)), Color3.fromRGB(112, 78, 50))
		set:Block("Crown", v(3, 2.4, 3), GARDEN * CFrame.new(place + v(0, tall + 0.8, 0)), Color3.fromRGB(58, 132, 58))
		set:Block("Crown", v(1.8, 1.4, 1.8), GARDEN * CFrame.new(place + v(0.2, tall + 2.5, 0.1)), Color3.fromRGB(96, 168, 70))
	end
	set:Block("GardenWall", v(22, 14, 0.6), GARDEN * CFrame.new(0, 5, -19), Color3.fromRGB(120, 190, 240))
	for _, side in { -1, 1 } do
		set:Block("GardenWall", v(0.6, 14, 20), GARDEN * CFrame.new(side * 10, 5, -9.4), Color3.fromRGB(150, 205, 240))
	end
	local sun = set:Neon("GardenSun", v(3, 0.3, 3), GARDEN * CFrame.new(0, 11, -8), Color3.fromRGB(255, 236, 190), 4)
	local lamp = Instance.new("PointLight")
	lamp.Color = Color3.fromRGB(255, 232, 190)
	lamp.Brightness = 260
	lamp.Range = 30
	lamp.Parent = sun
	set:Doorway("Gate", gate, GARDEN, GATE, GATE_HEIGHT)

	-- What walks out of the gate's light: a lamp on the deck in the garden's colour.
	local glow = Instance.new("SpotLight")
	local lens = set:Block("GateGlow", v(0.1, 0.1, 0.1), gate * CFrame.new(0, 2.6, -0.2), DARK)
	lens.CanCollide = false
	lens.Transparency = 1
	glow.Face = Enum.NormalId.Front
	glow.Angle = 120
	glow.Range = 14
	glow.Color = Color3.fromRGB(210, 240, 170)
	glow.Brightness = 24
	glow.Parent = lens

	-- A ship of blocks with a burning tail.
	local body: { { Part: Part, At: CFrame } } = {}
	local function hull(size: Vector3, at: CFrame, colour: Color3)
		table.insert(body, { Part = set:Block("Ship", size, CFrame.new(0, 60, 0), colour, STEEL), At = at })
	end
	hull(v(1.6, 1, 4.4), CFrame.new(0, 0, 0), HULL)
	hull(v(1.1, 0.7, 1.6), CFrame.new(0, 0.7, -0.6), DARK)
	hull(v(6, 0.2, 1.8), CFrame.new(0, 0, 0.9), AMBER)
	hull(v(0.2, 1.4, 1), CFrame.new(0, 0.9, 1.7), AMBER)
	for _, side in { -1, 1 } do
		hull(v(0.8, 0.8, 1.6), CFrame.new(side * 1.6, 0, 1.6), DARK)
		table.insert(body, { Part = set:Neon("Burner", v(0.5, 0.5, 0.2), CFrame.new(0, 60, 0), CYAN, 9), At = CFrame.new(side * 1.6, 0, 2.5) })
	end
	local parts: { Instance }, frames: { CFrame } = {}, {}
	for _, piece in body do
		piece.Part.CanCollide = false
		table.insert(parts, piece.Part)
	end
	local tail = Instance.new("Trail")
	local left, right = Instance.new("Attachment"), Instance.new("Attachment")
	left.Position, right.Position = v(-1.8, 0, 2.2), v(1.8, 0, 2.2)
	left.Parent, right.Parent = body[1].Part, body[1].Part
	tail.Attachment0, tail.Attachment1 = left, right
	tail.Lifetime = 1.6
	tail.Color = ColorSequence.new(CYAN)
	tail.Transparency = NumberSequence.new(0.55, 1)
	tail.Parent = body[1].Part

	-- A planet of blocks far off, with a ring.
	local centre = CFrame.new(64, 20, -70) * CFrame.Angles(0.35, 0, 0.3)
	set:Ball("Planet", 26, centre.Position, Color3.fromRGB(96, 74, 150))
	for index = 0, 71 do
		local angle = index / 72 * math.pi * 2
		local out = 19 + 3 * ((index * 5) % 3)
		local rock = set:Block("PlanetRing", v(1.4, 0.3, 1.8), centre, Color3.fromRGB(190, 160, 210):Lerp(Color3.fromRGB(110, 90, 160), index % 4 / 4))
		table.insert(parts, rock)
		table.insert(body, { Part = rock, At = CFrame.Angles(0, angle, 0) * CFrame.new(out, 0, 0) })
	end
	local SHIP = #body - 72

	-- Where the ship is so many seconds in: a tilted ellipse that brings it close over the disk.
	local function way(seconds: number): Vector3
		local angle = seconds * 0.35
		return v(math.cos(angle) * 25, 7 + 3 * math.sin(angle * 2), math.sin(angle) * 20)
	end

	return function(seconds: number)
		local at, ahead = way(seconds), way(seconds + 0.2)
		local ship = CFrame.lookAt(at, ahead) * CFrame.Angles(0, 0, -0.45)
		local ring = centre * CFrame.Angles(0, seconds * 0.05, 0)
		for index, piece in body do
			frames[index] = (if index <= SHIP then ship else ring) * piece.At
		end
		workspace:BulkMoveTo(parts, frames)
	end
end
