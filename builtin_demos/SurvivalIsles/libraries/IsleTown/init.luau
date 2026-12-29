--!strict
-- Puts a plan of `IslePlan` onto the ground: level places, roads, bridges, and the houses of `IsleKit`.
--
--   local town = IsleTown.New(workspace.Terrain, IsleKit)
--   town.Raise(plan, land, roadLayer)     -- again for another plan: what stood is taken down first
--   town.Near(position)                   -- where somebody is: the houses near them are built first
--
-- Pads and roads are numbers of the ground and are there at once. A house is some hundred parts, so houses are built a
-- few parts a frame, the nearest first, and those far from everybody are taken down. `IsleStrew` lays rocks, driftwood and
-- beach stones about them.

local IsleStrew = require((script.Parent :: any).IsleStrew)
local WildScout = require((script.Parent :: any).WildScout)

local IsleTown = {}

-- Metres within which a house is built, and beyond which it is taken down.
local BUILD, FORGET = 1000, 1400
-- What is there to be seen from afar stays, so many times as far.
local FAR = { Lighthouse = 4, Lookout = 1.6 } :: { [string]: number }
-- Of a house over its pad, for footings that are not quite level with the grass.
local LIFT = 0.02

export type Town = {
	Raise: (plan: any, land: any, roadLayer: number) -> (),
	Near: (position: Vector3) -> (),
	Clear: () -> (),
	-- Houses that stand, and houses of the plan.
	Count: () -> (number, number),
	Houses: Folder,
	-- What lies about.
	Strew: any,
}

type Lot = { Name: string, X: number, Z: number, Turn: number, Seed: number, Shore: boolean, Far: number, Options: { [string]: any }, Height: number?, Model: Model? }

function IsleTown.New(ground: Terrain, kit: any): Town
	local houses = Instance.new("Folder")
	houses.Name = "Houses"
	houses.Parent = workspace
	local works: { Instance } = {}
	local strew = IsleStrew.New(ground)
	local lots: { Lot } = {}
	local viewer = Vector3.zero
	-- Which plan is the one of now: a house that is still being built for an older one is dropped.
	local turn = 0
	local standing = 0

	local function work(class: string, values: { [string]: any })
		local made = Instance.new(class :: any) :: any
		for name, value in values do
			made[name] = value
		end
		made.Parent = ground
		table.insert(works, made)
		return made
	end

	local function clear()
		turn += 1
		standing = 0
		table.clear(lots)
		houses:ClearAllChildren()
		strew.Clear()
		for _, made in works do
			made:Destroy()
		end
		table.clear(works)
	end

	local function build(lot: Lot, land: any, mine: number)
		-- What lies at the water stands over the sea and not on its bed.
		local height: number = lot.Height or land.Height(lot.X, lot.Z)
		if lot.Shore then
			height = math.max(height, 0.9)
		end
		-- The world's zero may move while this goes on, and it takes only what is in the world with it.
		local zero: Vector3 = WildScout.Zero()
		local at: Vector3 = zero + Vector3.new(lot.X, height + LIFT, lot.Z)
		local frame = CFrame.new(at) * CFrame.Angles(0, math.rad(lot.Turn), 0)
		local options = table.clone(lot.Options)
		options.Yield = function()
			task.wait()
		end
		options.Ground = function(spot: Vector3): number
			local place = spot - zero
			return land.Height(place.X, place.Z) + zero.Y
		end
		local model = kit.Build(lot.Name, frame, lot.Seed, nil, options)
		if turn ~= mine then
			model:Destroy()
			return
		end
		if WildScout.Zero() ~= zero then
			model:PivotTo(model:GetPivot() + (WildScout.Zero() - zero))
		end
		model.Parent = houses
		lot.Model = model
		standing += 1
	end

	local function raise(plan: any, land: any, roadLayer: number)
		clear()
		local mine = turn
		for _, building in plan.Buildings do
			local shore = kit.Buildings[building.Name].Shore == true
			if not shore then
				-- The house alone: its yard lies as the land does, and grass grows up to the walls.
				local body: Rect = kit.Buildings[building.Name].Body
				local middle, angle = (body.Min + body.Max) / 2, math.rad(building.Turn)
				work("TerrainPad", {
					Position = Vector3.new(building.X + middle.X * math.cos(angle) + middle.Y * math.sin(angle), 0, building.Z - middle.X * math.sin(angle) + middle.Y * math.cos(angle)),
					Size = Vector2.new(body.Width, body.Height),
					Turn = building.Turn,
					Rounding = 1,
					Blend = 9,
					Wear = 1,
				})
			end
			table.insert(lots, { Name = building.Name, X = building.X, Z = building.Z, Turn = building.Turn, Seed = building.Seed, Shore = shore, Far = FAR[building.Name] or 1, Options = { Lit = building.Lit == true, Adrift = true, Length = building.Length, Depth = building.Depth } })
		end
		-- What lies before somebody who comes ashore. It looks the way they do.
		table.insert(lots, { Name = "Landing", X = plan.Spawn.X, Z = plan.Spawn.Y, Turn = -plan.Facing, Seed = plan.Seed + 17, Shore = false, Far = 1, Options = {} })
		local roads = {}
		for _, road in plan.Roads do
			local points = {}
			for _, point in road.Points do
				table.insert(points, string.format("%.1f,%.1f", point.X, point.Y))
			end
			table.insert(roads, work("TerrainRoad", {
				Points = table.concat(points, ";"),
				Width = road.Width,
				Blend = if road.Width > 2 then 3 else 1.5,
				Grade = if road.Width > 2 then 0.14 else 0.4,
				Wear = road.Wear,
				Layer = roadLayer,
			}))
		end
		task.spawn(function()
			-- The ground takes its new shape in the next step.
			task.wait(0.1)
			if turn ~= mine then
				return
			end
			for _, road in roads do
				for _, gap in road:GetBridges() do
					local from, to = gap.From - WildScout.Zero(), gap.To - WildScout.Zero()
					local along = (to - from) * Vector3.new(1, 0, 1)
					local middle = (from + to) / 2
					table.insert(lots, {
						Name = "Bridge",
						X = middle.X,
						Z = middle.Z,
						Turn = math.deg(math.atan2(along.X, along.Z)),
						Seed = math.round(math.abs(middle.X * 7 + middle.Z * 13)) + 1,
						Shore = false,
						Far = 1,
						Height = middle.Y,
						Options = { Length = along.Magnitude + 1.5, Depth = math.max(middle.Y - gap.Water + 0.8, 1) },
					})
				end
			end
			task.spawn(strew.Lay, plan, land)
			while turn == mine do
				local nearest, soonest = nil :: Lot?, BUILD
				for _, lot in lots do
					local far = ((viewer - Vector3.new(lot.X, 0, lot.Z)) * Vector3.new(1, 0, 1)).Magnitude
					if lot.Model == nil and far / lot.Far < soonest then
						nearest, soonest = lot, far / lot.Far
					elseif lot.Model ~= nil and far > FORGET * lot.Far then
						(lot.Model :: Model):Destroy()
						lot.Model = nil
						standing -= 1
					end
				end
				if nearest ~= nil then
					build(nearest, land, mine)
					task.wait()
				else
					task.wait(0.5)
				end
			end
		end)
	end

	return {
		Raise = raise,
		Near = function(position: Vector3)
			viewer = position - WildScout.Zero()
		end,
		Clear = clear,
		Count = function(): (number, number)
			return standing, #lots
		end,
		Houses = houses,
		Strew = strew,
	}
end

return IsleTown
