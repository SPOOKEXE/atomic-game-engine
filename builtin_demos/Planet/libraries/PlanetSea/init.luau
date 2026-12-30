--!native
--!strict
--!optimize 2
-- What lives in the waters of a planet: the plants and animals of its seas, lakes and rivers, near the eye alone.

local ReefForms = script.Parent.ReefForms
local Mesh = require(script.Parent.ReefKit.Mesh)
local Look = require(script.Parent.ReefKit.Look)
local Schools = require(ReefForms.Schools)
local Swim = require(ReefForms.Swim)
local Beds = require(script.Beds)
local Grid = require(script.Grid)

local PlanetSea = {}
PlanetSea.Dives = require(script.Dives)

function PlanetSea.new(ground: Terrain, planet: TerrainPlanet, camera: Camera): any
	local folder = Instance.new("Folder")
	folder.Name = "PlanetSea"
	folder.Parent = workspace
	local b = Mesh.New(200)
	for blade = 0, 2 do
		local turn = blade * 2.1
		local side = Vector3.new(math.cos(turn), 0, math.sin(turn))
		for face = 0, 1 do
			local first = b.Count
			for step = 0, 8 do
				for edge = -1, 1, 2 do
					Mesh.Point(b, Vector3.new(0, step * 0.25, 0) + side * edge * 0.06, Vector3.new(-side.Z, 0, side.X) * (1 - 2 * face))
					Mesh.Row(b, 0, step / 8, 0, 0, 0)
				end
			end
			Mesh.Grid(b, first, 2, 9, face == 1)
		end
	end
	Mesh.Point(b, Vector3.new(-1, -2, -1), Vector3.yAxis)
	Mesh.Point(b, Vector3.new(1, 2, 1), Vector3.yAxis)
	local shape = Mesh.Finish(b, "PlanetSeaProof")
	local shader = Look.Shader("PlanetSeaProofLook", [[
void Vertex(inout VertexInput v) {
	float t = v.Attribute[0].x;
	MoveLocal(v, vec3(0.5 * t * t * sin(v.Time + v.Random * 6.28), 0.0, 0.0));
}
void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(0.2, 0.35, 0.05); }
]])
	local part = Mesh.Part("Weed", shape, Look.Material("PlanetSeaProof", shader), CFrame.identity, game:GetService("ReplicatedStorage"))
	local bed = Beds.new("Weeds", { part }, 64, 0, folder)
	local grid = Grid.new(planet.Radius, 16)
	local held: { [number]: Beds.Slot } = {}

	local fish = {}
	for index = 1, 80 do
		fish[index] = {
			Place = Vector3.new(0.7 * Mesh.Chance(1, index, 1), 6.28 * Mesh.Chance(1, index, 2), Mesh.Chance(1, index, 3)),
			Seed = Mesh.Chance(1, index, 4), Size = 0.25, Pace = 0.6, Mode = Swim.Mill, Set = { 3, 0.7, 0.6, 0 },
		}
	end
	local school = Mesh.Part("School", Schools.Shape("Proof", "Fusilier", "Near", fish, 5), Schools.Dress(true), CFrame.identity, folder)
	local tells = 0
	return {
		Step = function()
			local eye = camera.CFrame.Position
			local way = workspace:GetUpAt(eye)
			local latitude, longitude = math.deg(math.asin(math.clamp(way.Y, -1, 1))), math.deg(math.atan2(way.X, way.Z))
			local seen: { [number]: boolean } = {}
			local depth = planet:GetAltitudeAt(eye)
			if depth < 100 and planet:GetClimateAt(eye) ~= nil then
				grid:Near(latitude, longitude, 40, function(key, row, column)
					seen[key] = true
					if held[key] then
						return
					end
					local cell = grid:At(row, column)
					local middle = planet:PointAt(cell.Latitude, cell.Longitude, planet:GetAltitudeAt(eye))
					local up = workspace:GetUpAt(middle)
					local north = (Vector3.yAxis - up * up.Y).Unit
					local east = north:Cross(up)
					local home, zero = bed:HomeAt(middle)
					local points = buffer.create(64 * 48)
					for index = 0, 39 do
						local at = middle + north * (Grid.Hash(key, index, 1) * 2 - 1) * cell.North + east * (Grid.Hash(key, index, 2) * 2 - 1) * cell.East
						at -= up * (ground:GetDistance(at) or 0)
						at -= up * (ground:GetDistance(at) or 0)
						Beds.Write(points, index, at - zero, up, Grid.Hash(key, index, 3) * 6.28, Vector3.one, Color3.new(1, 1, 1), 1, 0)
					end
					held[key] = bed:Lay(home, points, 40)
				end)
			end
			for key, slot in held do
				if not seen[key] then
					bed:Take(slot)
					held[key] = nil
				end
			end
			local up = way
			local north = (Vector3.yAxis - up * up.Y).Unit
			local look = camera.CFrame.LookVector
			local at = eye + (look - up * look:Dot(up)).Unit * 8
			local down = ground:GetDistance(at) or 0
			school.CFrame = CFrame.lookAlong(at - up * (down - 1.5), north, up)
			school:SetMaterialParameter("finish", Rect.new(0, 0, 0, time()))
			tells += 1
			if tells == 300 then
				local count = 0
				for _ in held do count += 1 end
				print(`PlanetSea: {count} cells, eye {depth} m, {down} over the bed`)
			end
		end,
	}
end

return PlanetSea
