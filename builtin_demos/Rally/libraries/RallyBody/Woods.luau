--!strict
-- What stands round the car, as few numbers as its paint and panes need to mirror it: how high the wood is on both sides
-- behind and ahead, how the road bends away between, and where the car is on it. `Lane` in Paint.luau draws the picture.

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Stands = require(script.Parent.Parent.RallyTrees.Stands)
local Types = require(script.Parent.Parent.RallyShared.Types)

local Woods = {}

-- How high each stand looks from the road, as a share of a wall of firs. The far edge of a clearing looks low.
local HIGH: { [Stands.Stand]: number } = { Wall = 1, Pines = 0.85, Birches = 0.65, Plantation = 0.3, Clearing = 0.15 }
-- Metres from the road's middle to where the first trunks stand on a straight.
local ASIDE = 12
-- Metres from the car at which the wood is looked up, and at which the road's bend is measured.
local LOOKS = { 14, 30, 50, 75 }
local NEAR, FAR = 25, 60

export type Woods = {
	Back: Rect, -- wood on the left and right behind the car, then the lean and the bend of the road there in the car's space
	Fore: Vector2, -- wood on the left and right ahead
	Place: Vector3, -- a place in the world times the first two and plus the third is metres along the road
}

local function High(along: number, side: number): number
	local place = along % Path.Length
	local stand = Stands.At(place, side * (ASIDE + 3))
	return HIGH[stand] * (if HIGH[stand] > 0.5 then ASIDE / math.max(Stands.Front(place, side), ASIDE) else 1)
end

-- Where the road's middle lies `far` metres on: metres to the car's right, and metres off.
local function Off(frame: CFrame, along: number, far: number): (number, number)
	local at = frame:PointToObjectSpace(Path.Point((along + far) % Path.Length, 0))
	return at.X, math.max(math.abs(at.Z), 1)
end

-- `last` is what the last tick gave, so that no wall of trees springs up at once; nil after the car was put elsewhere.
function Woods.Look(state: Types.CarState, last: Woods?, dt: number): Woods
	local frame, along = state.Frame, state.Along
	local ahead = Path.Point((along + 1) % Path.Length, 0) - Path.Point((along - 1) % Path.Length, 0)
	ahead = Vector3.new(ahead.X, 0, ahead.Z).Unit
	-- 1 while the car points the way the road is counted, -1 when it has turned about.
	local points = if frame.LookVector:Dot(ahead) < 0 then -1 else 1
	local share = if last == nil then 1 else 1 - math.exp(-dt * 2.5)

	local function Sides(way: number, before: Vector2?): Vector2
		local left, right = 0, 0
		for _, far in LOOKS do
			left += High(along + way * points * far, -points) / #LOOKS
			right += High(along + way * points * far, points) / #LOOKS
		end
		local now = Vector2.new(left, right)
		return if before then before:Lerp(now, share) else now
	end
	local back = Sides(-1, if last then last.Back.Min else nil)
	-- The road's middle lies `lean * s + bend * s * s` to the right, s metres behind.
	local x1, s1 = Off(frame, along, -points * NEAR)
	local x2, s2 = Off(frame, along, -points * FAR)
	local bend = (x2 / s2 - x1 / s1) / math.max(s2 - s1, 5)
	local lean = x1 / s1 - bend * s1
	local at = frame.Position
	return {
		Back = Rect.new(back.X, back.Y, math.clamp(lean, -1.5, 1.5), math.clamp(bend, -0.03, 0.03)),
		Fore = Sides(1, if last then last.Fore else nil),
		Place = points * Vector3.new(ahead.X, ahead.Z, along - at.X * ahead.X - at.Z * ahead.Z),
	}
end

return Woods
