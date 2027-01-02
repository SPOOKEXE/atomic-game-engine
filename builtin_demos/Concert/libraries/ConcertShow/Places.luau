--!strict
-- Where things stand, in metres. The deck's front edge is at Z 0, the band looks along +Z to the crowd, and the ground
-- the crowd stands on is at Y 0.

local Places = {}

Places.Deck = 1.8 -- how high the deck is
Places.Wide = 40 -- from side to side
Places.Deep = 15
Places.Roof = 13.5 -- the front truss
Places.Rail = 3.6 -- the crowd's barrier

-- The tank that the drums stand on, and the two walls of sandbags beside it for the choir.
Places.Tank = Vector3.new(0, Places.Deck, -8.6)
Places.Drums = Vector3.new(0, Places.Deck + 2.35, -9.75)
Places.Choir = 1.5 -- how high the choir stands over the deck

export type Row = { Vector3 }

local function row(count: number, wide: number, y: number, z: number): Row
	local out = {}
	for index = 1, count do
		out[index] = Vector3.new((index - 1) / (count - 1) * wide - wide / 2, y, z)
	end
	return out
end

-- Where fire comes from. `Size` is times a flame of eight metres.
Places.Fires = {
	Front = { At = row(10, 33, Places.Deck, -0.45), Size = 1.0 },
	Back = { At = row(8, 32, Places.Deck + 1.5, -13.4), Size = 1.25 },
	Wings = { At = { Vector3.new(-23.5, 4.4, -1), Vector3.new(23.5, 4.4, -1), Vector3.new(-27, 4.4, -1), Vector3.new(27, 4.4, -1) }, Size = 1.7 },
	-- Out over the crowd's heads, on the towers of the delay line.
	Far = { At = { Vector3.new(-21, 9.2, 34), Vector3.new(21, 9.2, 34) }, Size = 1.3 },
} :: { [string]: { At: Row, Size: number } }

Places.Balls = { Vector3.new(-20, 11, -9), Vector3.new(-10, 13, -13), Vector3.new(0, 14, -13.5), Vector3.new(10, 13, -13), Vector3.new(20, 11, -9) }
Places.Fountains = row(12, 30, Places.Deck + 1.55, -11.2)
Places.Falls = row(14, 34, Places.Roof - 0.6, -10.8)
Places.Muzzle = Vector3.new(0, Places.Deck + 1.98, -3.05)
Places.Smoke = { Vector3.new(-16, Places.Deck, -1), Vector3.new(-6, Places.Deck, -1), Vector3.new(6, Places.Deck, -1), Vector3.new(16, Places.Deck, -1) }
Places.Rockets = row(9, 38, Places.Roof + 2.2, -9)
Places.Paper = { Vector3.new(-17, 3, 2.4), Vector3.new(-7, 3, 2.4), Vector3.new(7, 3, 2.4), Vector3.new(17, 3, 2.4) }

-- Where the band stands, the way each looks as degrees to its left, and how far each wanders.
Places.Band = {
	singer = { At = Vector3.new(0, Places.Deck, -2.1), Turn = 0 },
	axel = { At = Vector3.new(-6.4, Places.Deck, -2.9), Turn = 8 },
	vera = { At = Vector3.new(6.4, Places.Deck, -2.9), Turn = -8 },
	tor = { At = Vector3.new(-11.5, Places.Deck, -4.4), Turn = 14 },
	dago = { At = Places.Drums, Turn = 0 },
} :: { [string]: { At: Vector3, Turn: number } }

return Places
