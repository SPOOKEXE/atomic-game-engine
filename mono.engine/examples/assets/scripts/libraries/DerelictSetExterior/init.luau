--!strict
-- The outside of the ring station KR-209 HALCYON and the tug MOTH 6, for shots 1 to 5 and 14.
local Types = require(script.Parent.DerelictShow.Types)
local Plating = require(script.Plating)
local Ring = require(script.Ring)
local Stock = require(script.Stock)

local function build(parent: Instance, origin: CFrame)
	local plates = { Hull = { Material = Plating.Ring(-40, -72, 4) } }
	local a = Ring.Sector("SectorA", 1, 0.5, 3, true, plates)
	local b = Ring.Sector("SectorB", 2, 0.5, 3, true, plates)
	for index, item in { a, b } do
		Stock.Put(item, parent, origin * CFrame.new(130, 0, 0) * Ring.Stand * CFrame.Angles(0, 0, math.rad(150 + index * 30)))
	end
	print("exterior tris", Stock.Triangles, Stock.Placed, Stock.Draws)
end

local Exterior: Types.SetModule = {
	Name = "Exterior",
	Build = build,
	Shots = {
		{ Id = 1, Seconds = 5, Look = "OrbitDay", Keys = { { At = 0, Eye = Vector3.new(190, 20, 160), Aim = Vector3.new(130, 0, 50), Fov = 45 } } },
	},
}
return Exterior
