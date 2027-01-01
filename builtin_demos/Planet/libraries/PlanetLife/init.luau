--!native
--!strict
--!optimize 2
-- The animals of a planet. Each piece of its ground has its groups of them, the same for everybody: they come from the
-- planet's `Seed`, the biomes of the place and the shared clock. Nothing of it is sent or saved, no animal is a part, and
-- there is none far from the eye.
--
--     local life = PlanetLife.new(planet, workspace.Terrain)
--     RunService.Heartbeat:Connect(function(delta) life:Step(workspace:GetServerTimeNow(), delta, camera.CFrame.Position) end)
--
-- The kinds are in the libraries beside this one, one for each biome: `Kinds.Biomes` lists them. `Kinds` says what a kind
-- is, `Body` builds one, `Coat` and `Rig` are its look and how it moves on the graphics card, `Herds` where each is.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Body = require(script.Body)
local Chance = require(script.Chance)
local Cells = require(script.Cells)
local Coat = require(script.Coat)
local Herds = require(script.Herds)
local Kinds = require(script.Kinds)
local Land = require(script.Land)
local Rig = require(script.Rig)

local PlanetLife = {}
PlanetLife.Body, PlanetLife.Coat, PlanetLife.Kinds, PlanetLife.Rig = Body, Coat, Kinds, Rig

export type Species = Kinds.Species

local POINT = 48
-- The widest view, in degrees from top to bottom, whose corners lie within a cone of so many to each side.
local WIDEST, OUTSIDE = 75, math.rad(63)
local OUTSIDE_SIN, OUTSIDE_COS = math.sin(OUTSIDE), math.cos(OUTSIDE)
local HIDDEN = 0xFFFFFFFF
-- Meshes that one `InstanceGroup` holds, and animals that are drawn at most.
local MESHES, MOST = 32, 200
-- Over this many metres above the ground nothing lives.
local CEILING = 3000
-- Probes of the ground in one frame before no more groups are laid out.
local PROBES = 20
-- Metres to the eye within which each animal feels the ground under itself.
local NEAR = 45

-- The kinds of a library beside this one, or none where it is missing or broken.
local function kindsOf(library: string): { Species }
	-- "PlanetSea.Animals" is the module Animals in the library PlanetSea.
	local module: Instance? = script.Parent
	for _, name in string.split(library, ".") do
		module = if module ~= nil then module:FindFirstChild(name) else nil
	end
	if module == nil then
		return {}
	end
	local good, found = pcall(require :: any, module)
	if not good or type(found) ~= "table" then
		warn(`PlanetLife: {library}: {found}`)
		return {}
	end
	local kinds: { Species } = {}
	for _, one in found :: { Species } do
		local faults = Kinds.Faults(one)
		if #faults == 0 then
			table.insert(kinds, one)
		else
			warn(`PlanetLife: {library}: {one.Name}: {table.concat(faults, "; ")}`)
		end
	end
	return kinds
end

-- All kinds by biome, those of the water under `Kinds.Water`.
function PlanetLife.All(): { [string]: { Species } }
	local all: { [string]: { Species } } = {}
	for _, biome in Kinds.Biomes do
		all[biome.Name] = kindsOf(biome.Library)
	end
	all[Kinds.Water] = kindsOf(Kinds.WaterLibrary)
	return all
end

-- --- meshes -------------------------------------------------------------------

local LAYOUT = {
	IndexFormat = "u32", Stride = Body.Stride, Position = 0, Normal = 12, UV = 24,
	Attribute0 = 32, Attribute1 = 48, Attribute2 = 64, Attribute3 = 80,
}

-- What `Body` built as a part that a group draws. It waits in storage.
function PlanetLife.Part(name: string, built: Body.Built, material: Material): MeshPart
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = ReplicatedStorage
	local points, order = buffer.create(built.Count * Body.Stride), buffer.create(built.Corners * 4)
	buffer.copy(points, 0, built.Points, 0, buffer.len(points))
	buffer.copy(order, 0, built.Order, 0, buffer.len(order))
	local layout = table.clone(LAYOUT) :: any
	layout.VertexCount = built.Count
	-- Whoever hands the engine a mesh waits for the end of the frame.
	task.spawn(function()
		if not mesh:SetGeometryFromBuffer(layout, points, order) then
			warn(`PlanetLife: the mesh of {name} was refused`)
		end
	end)
	local part = Instance.new("MeshPart")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CanTouch = false
	part.Size = built.High - built.Low
	part.MeshId = mesh.ContentId
	part.Color = Color3.new(1, 1, 1)
	part.MaterialInstance = material
	part.Parent = ReplicatedStorage
	return part
end

type Drawn = {
	Group: InstanceGroup,
	-- How many of its meshes are given away, and the points: 48 bytes a slot.
	Meshes: number,
	Points: buffer,
	Free: { number },
	Used: number,
	Shown: boolean,
	-- Whether a point changed since they were last sent, its number among the groups, and when one of its herds was near.
	Changed: boolean,
	Order: number,
	Near: number,
}

type Stock = {
	Species: Species,
	Material: Material,
	Drawn: Drawn,
	-- The number of the first of its meshes in the group. One look has three, near to far.
	First: number,
	Looks: number,
	-- How many are built so far, the far ones first.
	Built: number,
	-- Metres from its feet to its highest place.
	Tall: number,
}

type Cell = {
	-- Where water ends in it, each as a wet place and a dry one, in degrees. Nil until a kind of the shore asks.
	Shores: { { number } }?, Homes: { Cells.Home }, Herds: { [number]: Herds.Herd | false }, Row: number, Column: number }

export type Life = {
	Step: (self: Life, clock: number, delta: number, eye: Vector3) -> (),
	-- Lays out all that is in reach of a place at once, for a picture right after a jump.
	Settle: (self: Life, clock: number, eye: Vector3) -> (),
	-- The nearest animal of a biome or of one kind: its place, its way ahead, its group's middle, and its kind.
	Nearest: (self: Life, eye: Vector3, wanted: string?) -> (Vector3?, Vector3, Vector3, Species?),
	-- The places of all animals of the group that the nearest one belongs to.
	Group: (self: Life, eye: Vector3, wanted: string?) -> { Vector3 },
	-- True: nothing shies from the eye, for a picture from near by.
	Calm: boolean,
	-- Animals and groups drawn in the last frame.
	Count: number,
	Groups: number,
	Destroy: (self: Life) -> (),
}

-- `only` keeps one biome or one kind.
function PlanetLife.new(planet: TerrainPlanet, ground: Terrain, only: string?): Life
	local radius, seed = planet.Radius, planet.Seed
	local all = PlanetLife.All()
	local hashes: { [Species]: number } = {}
	local biomeOf: { [Species]: string } = {}
	local reach = 0
	for biome, list in all do
		for index = #list, 1, -1 do
			local one = list[index]
			if only ~= nil and only ~= biome and only ~= one.Name then
				table.remove(list, index)
			else
				hashes[one] = Kinds.Hash(one.Name)
				biomeOf[one] = biome
				reach = math.max(reach, one.Reach + one.Roam + one.Spread)
			end
		end
	end

	local life = { Count = 0, Groups = 0, Calm = false }
	local cells: { [number]: Cell } = {}
	local herds: { Herds.Herd } = {}
	local stocks: { [Species]: Stock } = {}
	local drawns: { Drawn } = {}
	local waiting: { Stock } = {}
	local plants: Instance? = nil

	-- The frame of all points: a level plane at a place near the eye, that stands still on the planet.
	local anchored = false
	local latitude, longitude, altitude = 0, 0, 0
	local middle, right, up, back = Vector3.zero, Vector3.xAxis, Vector3.yAxis, Vector3.zAxis
	-- The way from the planet's middle to it, in full numbers.
	local ax, ay, az = 0, 1, 0
	local scannedX, scannedZ = math.huge, math.huge
	-- Where the eye was when all groups in its reach were last laid out.
	local laidX, laidZ = math.huge, math.huge

	local function wayOf(lat: number, lon: number): (number, number, number)
		local a, b = math.rad(lat), math.rad(lon)
		return math.cos(a) * math.sin(b), math.sin(a), math.cos(a) * math.cos(b)
	end

	local function degreesAt(place: Vector3): (number, number)
		local to = place - middle
		-- From the anchor and not from the planet's middle, which is too far off for a Vector3.
		local x = ax * (radius + altitude) + to.X
		local y = ay * (radius + altitude) + to.Y
		local z = az * (radius + altitude) + to.Z
		return math.deg(math.asin(math.clamp(y / math.sqrt(x * x + y * y + z * z), -1, 1))), math.deg(math.atan2(x, z))
	end

	-- A level pair of axes at a place, the same for everybody who asks.
	local function axes(x: number, y: number, z: number): (Vector3, Vector3, Vector3)
		local out = Vector3.new(x, y, z)
		local other = if math.abs(y) < 0.9 then Vector3.yAxis else Vector3.xAxis
		local r = other:Cross(out).Unit
		return r, out, r:Cross(out)
	end

	-- Where a group's plane is against the points' frame.
	local function hang(herd: Herds.Herd)
		local home, land = herd.Home, herd.Land
		local x, y, z = wayOf(home.Latitude, home.Longitude)
		local high = (herd :: any).Altitude :: number
		local far, own = radius + high, radius + altitude
		-- What is subtracted here is a million metres long, so not in Vector3s.
		local dx, dy, dz = x * far - ax * own, y * far - ay * own, z * far - az * own
		herd.OX = dx * right.X + dy * right.Y + dz * right.Z
		herd.OY = dx * up.X + dy * up.Y + dz * up.Z
		herd.OZ = dx * back.X + dy * back.Y + dz * back.Z
		herd.Cos, herd.Sin = land.Right:Dot(right), land.Right:Dot(back)
	end

	local function anchor(eye: Vector3)
		if not anchored then
			-- The eye itself is the first anchor, straight over the place that is wanted.
			ax, ay, az = workspace:GetUpAt(eye).X, workspace:GetUpAt(eye).Y, workspace:GetUpAt(eye).Z
			altitude = planet:GetAltitudeAt(eye)
			middle = eye
		end
		local lat, lon = degreesAt(eye)
		latitude, longitude, altitude = lat, lon, planet:GetAltitudeAt(eye) // 1
		ax, ay, az = wayOf(lat, lon)
		right, up, back = axes(ax, ay, az)
		middle = planet:PointAt(lat, lon, altitude)
		anchored = true
		scannedX = math.huge
		for _, herd in herds do
			hang(herd)
		end
		for _, stock in stocks do
			stock.Material:SetMaterialParameter("sky", Rect.new(up.X, up.Y, up.Z, stock.Species.Reach))
		end
	end

	-- --- what is drawn --------------------------------------------------------

	local function drawnFor(meshes: number): Drawn
		local last = drawns[#drawns]
		if last ~= nil and last.Meshes + meshes <= MESHES then
			return last
		end
		local group = Instance.new("InstanceGroup")
		group.Name = `Animals {#drawns + 1}`
		group.Enabled = false
		group.Parent = workspace
		local points = buffer.create(MOST * POINT)
		local free = {}
		for slot = MOST - 1, 0, -1 do
			buffer.writeu32(points, slot * POINT + 40, HIDDEN)
			table.insert(free, slot)
		end
		local made: Drawn = { Group = group, Meshes = 0, Points = points, Free = free, Used = 0, Shown = false, Changed = true, Order = #drawns + 1, Near = 0 }
		table.insert(drawns, made)
		return made
	end

	local function stockOf(species: Species): Stock
		local known = stocks[species]
		if known ~= nil then
			return known
		end
		local looks = if species.Variants ~= nil then #species.Variants else 1
		local material = Coat.Material(species)
		material:SetMaterialParameter("sky", Rect.new(up.X, up.Y, up.Z, species.Reach))
		local drawn = drawnFor(looks * 3)
		local made: Stock = { Species = species, Material = material, Drawn = drawn, First = drawn.Meshes + 1, Looks = looks, Built = 0, Tall = 0 }
		drawn.Meshes += looks * 3
		stocks[species] = made
		table.insert(waiting, made)
		return made
	end

	-- The mesh that is being built, and when it has to wait for the next frame.
	local making: thread? = nil
	local pause = 0
	local function rest()
		if os.clock() > pause then
			coroutine.yield()
		end
	end

	-- Builds one mesh that is still wanted.
	local function buildOne()
		local stock = waiting[1]
		local level = 3 - stock.Built // stock.Looks
		local look = stock.Built % stock.Looks + 1
		local species = stock.Species
		local good, built = pcall(Body.Make, species, level, look, rest)
		if good then
			local made = built :: Body.Built
			local part = PlanetLife.Part(`{species.Name} {look}.{level}`, made, stock.Material)
			stock.Tall = math.max(stock.Tall, made.High.Y - species.Length * 0.25)
			-- Shadows of what is far off cost more than they show.
			part.CastShadow = level < 3
			local mesh = Instance.new("InstanceMesh")
			mesh.Template = part
			mesh.Index = stock.First + (look - 1) * 3 + level - 1
			mesh.Parent = stock.Drawn.Group
		else
			warn(`PlanetLife: {species.Name}: {built}`)
		end
		stock.Built += 1
		if stock.Built == stock.Looks * 3 then
			table.remove(waiting, 1)
		end
	end

	-- Goes on with it for so many seconds. Some take 11 ms, and many are wanted where the biome changes.
	local function build(seconds: number)
		if making == nil and #waiting > 0 then
			making = coroutine.create(buildOne)
		end
		if making ~= nil then
			pause = os.clock() + seconds
			local good, fault = coroutine.resume(making)
			if not good then
				warn(`PlanetLife: {fault}`)
			end
			if coroutine.status(making) == "dead" then
				making = nil
			end
		end
	end

	local function hide(stock: Stock, one: Herds.Member)
		if one.Slot >= 0 then
			local drawn = stock.Drawn
			buffer.writeu32(drawn.Points, one.Slot * POINT + 40, HIDDEN)
			table.insert(drawn.Free, one.Slot)
			drawn.Used -= 1
			drawn.Changed = true
			one.Slot = -1
		end
	end

	local write = buffer.writef32
	-- The point of an animal: its place and turn in the points' frame, and what its body does.
	local function show(herd: Herds.Herd, stock: Stock, one: Herds.Member, level: number)
		local drawn = stock.Drawn
		if one.Slot < 0 then
			if #drawn.Free == 0 then
				return
			end
			local free = table.remove(drawn.Free) :: number
			one.Slot = free
			drawn.Used += 1
		end
		drawn.Changed = true
		local c, s = herd.Cos, herd.Sin
		local x, z = one.PX, one.PZ
		local offset = one.Slot * POINT
		local points = drawn.Points
		-- The way ahead, and up: the ground's own for what walks, leant over for what flies.
		local hx, hz = -math.sin(one.Heading), -math.cos(one.Heading)
		local fx, fz = hx * c - hz * s, hx * s + hz * c
		local ux, uy, uz = -(one.SX * c - one.SZ * s), 1, -(one.SX * s + one.SZ * c)
		local fy = -(ux * fx + uz * fz)
		if one.Pitch ~= 0 or one.Bank ~= 0 then
			fy += math.tan(one.Pitch)
			local lean = math.tan(math.clamp(one.Bank, -1, 1))
			-- Positive leans to the right, which is ahead crossed with up.
			ux += -fz * lean
			uz += fx * lean
		end
		local fl = 1 / math.sqrt(fx * fx + fy * fy + fz * fz)
		fx, fy, fz = fx * fl, fy * fl, fz * fl
		-- Right, then up again, so that the three stand square.
		local rx, ry, rz = fy * uz - fz * uy, fz * ux - fx * uz, fx * uy - fy * ux
		local rl = 1 / math.sqrt(rx * rx + ry * ry + rz * rz)
		rx, ry, rz = rx * rl, ry * rl, rz * rl
		ux, uy, uz = ry * fz - rz * fy, rz * fx - rx * fz, rx * fy - ry * fx
		-- The turn whose columns are right, up and back, as a quaternion with w not negative.
		local bx, by, bz = -fx, -fy, -fz
		local qx, qy, qz, qw
		local trace = rx + uy + bz
		if trace > 0 then
			local k = 0.5 / math.sqrt(trace + 1)
			qw, qx, qy, qz = 0.25 / k, (uz - by) * k, (bx - rz) * k, (ry - ux) * k
		elseif rx > uy and rx > bz then
			local k = 0.5 / math.sqrt(1 + rx - uy - bz)
			qw, qx, qy, qz = (uz - by) * k, 0.25 / k, (ux + ry) * k, (bx + rz) * k
		elseif uy > bz then
			local k = 0.5 / math.sqrt(1 + uy - rx - bz)
			qw, qx, qy, qz = (bx - rz) * k, (ux + ry) * k, 0.25 / k, (by + uz) * k
		else
			local k = 0.5 / math.sqrt(1 + bz - rx - uy)
			qw, qx, qy, qz = (ry - ux) * k, (bx + rz) * k, (by + uz) * k, 0.25 / k
		end
		if qw < 0 then
			qx, qy, qz = -qx, -qy, -qz
		end
		write(points, offset, herd.OX + x * c - z * s)
		write(points, offset + 4, herd.OY + one.PY)
		write(points, offset + 8, herd.OZ + x * s + z * c)
		write(points, offset + 12, qx)
		write(points, offset + 16, qy)
		write(points, offset + 20, qz)
		write(points, offset + 24, one.Size)
		write(points, offset + 28, one.Size)
		write(points, offset + 32, one.Size)
		local tint = math.floor(one.Tint * 255)
		buffer.writeu32(points, offset + 36, tint * 65793 + 4278190080)
		buffer.writeu32(points, offset + 40, stock.First + (one.Variant - 1) * 3 + level - 1)
		write(points, offset + 44, Rig.Pack(one.Gait, one.Turn))
	end

	-- --- which groups there are -----------------------------------------------

	local function drop(herd: Herds.Herd)
		local stock = stocks[herd.Species]
		if stock ~= nil then
			for _, one in herd.Members do
				hide(stock, one)
				-- Whoever meets it again finds it where it is by then.
				one.Placed = false
			end
		end
	end

	-- The cells in reach of a place, those that are new filled with their groups' homes.
	local function scan(eyeX: number, eyeZ: number, eye: Vector3)
		scannedX, scannedZ = eyeX, eyeZ
		laidX = math.huge
		local lat, lon = degreesAt(eye)
		local seen: { [number]: boolean } = {}
		Cells.Around(radius, lat, lon, reach, function(row: number, column: number)
			local key = Cells.Key(row, column)
			seen[key] = true
			if cells[key] ~= nil then
				return
			end
			local atLat, atLon = Cells.Place(radius, row, column, 0.5, 0.5)
			local place = planet:PointAt(atLat, atLon, 0)
			local shares = planet:GetBiomeAt(place)
			if shares == nil then
				return
			end
			if #all[Kinds.Water] > 0 then
				shares[Kinds.Water] = 1
			end
			cells[key] = { Homes = Cells.Homes(seed, radius, row, column, shares, all, hashes), Herds = {}, Row = row, Column = column }
		end)
		for key, cell in cells do
			if not seen[key] then
				for _, herd in cell.Herds do
					if herd then
						drop(herd)
						local at = table.find(herds, herd)
						if at ~= nil then
							table.remove(herds, at)
						end
					end
				end
				cells[key] = nil
			end
		end
	end

	-- Lays a group out: its plane at the ground of its home. False where nothing of the kind can live.
	-- `level` is how high the water stands that a kind of the shore lives by.
	local function settle(home: Cells.Home, level: number?): Herds.Herd | false
		local species = home.Species
		local x, y, z = wayOf(home.Latitude, home.Longitude)
		local r, out, b = axes(x, y, z)
		local high = altitude + 1500
		local above = planet:PointAt(home.Latitude, home.Longitude, high)
		local water: WaterSample? = nil
		local place: Vector3?
		if species.Way == "Swim" then
			water = workspace:GetWaterAt(above)
			place = if water ~= nil then planet:PointAt(home.Latitude, home.Longitude, planet.SeaLevel) else nil
			local need = species.Water :: any
			local sea = water ~= nil and math.abs((water :: WaterSample).RestHeight - planet.SeaLevel) < 0.3
			if water == nil or need.Salt and not sea or need.Fresh and sea then
				return false
			end
			if need.Warm ~= nil then
				local climate = planet:GetClimateAt(above)
				if climate == nil or climate.Temperature < need.Warm[1] or climate.Temperature > need.Warm[2] then
					return false
				end
			end
			if not sea then
				-- A lake stands higher than the sea: its bed is the ground, and its surface that far over it.
				local bed = ground:FindGround(above, out * -3000)
				place = if bed ~= nil then bed + out * (water :: WaterSample).Depth else nil
			end
		else
			place = ground:FindGround(above, out * -3000)
			Land.Probes += 12
			if place ~= nil and (species.Way == "Circle" or species.Way == "Wing") then
				-- Their heights are over the water, and the ground found is its bed.
				water = workspace:GetWaterAt(above)
				place += out * (if water ~= nil then water.Depth else 0)
			end
		end
		if place == nil then
			return false
		end
		local own = planet:GetAltitudeAt(place)
		local land = Land.New(ground, place, r, out, b, if species.Length > 1.1 then 1.5 else 0.8)
		if own > altitude + 1400 then
			return false
		end
		if level ~= nil then
			land.Shore, land.Bank, land.Level = species.Shore, species.Bank, level - own
		end
		local herd = Herds.New(home, land)
		if herd == nil then
			return false
		end
		(herd :: any).Altitude = own
		hang(herd)
		return herd
	end

	local function depthAt(lat: number, lon: number): number?
		local water = workspace:GetWaterAt(planet:PointAt(lat, lon, altitude + 1500))
		return if water ~= nil then water.Depth else nil
	end

	-- All places where a grid of 40 m over a cell goes from water to dry land.
	local function shoresOf(cell: Cell): { { number } }
		local STEPS = 8
		local found: { { number } } = {}
		local wet: { boolean } = {}
		for north = 0, STEPS do
			for east = 0, STEPS do
				local lat, lon = Cells.Place(radius, cell.Row, cell.Column, north / STEPS, east / STEPS)
				local at = north * (STEPS + 1) + east + 1
				wet[at] = depthAt(lat, lon) ~= nil
				for _, other in { if east > 0 then at - 1 else at, if north > 0 then at - STEPS - 1 else at } do
					if wet[other] ~= wet[at] then
						local otherLat, otherLon =
							Cells.Place(radius, cell.Row, cell.Column, (other - 1) // (STEPS + 1) / STEPS, (other - 1) % (STEPS + 1) / STEPS)
						table.insert(found, if wet[at] then { lat, lon, otherLat, otherLon } else { otherLat, otherLon, lat, lon })
					end
				end
			end
		end
		Land.Probes += 20
		return found
	end

	-- Moves the home of a kind of the shore to the water's edge in its cell, and lays it out there.
	local function settleAshore(cell: Cell, home: Cells.Home): Herds.Herd | false
		local shores = cell.Shores or shoresOf(cell)
		cell.Shores = shores
		for try = 0, math.min(#shores, 5) - 1 do
			local shore = shores[(math.floor(Chance(home.Seed, 5, 15) * #shores) + try * 3) % #shores + 1]
			local wetLat, wetLon, dryLat, dryLon = shore[1], shore[2], shore[3], shore[4]
			local toLat, toLon = dryLat - wetLat, dryLon - wetLon
			for _ = 1, 6 do
				local lat, lon = (wetLat + dryLat) / 2, (wetLon + dryLon) / 2
				if depthAt(lat, lon) ~= nil then
					wetLat, wetLon = lat, lon
				else
					dryLat, dryLon = lat, lon
				end
			end
			local above = planet:PointAt(wetLat, wetLon, altitude + 1500)
			local bed = ground:FindGround(above, workspace:GetUpAt(above) * -3000)
			local depth = depthAt(wetLat, wetLon)
			if bed ~= nil and depth ~= nil then
				local level = planet:GetAltitudeAt(bed) + depth
				-- A step up from the edge, or as many as the bank takes.
				local far = 0.03
				while home.Species.Bank ~= nil and far < 1.3 do
					local over = planet:PointAt(dryLat + toLat * far, dryLon + toLon * far, altitude + 1500)
					local foot = ground:FindGround(over, workspace:GetUpAt(over) * -3000)
					Land.Probes += 12
					if foot ~= nil and planet:GetAltitudeAt(foot) > level + home.Species.Bank + 0.1 then
						break
					end
					far += 0.1
				end
				home.Latitude, home.Longitude = dryLat + toLat * far, dryLon + toLon * far
				local herd = settle(home, level)
				if herd then
					return herd
				end
			end
		end
		return false
	end

	-- Lays out the groups that came into reach, until the frame has probed the ground enough.
	local function layOut(eyeX: number, eyeZ: number, limit: number)
		if (eyeX - laidX) ^ 2 + (eyeZ - laidZ) ^ 2 < 15 * 15 then
			return
		end
		for _, cell in cells do
			for index, home in cell.Homes do
				if cell.Herds[index] ~= nil then
					continue
				end
				if Land.Probes > limit then
					return
				end
				local x, y, z = wayOf(home.Latitude, home.Longitude)
				local far = radius + altitude
				local dx, dy, dz = (x - ax) * far, (y - ay) * far, (z - az) * far
				local atX = dx * right.X + dy * right.Y + dz * right.Z - eyeX
				local atZ = dx * back.X + dy * back.Y + dz * back.Z - eyeZ
				local species = home.Species
				-- A home that goes to the shore can lie anywhere in its cell.
				local moves = if species.Shore ~= nil then Cells.Wide * 1.5 else 0
				if atX * atX + atZ * atZ < (species.Reach + species.Roam + species.Spread + 30 + moves) ^ 2 then
					local herd = if species.Shore ~= nil then settleAshore(cell, home) else settle(home)
					cell.Herds[index] = herd
					if herd then
						table.insert(herds, herd)
						stockOf(species)
					end
				end
			end
		end
		laidX, laidZ = eyeX, eyeZ
	end

	local function hideAll()
		for _, herd in herds do
			drop(herd)
		end
		table.clear(herds)
		table.clear(cells)
		scannedX = math.huge
	end

	-- The shared grid is too coarse for a bump under the feet. An animal near the eye asks for its own place now and then,
	-- a few of them in one frame.
	local function feel(land: Land.Land, one: Herds.Member, clock: number, delta: number, square: number)
		if one.High > 0 then
			one.Off, one.Wants = 0, 0
			return
		end
		one.PY += one.Off
		if delta == 0 or square < NEAR * NEAR and clock > one.Asked and Land.Probes < 8 then
			one.Asked = clock + 0.2
			Land.Probes += 1
			-- Under one that stands there is nothing new, but for ground that got finer as the eye came nearer.
			local walked = (one.PX - one.AskedX) ^ 2 + (one.PZ - one.AskedZ) ^ 2
			if delta > 0 and walked < 0.002 then
				one.Asked = clock + 1.5
			end
			one.AskedX, one.AskedZ = one.PX, one.PZ
			local far = ground:GetDistance(land.Middle + land.Right * one.PX + land.Up * one.PY + land.Back * one.PZ) :: number?
			one.Wants = one.Off - math.clamp(far or 0, -0.4, 0.4)
		end
		local on = (one.Wants - one.Off) * (if delta == 0 then 1 else math.min(8 * delta, 1))
		one.Off += on
		one.PY += on
	end

	local ticks, sorted = 0, 0
	-- Whether the planet's map is there.
	local ready = false
	local lastFrame = CFrame.identity
	local function nearer(a: Herds.Herd, b: Herds.Herd): boolean
		return a.Far < b.Far
	end

	local function step(clock: number, delta: number, eye: Vector3, limit: number)
		Land.Probes = 0
		if not ready then
			ready = planet:GetClimateAt(eye) ~= nil
			if not ready then
				return
			end
		end
		if anchored then
			middle = planet:PointAt(latitude, longitude, altitude)
		end
		local to = eye - middle
		local eyeX, eyeY, eyeZ = to:Dot(right), to:Dot(up), to:Dot(back)
		if not anchored or eyeX * eyeX + eyeZ * eyeZ > 2500 * 2500 then
			anchor(eye)
			to = eye - middle
			eyeX, eyeY, eyeZ = to:Dot(right), to:Dot(up), to:Dot(back)
		end
		if (eyeX - scannedX) ^ 2 + (eyeZ - scannedZ) ^ 2 > 45 * 45 then
			scan(eyeX, eyeZ, eye)
		end
		layOut(eyeX, eyeZ, limit)
		build(0.002)

		ticks += 1
		for _, herd in herds do
			local dx, dy, dz = eyeX - herd.OX, eyeY - herd.OY, eyeZ - herd.OZ
			herd.Far = math.sqrt(dx * dx + dy * dy + dz * dz)
		end
		if ticks % 16 == 0 or delta == 0 or #herds ~= sorted then
			-- Nearest groups first, so that those past the most there may be are the furthest.
			table.sort(herds, nearer)
			sorted = #herds
		end
		local count, groups = 0, 0
		-- The way the picture looks, on a machine that has one.
		local camera = workspace.CurrentCamera :: Camera?
		local lookX, lookY, lookZ = 0, 0, 0
		local looks = false
		if camera ~= nil and camera.FieldOfView <= WIDEST and (camera.CFrame.Position - eye).Magnitude < 1 then
			local look = camera.CFrame.LookVector
			looks, lookX, lookY, lookZ = true, look:Dot(right), look:Dot(up), look:Dot(back)
		end
		for _, herd in herds do
			local species = herd.Species
			local stock = stocks[species]
			local land = herd.Land
			land.Middle = middle + right * herd.OX + up * herd.OY + back * herd.OZ
			if herd.Far > species.Reach + species.Roam + species.Spread + 40 or stock.Built < stock.Looks or count + #herd.Members > MOST or Land.Probes > limit * 4 then
				drop(herd)
				herd.Shown, herd.Near = 0, 0
				continue
			end
			-- What looks smaller than some 20 pixels of a picture 720 high moves every second frame, and later every fourth.
			herd.Owed += delta
			local long = math.max(species.Length, stock.Tall) * species.Size[2]
			local out = herd.Near
			-- But none goes by more than about a pixel at once: a goose moves in every frame up to 200 metres off.
			local slow = out * 0.12 / math.max(herd.Quick, 0.1)
			local every = if out < math.min(long * 26, 45) or slow < 2 then 1 elseif out < math.min(long * 60, 110) or slow < 4 then 2 else 4
			if looks and every < 4 then
				-- A group wholly beside the picture can wait: the ball about it is outside a cone round the view. The ball is
				-- wider than the group, for its shadows.
				local ball = herd.Wide + 12 + long * 2
				local shift = ball / OUTSIDE_SIN
				local x = herd.OX + herd.MX * herd.Cos - herd.MZ * herd.Sin - eyeX + lookX * shift
				local y = herd.OY + herd.MY - eyeY + lookY * shift
				local z = herd.OZ + herd.MX * herd.Sin + herd.MZ * herd.Cos - eyeZ + lookZ * shift
				if x * lookX + y * lookY + z * lookZ < math.sqrt(x * x + y * y + z * z) * OUTSIDE_COS then
					every = 4
				end
			end
			local drawn = stock.Drawn
			if herd.Shown == 0 then
				-- Laid out, and none of it in reach yet.
				every = 12
			elseif every == 1 then
				drawn.Near = ticks
			end
			-- To send a group costs more than to move a herd: with nothing near in it, all its herds move in the same frame.
			local turn = if drawn.Near >= ticks - 1 or every == 12 then herd.Home.Seed else drawn.Order
			if every > 1 and delta > 0 and herd.Near > 0 and (ticks + turn) % every ~= 0 then
				count += herd.Shown
				groups += 1
				continue
			end
			local passed, before, quick = herd.Owed, count, 0
			local nearest = math.huge
			local x0: number, x1: number, y0: number = math.huge, -math.huge, math.huge
			local y1: number, z0: number, z1: number = -math.huge, math.huge, -math.huge
			herd.Owed = 0
			if herd.Far < 160 and clock > herd.Checked + 4 and Land.Probes < limit and species.Way ~= "Wing" and species.Way ~= "Circle" then
				herd.Checked = clock
				plants = plants or ground:FindFirstChildWhichIsA("VegetationLayer")
				Herds.Shun(herd, plants, clock)
				Land.Probes += 10
			end
			groups += 1
			local dx, dz = eyeX - herd.OX, eyeZ - herd.OZ
			local ex, ey, ez = dx * herd.Cos + dz * herd.Sin, eyeY - herd.OY, dz * herd.Cos - dx * herd.Sin
			local walks = species.Way == "Herd" or species.Way == "Flock"
			-- Steps down in detail by how large it looks. Those that are there keep theirs a little longer.
			local nearBy, farOff = math.clamp(long * 14, 6, 45), math.clamp(long * 32, 14, 70)
			for _, one in herd.Members do
				Herds.Move(herd, one, clock, passed, if life.Calm then 1e6 else ex, ey, ez)
				quick = math.max(quick, one.Speed)
				if walks then
					feel(land, one, clock, passed, (one.PX - ex) ^ 2 + (one.PZ - ez) ^ 2)
				end
				local ox, oy, oz = one.PX - ex, one.PY - ey, one.PZ - ez
				local far = math.sqrt(ox * ox + oy * oy + oz * oz)
				nearest = math.min(nearest, far)
				x0 = math.min(x0, one.PX)
				x1 = math.max(x1, one.PX)
				y0 = math.min(y0, one.PY)
				y1 = math.max(y1, one.PY)
				z0 = math.min(z0, one.PZ)
				z1 = math.max(z1, one.PZ)
				if far > species.Reach then
					hide(stock, one)
					continue
				end
				local level = one.Level
				if level == 0 then
					level = if far < nearBy then 1 elseif far < farOff then 2 else 3
				elseif level == 1 and far > nearBy * 1.1 or level == 2 and far > farOff * 1.1 then
					level += 1
				elseif level == 2 and far < nearBy or level == 3 and far < farOff then
					level -= 1
				end
				one.Level = level
				-- A nearer mesh may still be on its way.
				if stock.Built < stock.Looks * (4 - level) then
					level = 4 - stock.Built // stock.Looks
				end
				show(herd, stock, one, level)
				count += 1
			end
			herd.Shown, herd.Quick, herd.Near = count - before, quick, nearest
			herd.MX, herd.MY, herd.MZ = (x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2
			local wideX, wideY, wideZ = x1 - x0, y1 - y0, z1 - z0
			herd.Wide = math.sqrt(wideX * wideX + wideY * wideY + wideZ * wideZ) / 2
		end
		life.Count, life.Groups = count, groups

		local frame = CFrame.fromMatrix(middle, right, up, back)
		-- The world's origin follows the eye, and the points' frame with it.
		local moved = frame ~= lastFrame
		lastFrame = frame
		for _, drawn in drawns do
			if drawn.Used > 0 then
				if drawn.Changed or moved then
					drawn.Changed = false
					drawn.Group.CFrame = frame
					drawn.Group:SetPoints(drawn.Points)
				end
				if not drawn.Shown then
					drawn.Group.Enabled, drawn.Shown = true, true
				end
			elseif drawn.Shown then
				drawn.Group.Enabled, drawn.Shown = false, false
			end
		end
	end

	local high = false
	function life.Step(_: Life, clock: number, delta: number, eye: Vector3)
		-- Above the ceiling, and far out in space, there is nothing to do at all.
		local altitudeNow = planet:GetAltitudeAt(eye)
		if altitudeNow > CEILING + planet.Relief then
			if not high then
				high = true
				hideAll()
				for _, drawn in drawns do
					drawn.Group.Enabled, drawn.Shown = false, false
				end
			end
			return
		end
		high = false
		step(clock, math.min(delta, 0.25), eye, PROBES)
	end

	function life.Settle(_: Life, clock: number, eye: Vector3)
		high = false
		for _ = 1, 3 do
			step(clock, 0, eye, 100000)
		end
		while #waiting > 0 do
			build(math.huge)
		end
		step(clock, 0, eye, 100000)
	end

	local function nearest(eye: Vector3, wanted: string?): (Herds.Herd?, Herds.Member?)
		local best, group, animal = math.huge, nil :: Herds.Herd?, nil :: Herds.Member?
		for _, herd in herds do
			if wanted ~= nil and wanted ~= biomeOf[herd.Species] and wanted ~= herd.Species.Name then
				continue
			end
			local land = herd.Land
			local to = eye - land.Middle
			local x, y, z = to:Dot(land.Right), to:Dot(land.Up), to:Dot(land.Back)
			for _, one in herd.Members do
				local far = (one.PX - x) ^ 2 + (one.PY - y) ^ 2 + (one.PZ - z) ^ 2
				if one.Slot >= 0 and far < best then
					best, group, animal = far, herd, one
				end
			end
		end
		return group, animal
	end

	local function placeOf(herd: Herds.Herd, one: Herds.Member): Vector3
		local land = herd.Land
		return land.Middle + land.Right * one.PX + land.Up * one.PY + land.Back * one.PZ
	end

	function life.Group(_: Life, eye: Vector3, wanted: string?): { Vector3 }
		local herd = nearest(eye, wanted)
		local places = {}
		if herd ~= nil then
			for index, one in herd.Members do
				places[index] = placeOf(herd, one)
			end
		end
		return places
	end

	function life.Nearest(_: Life, eye: Vector3, wanted: string?): (Vector3?, Vector3, Vector3, Species?)
		local herd, one = nearest(eye, wanted)
		if herd == nil or one == nil then
			return nil, Vector3.zero, Vector3.zero, nil
		end
		local sum, land = Vector3.zero, herd.Land
		for _, other in herd.Members do
			sum += placeOf(herd, other)
		end
		return placeOf(herd, one), land.Right * -math.sin(one.Heading) - land.Back * math.cos(one.Heading), sum / #herd.Members, herd.Species
	end

	function life.Destroy(_: Life)
		hideAll()
		for _, drawn in drawns do
			drawn.Group:Destroy()
		end
	end

	(life :: any).Herds = herds
	return life :: any
end

return PlanetLife
