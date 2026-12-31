--!strict
-- Holds `IsleKit`, the houses of `SurvivalIsles`, to what the demo builds on: the same seed gives the same building, a
-- building keeps to its lot and its scale, stands on sloping land, has things to find and stays cheap enough to draw.
--
-- A failure raises, so `LoadScene` returns false with it. `mono.engine/examples/tests/Scene.cpp` loads this scene.
local IsleKit = require((script :: any).IsleKit)

-- Draws a building may take before twelve of them pass 2000 between them, near and far together.
local MOST_PARTS = 750
local BIG = 2.75

local failures: { string } = {}
local checks = 0

local function check(what: string, holds: boolean)
	checks += 1
	if not holds then
		table.insert(failures, what)
	end
end

local function near(a: Vector3, b: Vector3, most: number): boolean
	return (a - b).Magnitude <= most
end

type Box = { Name: string, At: Vector3, Look: Vector3, Size: Vector3, Color: Color3, Solid: boolean }

-- What a model is made of, in the building's own frame and in the order it was made.
local function read(model: Model, frame: CFrame): { Box }
	local list: { Box } = {}
	for _, each in model:GetDescendants() do
		if each:IsA("BasePart") then
			local part = each :: BasePart
			local at = frame:ToObjectSpace(part.CFrame)
			table.insert(list, { Name = part.Name, At = at.Position, Look = at.LookVector, Size = part.Size, Color = part.Color, Solid = part.CanCollide })
		end
	end
	return list
end

-- Whether two buildings are one, the second `scale` times as big.
local function same(a: { Box }, b: { Box }, scale: number): boolean
	if #a ~= #b then
		return false
	end
	for index, one in a do
		local other = b[index]
		if one.Name ~= other.Name or one.Color ~= other.Color or not near(one.Look, other.Look, 0.002) then
			return false
		end
		-- The anchor is a point and has no size of its own.
		if not near(one.At * scale, other.At, 0.02 * scale) or (one.Name ~= "Anchor" and not near(one.Size * scale, other.Size, 0.02 * scale)) then
			return false
		end
	end
	return true
end

local function marks(model: Model, name: string): { Attachment }
	local list = {}
	for _, each in model:GetDescendants() do
		if each:IsA("Attachment") and each.Name == name then
			table.insert(list, each :: Attachment)
		end
	end
	return list
end

local total, kinds = 0, 0
for name, building in IsleKit.Buildings do
	kinds += 1
	local frame = CFrame.new(40, 6, -25) * CFrame.Angles(0, 0.7, 0)
	local rests = 0
	local first = IsleKit.Build(name, frame, 5, workspace, {
		Yield = function()
			rests += 1
		end,
	})
	local boxes = read(first, frame)
	local again = IsleKit.Build(name, frame, 5, workspace)
	check(`{name}: the same seed gives the same building`, same(boxes, read(again, frame), 1))
	again:Destroy()

	local there = CFrame.new(-300, 2, 80)
	local big = IsleKit.Build(name, there, 5, workspace, { Scale = BIG })
	check(`{name}: Scale makes the same building bigger`, same(boxes, read(big, there), BIG))
	big:Destroy()

	local others = 0
	for seed = 6, 9 do
		local other = IsleKit.Build(name, frame, seed, workspace)
		others += if same(boxes, read(other, frame), 1) then 0 else 1
		other:Destroy()
	end
	check(`{name}: other seeds give other buildings`, others >= 3)

	local parts = first:GetAttribute("Parts") :: number
	total += parts
	check(`{name}: {parts} parts are not too many`, parts > 0 and parts <= MOST_PARTS)
	check(`{name}: long work rests`, rests >= math.floor(parts / 48))
	check(`{name}: it has a way in`, #marks(first, "Way") > 0 or building.Kind == "camp" or building.Kind == "sea" or name == "WaterTower")

	-- A thing is stepped on or stops the whole body. One of a height between lets a walker lean over it and lose the floor.
	local between = 0
	for _, box in boxes do
		between += if box.Solid and box.Name == "Thing" and box.Size.Y > 0.55 and box.Size.Y < 1 then 1 else 0
	end
	check(`{name}: {between} things are neither a step nor a stop`, between == 0)

	-- Nothing solid stands outside the lot, or a neighbour or a road would meet it. Piers and bridges have their own length.
	if name ~= "Pier" and name ~= "Bridge" and not building.Shore then
		local out = 0
		for _, box in boxes do
			if box.Solid and (math.abs(box.At.X) > building.Footprint.X / 2 + 0.6 or math.abs(box.At.Z) > building.Footprint.Y / 2 + 0.6) then
				out += 1
			end
		end
		check(`{name}: {out} solid things stand outside its lot`, out == 0)
		check(`{name}: its door is on its lot`, math.abs(building.Door.X) <= building.Footprint.X / 2 and math.abs(building.Door.Z) <= building.Footprint.Y / 2 + 0.01)
	end

	-- On a slope of one in six the door may not move from its place, and what holds the house reaches the land.
	local function land(at: Vector3): number
		return 6 + (at.X - 40) / 6
	end
	local slope = IsleKit.Build(name, frame, 5, workspace, { Ground = land })
	local lowest = math.huge
	for _, each in slope:GetDescendants() do
		if each:IsA("BasePart") and each.Name ~= "Anchor" then
			lowest = math.min(lowest, each.Position.Y - each.Size.Y / 2 - land(each.Position))
		end
	end
	check(`{name}: on a slope it reaches the ground`, lowest < 0.05)
	slope:Destroy()

	if building.Kind == "house" or building.Kind == "farm" or building.Kind == "tower" or building.Kind == "church" then
		check(`{name}: there is something to find`, #marks(first, "Loot") > 0)
	end
	first:Destroy()
end
check(`{kinds} kinds of building are enough`, kinds >= 13)

for _, name in { "Pier", "Bridge" } do
	for _, long in { 6, 13, 24 } do
		local model = IsleKit.Build(name, CFrame.new(), 3, workspace, { Length = long, Depth = 3 })
		local low, high = math.huge, -math.huge
		for _, box in read(model, CFrame.new()) do
			if box.Solid and box.Name == "Deck" then
				low = math.min(low, box.At.Z - box.Size.Z / 2)
				high = math.max(high, box.At.Z + box.Size.Z / 2)
			end
		end
		-- A bridge lies on both banks.
		local more = high - low - long
		check(`{name} of {long} m is {high - low} m long`, if name == "Bridge" then more >= 1 and more <= 4 else math.abs(more) < 1.01)
		model:Destroy()
	end
end

-- What a foot stands on says so where it is not wood.
for name, stone in { Lighthouse = true, Lookout = false } :: { [string]: boolean } do
	local model = IsleKit.Build(name, CFrame.new(), 1, workspace)
	local ramps, stones = 0, 0
	for _, each in model:GetDescendants() do
		if each.Name == "Ramp" then
			ramps += 1
			stones += if each:GetAttribute("Step") == "Stone" then 1 else 0
		end
	end
	check(`{name}: {stones} of {ramps} slopes sound like stone`, ramps > 0 and stones == (if stone then ramps else 0))
	model:Destroy()
end

for name, stone in { Chapel = false, Farmhouse = false, Croft = true } :: { [string]: boolean } do
	local model = IsleKit.Build(name, CFrame.new(), 1, workspace)
	local floors = 0
	for _, each in model:GetDescendants() do
		if each:IsA("Part") and each.Name == "Collider" and each.Size.X > 3 and each.Size.Z > 3 and each:GetAttribute("Step") == "Stone" then
			floors += 1
		end
	end
	check(`{name}: {floors} floors sound like stone`, (floors > 0) == stone)
	model:Destroy()
end

-- A house somebody is in has a lamp in its rooms and one by the door. Others say so and are the same house without them.
local LAMPS = { room = true, door = true, post = true, table = true, fire = true, tower = true }
for name, wants in { Cabin = "room", Farmhouse = "door", Pier = "post", Camp = "fire", Lighthouse = "tower" } :: { [string]: string } do
	local lit = IsleKit.Build(name, CFrame.new(), 4, workspace, { Lit = true })
	local found = false
	for _, mark in marks(lit, "Lamp") do
		local kind = mark:GetAttribute("Lamp") :: string
		check(`{name}: a lamp of the kind {kind} is known`, LAMPS[kind] == true)
		found = found or kind == wants
	end
	check(`{name}: lit, it has a lamp of the kind {wants}`, found and lit:GetAttribute("Lit") == true)
	lit:Destroy()
	local dark = IsleKit.Build(name, CFrame.new(), 4, workspace, { Lit = false })
	check(`{name}: dark, it says so`, dark:GetAttribute("Lit") == false)
	check(`{name}: the kit makes no real lights`, dark:FindFirstChildWhichIsA("Light", true) == nil)
	dark:Destroy()
end

-- A long pier is a harbour: boats float where the sea is deep enough and lie on the sand elsewhere, and dry land has none afloat.
for _, deep in { 4, 0 } do
	local function bed(at: Vector3): number
		return if at.Z > 6 then 0.6 + 0.05 * (at.Z - 6) else 0.6 - deep * math.min((6 - at.Z) / 14, 1)
	end
	local model = IsleKit.Build("Pier", CFrame.new(0, 1, 0), 11, workspace, { Length = 34, Depth = 5, Ground = bed })
	local smacks, afloat, canvas, drawn, high = 0, 0, 0, 0, 0
	for _, box in read(model, CFrame.new()) do
		if box.Name == "shore/smack__Paint" then
			smacks += 1
			high += if bed(box.At) > -0.7 then 1 else 0
		elseif box.Name == "shore/boat_cover__Cloth" then
			canvas += 1
		elseif box.Name == "shore/rowboat__Paint" then
			afloat += if bed(box.At) < 0 then 1 else 0
			drawn += if bed(box.At) > 0.2 then 1 else 0
		end
	end
	check(`Pier over {deep} m: {smacks} large boats, {high} of them aground`, smacks == (if deep > 0 then 2 else 0) and high == 0)
	check(`Pier over {deep} m: {canvas} covers on {afloat} boats afloat`, canvas == afloat and (afloat > 0) == (deep > 0))
	check(`Pier over {deep} m: {drawn} boats lie on the beach`, drawn == 3)
	model:Destroy()
end
for name, building in IsleKit.Buildings do
	local half = building.Footprint / 2
	local body = building.Body
	check(`{name}: what has to be level is within its lot`, body.Min.X >= -half.X and body.Max.X <= half.X and body.Min.Y >= -half.Y and body.Max.Y <= half.Y and body.Width > 0)
end

-- What lies where one comes ashore leaves the middle open and nothing in the sea but rocks, whatever the scene is and on
-- whichever side the land is. Seeds bring other boats, and the scene lies on either side where there is sand for it.
local BOATS = { ["shore/rowboat"] = true, ["shore/hull"] = true, ["shore/smack"] = true, ["shore/wreck"] = true, ["strand/drift_log"] = true }
for _, slope in { 0.12, -0.12, 0 } do
	local function beach(at: Vector3): number
		return 1.2 + slope * at.X
	end
	local scenes: { [string]: boolean }, right, left = {}, 0, 0
	local blocked, wet, wrong = 0, 0, 0
	for seed = 1, 16 do
		local model = IsleKit.Build("Landing", CFrame.new(0, 1.2, 0), seed, workspace, { Ground = beach })
		local main, far, logs = "", 0, 0
		for _, box in read(model, CFrame.new()) do
			local asset = string.split(box.Name, "__")[1]
			logs += if asset == "strand/drift_log" then 1 else 0
			if BOATS[asset] and asset ~= "strand/drift_log" then
				main, far = asset, box.At.X
			end
			blocked += if box.Solid and math.abs(box.At.X) < 1.2 and box.At.Z > -6 then 1 else 0
			wet += if beach(box.At) < 0 and not box.Solid and not box.Name:find("^rock/") then 1 else 0
		end
		-- Without a boat it is the raft.
		scenes[if main == "" then "raft" else main] = true
		wrong += if main == "" and logs < 5 then 1 else 0
		if main ~= "" then
			wrong += if slope ~= 0 and far * slope < 0 then 1 else 0
			right += if far > 0 then 1 else 0
			left += if far < 0 then 1 else 0
		end
		model:Destroy()
	end
	local found = 0
	for _ in scenes do
		found += 1
	end
	check(`Landing on a slope of {slope}: {blocked} things stand in the way, {wet} lie in the sea`, blocked == 0 and wet == 0)
	check(`Landing on a slope of {slope}: {found} scenes in 16 seeds, {wrong} of them on the side of the sea or without a boat`, found >= (if slope == 0 then 4 else 3) and wrong == 0)
	check(`Landing on a slope of {slope}: {right} on the right, {left} on the left`, if slope == 0 then right >= 3 and left >= 3 else math.min(right, left) == 0)
end

-- Told `Adrift`, a pier marks what floats and makes none of it, and all else of it stays as it was. The hull of a boat that
-- carries people is told in its mark, for whoever moves the boat has to move it too.
do
	local function bed(at: Vector3): number
		return if at.Z > 6 then 0.6 else -4
	end
	local function count(adrift: boolean): (number, number, number, number, number)
		local model = IsleKit.Build("Pier", CFrame.new(0, 1, 0), 11, workspace, { Length = 34, Depth = 5, Ground = bed, Adrift = adrift })
		local parts, solid = 0, 0
		for _, box in read(model, CFrame.new()) do
			parts += if box.Solid then 0 else 1
			solid += if box.Solid then 1 else 0
		end
		local floats, lines = marks(model, "Float"), marks(model, "Line")
		local numbers: { [number]: boolean } = {}
		local hulls = 0
		for _, float in floats do
			hulls += if float:GetAttribute("Hull") then 1 else 0
			numbers[float:GetAttribute("Number") :: number] = true
			check(`Pier adrift: {float:GetAttribute("Assets")} floats at the sea`, math.abs(float.WorldPosition.Y) < 0.7)
		end
		for _, line in lines do
			local other = line:GetAttribute("Other")
			check("Pier adrift: a rope holds something that floats", numbers[line:GetAttribute("Float") :: number] and (other == nil or numbers[other :: number]))
		end
		check("Pier adrift: it says how many float", (model:FindFirstChild("Anchor") :: Part):GetAttribute("Floating") == (if adrift then #floats else nil))
		model:Destroy()
		return parts, solid, #floats, #lines, hulls
	end
	local parts, solid, floats, lines = count(false)
	local fewer, still, marked, held, hulls = count(true)
	check(`Pier adrift: {marked} marks and {held} ropes, {floats} and {lines} without`, marked == 6 and held == 6 and floats == 0 and lines == 0)
	check(`Pier adrift: {parts - fewer} parts less, {solid} and {still} that stop a body, {hulls} hulls`, fewer < parts - 6 and hulls > 0 and solid == still + hulls)
end

for _, name in IsleKit.Tools do
	local frame = CFrame.new(3, 8, 1) * CFrame.Angles(0.4, 1, 0)
	local tool = IsleKit.Tool(name, workspace)
	tool:PivotTo(frame)
	local low, high = Vector3.one * math.huge, Vector3.one * -math.huge
	local light = false
	for _, each in tool:GetDescendants() do
		if each:IsA("BasePart") then
			check(`{name} never collides`, not each.CanCollide and not each.CanQuery)
			local at = frame:ToObjectSpace(each.CFrame).Position
			low, high = low:Min(at - each.Size / 2) :: Vector3, high:Max(at + each.Size / 2) :: Vector3
		end
		light = light or each:IsA("PointLight")
	end
	check(`{name}: only the lantern shines`, light == (name == "Lantern"))
	if name == "Axe" or name == "Lantern" then
		check(`{name} hangs from the hand`, low.Y < -0.2 and high.Y > -0.01)
	else
		check(`{name} stands on its foot`, math.abs(low.Y) < 0.012 and high.Y > 0.02)
	end
	check(`{name} fits a hand or an arm`, (high - low).Magnitude < 1.2)
	tool:Destroy()
end

local rope = IsleKit.Tool("Rope")
check("a rope is a rope coil", rope:FindFirstChildWhichIsA("MeshPart", true) ~= nil)
rope:Destroy()
check("a name that is not there is an error", not pcall(IsleKit.Build, "Castle", CFrame.new(), 1) and not pcall(IsleKit.Tool, "Spoon"))

print(`isle kit tests: {checks} checks, {#failures} failed, {total} parts in {kinds} buildings`)
local marker = Instance.new("Part")
marker.Name = if #failures > 0 then "IsleKitTestsFailed" else "IsleKitTestsPassed"
marker.Anchored = true
marker.Size = Vector3.new(4, 4, 4)
marker.Color = if #failures > 0 then Color3.new(0.8, 0.2, 0.2) else Color3.new(0.2, 0.75, 0.35)
marker.Parent = workspace
-- Raised last, so the marker and the log survive a failing run.
assert(#failures == 0, `{#failures} failed: {table.concat(failures, "; ")}`)
