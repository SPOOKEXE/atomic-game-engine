--!strict
-- Where the windscreen is in the car and how its wiper goes over it. Numbers only: the cockpit draws the arm from
-- them, the water on the glass is wiped by them, and both agree.

local Shape = require(script.Parent.Parent.RallyBody.Shape)

local Glass = {}

-- The sheet in the car's frame, metres, as the body has it. It leans back from its base to its top.
local foot, head = Shape.ScreenFoot, Shape.ScreenHead
Glass.Base = Vector3.new(foot.x, foot.y, foot.z)
Glass.Top = Vector3.new(head.x, head.y, head.z)
Glass.HalfBase = Shape.ScreenHalfFoot
Glass.HalfTop = Shape.ScreenHalfHead
Glass.Height = (Glass.Top - Glass.Base).Magnitude -- along the glass

local up = (Glass.Top - Glass.Base).Unit
-- The glass in the car's frame: the middle of its base, +X to the right, +Y up along the glass, +Z into the cabin.
Glass.Frame = CFrame.fromMatrix(Glass.Base, Vector3.xAxis, up)

-- `Shape.Windscreen` measured in that frame. With `square` the square of how far out a place is (0 in the middle, 1 at
-- the side), the bowed glass stands off the flat sheet by square * (Along - AlongLess * up) up along it, and by
-- square * (Into + IntoMore * up) - Bulge * up * (1 - up) into the cabin.
local taper = Shape.ScreenBackFoot - Shape.ScreenBackHead
Glass.Along = Shape.ScreenBackFoot * up.Z
Glass.AlongLess = taper * up.Z + Shape.ScreenDrop * up.Y
Glass.Into = Shape.ScreenBackFoot * up.Y
Glass.IntoMore = Shape.ScreenDrop * up.Z - taper * up.Y
Glass.Bulge = Shape.ScreenBulge

-- One arm, whose shaft stands in the middle under the glass. All of this is measured in the flat sheet through the
-- middle of the glass, which itself is bowed: its sides stand further back (`RallyBody.Shape.Windscreen`).
Glass.Pivot = Vector2.new(0, -0.02) -- metres right of the middle and up along the glass from its base
Glass.BladeInner = 0.17 -- metres from the shaft to the blade's two ends; the tip goes up to a hand under the roof
Glass.BladeOuter = 0.73
-- Radians above +X at which the blade rests, on the right: any lower and the tip would run over the rubber.
Glass.Park = 0.47
Glass.Sweep = 2.2 -- from there to where it turns, as low on the left
Glass.Period = 1.3 -- seconds there and back

-- How far the blade is from its rest, in radians, turning to the left as the driver sees it.
function Glass.Angle(seconds: number): number
	return Glass.Sweep * (0.5 - 0.5 * math.cos(2 * math.pi * seconds / Glass.Period))
end

-- How far into the cabin the bowed glass stands behind the flat sheet at a place on it.
local function Bowed(x: number, y: number): number
	local up = math.clamp(y / Glass.Height, 0, 1)
	local across = x / (Glass.HalfBase + (Glass.HalfTop - Glass.HalfBase) * up)
	return across * across * (Glass.Into + Glass.IntoMore * up) - Glass.Bulge * up * (1 - up)
end

-- The arm in the car's frame: its shaft at the origin, the blade along +X with its tip on the glass, +Z into the cabin.
function Glass.Arm(seconds: number): CFrame
	local angle = Glass.Park + Glass.Angle(seconds)
	local reach = Glass.BladeOuter
	local lift = Bowed(Glass.Pivot.X + math.cos(angle) * reach, Glass.Pivot.Y + math.sin(angle) * reach)
	return Glass.Frame
		* CFrame.new(Glass.Pivot.X, Glass.Pivot.Y, 0)
		* CFrame.Angles(0, 0, angle)
		* CFrame.Angles(0, -math.atan(lift / reach), 0)
end

return Glass
