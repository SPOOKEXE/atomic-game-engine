--!strict
-- What shells are fired from: the wooden mortar racks of FireHazardLabV2, at the size a person
-- finds them. A rack knows where its tubes end and which way each points.

export type Tube = { At: Vector3, Up: Vector3 } -- from the middle of its foot
export type Kind = { Id: string, Name: string, Cost: number, Size: Vector3, Tubes: { Tube } }

local Racks = {}

-- `Cost` is a guess, like those of the catalogue.
local function Rack(id: string, name: string, cost: number, size: Vector3, tubes: { { number } }): Kind
	local listed: { Tube } = {}
	for index, tube in tubes do
		listed[index] = { At = Vector3.new(tube[1], tube[2], tube[3]), Up = Vector3.new(tube[4], tube[5], tube[6]).Unit }
	end
	return { Id = id, Name = name, Cost = cost, Size = size, Tubes = listed }
end

-- <made by source/racks.py>
Racks.Kinds = {
	Rack("SingleTube", "Single tube", 14, Vector3.new(0.1484, 0.5802, 0.1484), { { 0, 0.5802, 0, 0, 1, 0 } }),
	Rack("Fan5", "Fan of 5", 38, Vector3.new(1.2424, 0.6012, 0.2069), { { -0.5168, 0.5728, 0, -0.3467, 0.938, 0 }, { -0.26, 0.5882, 0, -0.1761, 0.9844, 0 }, { 0, 0.5851, 0, 0, 1, 0 }, { 0.26, 0.5882, 0, 0.1761, 0.9844, 0 }, { 0.5168, 0.5728, 0, 0.3467, 0.938, 0 } }),
	Rack("Straight10", "Straight 10", 62, Vector3.new(1.5589, 0.5851, 0.2069), { { -0.6793, 0.5851, 0, 0, 1, 0 }, { -0.5283, 0.5851, 0, 0, 1, 0 }, { -0.3774, 0.5851, 0, 0, 1, 0 }, { -0.2264, 0.5851, 0, 0, 1, 0 }, { -0.0755, 0.5851, 0, 0, 1, 0 }, { 0.0755, 0.5851, 0, 0, 1, 0 }, { 0.2264, 0.5851, 0, 0, 1, 0 }, { 0.3774, 0.5851, 0, 0, 1, 0 }, { 0.5283, 0.5851, 0, 0, 1, 0 }, { 0.6793, 0.5851, 0, 0, 1, 0 } }),
	Rack("CompactV10", "Compact V 10", 74, Vector3.new(0.8371, 0.6113, 0.8105), { { -0.3019, 0.5869, -0.3049, 0, 0.9444, -0.3288 }, { -0.1509, 0.5869, -0.3049, 0, 0.9444, -0.3288 }, { 0, 0.5869, -0.3049, 0, 0.9444, -0.3288 }, { 0.1509, 0.5869, -0.3049, 0, 0.9444, -0.3288 }, { 0.3019, 0.5869, -0.3049, 0, 0.9444, -0.3288 }, { -0.3019, 0.5869, 0.3049, 0, 0.9444, 0.3288 }, { -0.1509, 0.5869, 0.3049, 0, 0.9444, 0.3288 }, { 0, 0.5869, 0.3049, 0, 0.9444, 0.3288 }, { 0.1509, 0.5869, 0.3049, 0, 0.9444, 0.3288 }, { 0.3019, 0.5869, 0.3049, 0, 0.9444, 0.3288 } }),
	Rack("Triple30", "Triple 30", 165, Vector3.new(1.5918, 0.6113, 0.9279), { { -0.6793, 0.5944, -0.3579, 0, 0.9737, -0.228 }, { -0.5283, 0.5944, -0.3579, 0, 0.9737, -0.228 }, { -0.3774, 0.5944, -0.3579, 0, 0.9737, -0.228 }, { -0.2264, 0.5944, -0.3579, 0, 0.9737, -0.228 }, { -0.0755, 0.5944, -0.3579, 0, 0.9737, -0.228 }, { 0.0755, 0.5944, -0.3579, 0, 0.9737, -0.228 }, { 0.2264, 0.5944, -0.3579, 0, 0.9737, -0.228 }, { 0.3774, 0.5944, -0.3579, 0, 0.9737, -0.228 }, { 0.5283, 0.5944, -0.3579, 0, 0.9737, -0.228 }, { 0.6793, 0.5944, -0.3579, 0, 0.9737, -0.228 }, { -0.6793, 0.5851, 0, 0, 1, 0 }, { -0.5283, 0.5851, 0, 0, 1, 0 }, { -0.3774, 0.5851, 0, 0, 1, 0 }, { -0.2264, 0.5851, 0, 0, 1, 0 }, { -0.0755, 0.5851, 0, 0, 1, 0 }, { 0.0755, 0.5851, 0, 0, 1, 0 }, { 0.2264, 0.5851, 0, 0, 1, 0 }, { 0.3774, 0.5851, 0, 0, 1, 0 }, { 0.5283, 0.5851, 0, 0, 1, 0 }, { 0.6793, 0.5851, 0, 0, 1, 0 }, { -0.6793, 0.5944, 0.3579, 0, 0.9737, 0.228 }, { -0.5283, 0.5944, 0.3579, 0, 0.9737, 0.228 }, { -0.3774, 0.5944, 0.3579, 0, 0.9737, 0.228 }, { -0.2264, 0.5944, 0.3579, 0, 0.9737, 0.228 }, { -0.0755, 0.5944, 0.3579, 0, 0.9737, 0.228 }, { 0.0755, 0.5944, 0.3579, 0, 0.9737, 0.228 }, { 0.2264, 0.5944, 0.3579, 0, 0.9737, 0.228 }, { 0.3774, 0.5944, 0.3579, 0, 0.9737, 0.228 }, { 0.5283, 0.5944, 0.3579, 0, 0.9737, 0.228 }, { 0.6793, 0.5944, 0.3579, 0, 0.9737, 0.228 } }),
}
-- </made>

local byId: { [string]: Kind } = {}
for _, kind in Racks.Kinds do
	byId[kind.Id] = kind
end

function Racks.Get(id: string): Kind?
	return byId[id]
end

-- The tube a shot leaves through: the one that points most nearly where the shot leans, and
-- where several do, one after the other by `turn`.
function Racks.Tube(kind: Kind, lean: number, turn: number): Tube
	local way = Vector3.new(math.sin(math.rad(lean)), math.cos(math.rad(lean)), 0)
	local best, near = {} :: { Tube }, -1
	for _, tube in kind.Tubes do
		local dot = way:Dot(tube.Up)
		if dot > near + 1e-3 then
			best, near = { tube }, dot
		elseif dot > near - 1e-3 then
			table.insert(best, tube)
		end
	end
	return best[turn % #best + 1]
end

-- Where a shot leaves a rack that stands at `foot`, with the way it goes as up. `turn` is any
-- number of the shot: it picks the tube and turns the shell about its own way, so that no two
-- bursts of a kind look the same and each looks the same every time.
function Racks.Mouth(kind: Kind, foot: CFrame, lean: number, near: number, turn: number): CFrame
	return foot
		* CFrame.new(Racks.Tube(kind, lean, turn).At)
		* CFrame.Angles(math.rad(near), 0, -math.rad(lean))
		* CFrame.Angles(0, turn * 2.399963 % (2 * math.pi), 0)
end

-- The part of a rack. It stands on its foot at `at`.
function Racks.Part(kind: Kind, at: CFrame): MeshPart
	local part = Instance.new("MeshPart")
	part.Name = kind.Id
	part.MeshId = `demoassets/Fireworks/mesh/rack/{string.lower(kind.Id)}.amesh`
	part.Anchored = true
	part.Size = kind.Size
	part.CFrame = at * CFrame.new(0, kind.Size.Y / 2, 0)
	local pine = Instance.new("Material")
	pine.Name = "Pine"
	pine.MaterialId = "demoassets/Fireworks/image/rack/pine.amat"
	pine.Parent = part
	return part
end

return Racks
