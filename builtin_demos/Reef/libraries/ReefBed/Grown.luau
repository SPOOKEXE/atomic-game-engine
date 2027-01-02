--!native
--!strict
--!optimize 2
-- Where the corals are, as boxes with round edges, so that fish keep out of them. `ReefCoral` puts each large enough
-- one in while it plants, and `ReefFish` asks when it lays out its schools. Nobody asks while the film plays.

local Grown = {}

type Box = { Frame: CFrame, Half: Vector3, Round: number, Reach: number }

-- Metres past which a coral is too far to matter.
local FAR = 1
Grown.FAR = FAR
local CELL = 1.5
local cells: { [Vector3]: { Box } } = {}
local NONE: { Box } = {}

function Grown.Clear()
	table.clear(cells)
end

-- One coral: a box from `low` to `high` in `frame`.
function Grown.Add(frame: CFrame, low: Vector3, high: Vector3)
	local half = (high - low) * 0.5
	local middle = frame * CFrame.new((low + high) * 0.5)
	local box: Box = { Frame = middle, Half = half, Round = 0.6 * math.min(half.X, half.Y, half.Z), Reach = half.Magnitude }
	local x, y, z = middle.RightVector:Abs() * half.X, middle.UpVector:Abs() * half.Y, middle.LookVector:Abs() * half.Z
	local reach = x + y + z + Vector3.one * FAR
	local from, to = ((middle.Position - reach) / CELL):Floor(), ((middle.Position + reach) / CELL):Floor()
	for i = from.X, to.X do
		for j = from.Y, to.Y do
			for k = from.Z, to.Z do
				local key = Vector3.new(i, j, k)
				local list = cells[key]
				if list then
					table.insert(list, box)
				else
					cells[key] = { box }
				end
			end
		end
	end
end

-- Metres to the nearest coral, below zero inside one, or `math.huge` where none is within `FAR`.
function Grown.Distance(at: Vector3): number
	local near = FAR
	for _, box in cells[(at / CELL):Floor()] or NONE do
		if (at - box.Frame.Position).Magnitude - box.Reach >= near then
			continue
		end
		local off = box.Frame:PointToObjectSpace(at):Abs() - box.Half + Vector3.one * box.Round
		local out = off:Max(Vector3.zero).Magnitude + math.min(math.max(off.X, off.Y, off.Z), 0) - box.Round
		near = math.min(near, out)
	end
	return if near < FAR then near else math.huge
end

-- The way out of the corals at a place near one, or nothing far from them all.
function Grown.Away(at: Vector3): Vector3
	local e = 0.05
	local function along(axis: Vector3): number
		return math.min(Grown.Distance(at + axis * e), FAR) - math.min(Grown.Distance(at - axis * e), FAR)
	end
	local out = Vector3.new(along(Vector3.xAxis), along(Vector3.yAxis), along(Vector3.zAxis))
	return if out.Magnitude > 1e-4 then out.Unit else Vector3.zero
end

return Grown
