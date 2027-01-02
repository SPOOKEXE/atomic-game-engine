--!strict
-- What a person sees, hears and does on the islands of SurvivalIsles.luau: the walk ashore, places to look from, the
-- panel, and the hands that search, pick, chop and make fire. The server decides what comes of it.
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")
local VegetationService = game:GetService("VegetationService")

local DemoBoard = require((script :: any).DemoBoard)
local GroundCover = require((script :: any).GroundCover)
local IsleBoats = require((script :: any).IsleBoats)
local IsleHands = require((script :: any).IsleHands)
local IsleHud = require((script :: any).IsleHud)
local IsleKit = require((script :: any).IsleKit)
local IsleLamps = require((script :: any).IsleLamps)
local WildScout = require((script :: any).WildScout)
local WildSky = require((script :: any).WildSky)
local WildSound = require((script :: any).WildSound)
local WildWalk = require((script :: any).WildWalk)

local state = ReplicatedStorage:WaitForChild("Isle", 60)
local control = ReplicatedStorage:WaitForChild("IsleControl", 60) :: RemoteEvent
local news = ReplicatedStorage:WaitForChild("IsleNews", 60) :: RemoteEvent
local wood = workspace:WaitForChild("Wildwood", 60) :: VegetationLayer
local houses = workspace:WaitForChild("Houses", 60)
assert(state ~= nil and houses ~= nil, "the island did not arrive")

local function number(name: string): number
	local value = state:GetAttribute(name)
	return if type(value) == "number" then value else 0
end

-- --- places to look from -----------------------------------------------------

type View = { Name: string, Eye: Vector3, Aim: Vector3 }
type Site = { Name: string, Kind: string, X: number, Z: number, First: Vector3, Last: Vector3 }

local PLACES = { "On foot", "The isle", "Harbour", "Street", "Hamlet", "Lighthouse", "Lookout", "Meadow", "Beech hall", "Forest floor", "Creek", "Shore" }

local function sitesOf(text: string): { Site }
	local sites = {}
	for _, line in string.split(text, ";") do
		local field = string.split(line, "|")
		if #field == 8 then
			local n = table.create(8, 0)
			for index = 3, 8 do
				n[index] = tonumber(field[index]) or 0
			end
			table.insert(sites, { Name = field[1], Kind = field[2], X = n[3], Z = n[4], First = Vector3.new(n[5], 0, n[6]), Last = Vector3.new(n[7], 0, n[8]) })
		end
	end
	return sites
end

local function lookOver(): { [string]: View }
	local radius = number("Radius")
	local land = WildScout.Survey({ Radius = radius * 1.25, Step = math.max(radius / 30, 30), Layer = wood })
	local views = WildScout.Nature(land) :: { [string]: View }
	local function high(x: number, z: number): number
		return math.max(land.Height(x, z), 0)
	end
	local function add(name: string, eye: Vector3, aim: Vector3)
		views[name] = { Name = name, Eye = eye, Aim = aim }
	end
	add("The isle", Vector3.new(radius * 0.5, 420, radius * 1.75), Vector3.new(0, 0, radius * 0.15))
	for _, site in sitesOf(state:GetAttribute("Sites") :: string) do
		local middle = Vector3.new(site.X, 0, site.Z)
		local floor = high(site.X, site.Z)
		local along = site.Last - site.First
		if site.Kind == "harbour" then
			-- From over the water, with the land behind the roofs. A pier lies across the picture, and boats before it.
			local foot, head = state:GetAttribute("PierFoot") :: Vector3?, state:GetAttribute("PierHead") :: Vector3?
			if foot ~= nil and head ~= nil then
				local out = (head - foot).Unit
				local across = Vector3.new(-out.Z, 0, out.X)
				-- On the side from which both it and the town are in the picture, over water that is deep enough.
				local best, least = head + out * 50, math.huge
				for turn = -80, 80, 10 do
					for _, far in { 34, 46 } do
						local eye = head + (out * math.cos(math.rad(turn)) + across * math.sin(math.rad(turn))) * far
						local town, pier = (middle - eye) * Vector3.new(1, 0, 1), foot:Lerp(head, 0.6) - eye
						local apart = math.deg(town:Angle(pier * Vector3.new(1, 0, 1)))
						local bad = math.abs(apart - 22) / 10 + math.abs(math.abs(turn) - 45) / 40 + (if land.Height(eye.X, eye.Z) > -1 then 20 else 0)
						for share = 0.15, 0.9, 0.05 do
							local at = eye:Lerp(middle, share)
							bad += 0.5 * math.max(land.Height(at.X, at.Z) - 9 + (9 - floor - 4) * share, 0)
						end
						if bad < least then
							best, least = eye, bad
						end
					end
				end
				local aim = (foot:Lerp(head, 0.7) - best).Unit:Lerp(((middle - best) * Vector3.new(1, 0, 1)).Unit, 0.45).Unit
				add("Harbour", best + Vector3.new(0, 7.5, 0), best + aim * 100 + Vector3.new(0, 4, 0))
			end
			local seaward, metres = WildScout.ToSea(land, site.X, site.Z, 320)
			if views.Harbour == nil then
				local way = seaward or Vector3.zAxis
				local side = Vector3.new(-way.Z, 0, way.X)
				add("Harbour", middle + way * (metres + 75) + side * 60 + Vector3.new(0, 15, 0), middle + Vector3.new(0, floor + 4, 0))
			end
		end
		if (site.Kind == "harbour" or (site.Kind == "hamlet" and views.Street == nil)) and along.Magnitude > 20 then
			local from, to = site.First, site.Last
			add("Street", from + Vector3.new(0, 1.7, 0), to + Vector3.new(0, high(to.X, to.Z) + 2.4, 0))
		elseif site.Kind == "hamlet" and views.Hamlet == nil then
			local way = if along.Magnitude > 1 then along.Unit else Vector3.xAxis
			local eye = middle - way * 95 + Vector3.new(-way.Z, 0, way.X) * 55
			add("Hamlet", eye + Vector3.new(0, 16, 0), middle + Vector3.new(0, floor + 2, 0))
		elseif site.Kind == "Lighthouse" then
			-- From a boat, as those saw it for whom it was built.
			local way, metres = WildScout.ToSea(land, site.X, site.Z, 320)
			local out = way or Vector3.zAxis
			-- A boat goes round until neither rocks nor trees stand before the tower.
			local best, least = nil :: Vector3?, math.huge
			for turn = -75, 75, 15 do
				local way_ = CFrame.Angles(0, math.rad(turn), 0) * out
				local eye = middle + way_ * (metres + 45 + 2 * floor) + Vector3.new(0, 4, 0)
				local hidden = if land.Height(eye.X, eye.Z) > -1 then 60 else math.abs(turn) / 30
				for share = 0.06, 0.94, 0.04 do
					local at = eye:Lerp(middle + Vector3.new(0, floor + 9, 0), share)
					local place = land.At(at.X, at.Z)
					local crowns = if place ~= nil and place.Height > 2 and place.Wood > 0.5 then 13 else 0
					hidden += math.max(land.Height(at.X, at.Z) + crowns - at.Y, 0)
				end
				if hidden < least then
					best, least = eye, hidden
				end
			end
			add("Lighthouse", best :: Vector3, middle + Vector3.new(0, floor + 6, 0))
		elseif site.Kind == "Lookout" then
			local place = land.At(site.X, site.Z)
			if place ~= nil then
				-- From the shoulder of the hill with the land behind the tower, and from no ground much lower.
				local way = WildScout.Outlook(land, place, 10, radius)
				local best, least = middle - way * 24, math.huge
				for turn = -60, 60, 10 do
					for out = 18, 30, 4 do
						local eye = middle - CFrame.Angles(0, math.rad(turn), 0) * way * out
						local bad = math.abs(turn - 25) / 20 + math.abs(out - 24) / 8 + 1.2 * math.max(floor - 2 - high(eye.X, eye.Z), 0)
						for share = 0.15, 0.75, 0.15 do
							local at = eye:Lerp(middle, share)
							bad += 3 * math.max(high(at.X, at.Z) - math.max(high(eye.X, eye.Z), floor) - 0.5, 0)
						end
						if bad < least then
							best, least = eye, bad
						end
					end
				end
				add("Lookout", best + Vector3.new(0, 3.5, 0), middle + way * 12 + Vector3.new(0, floor + 4.5, 0))
			end
		end
	end
	return views
end

-- --- the walk ----------------------------------------------------------------

local player = Players.LocalPlayer :: Player
local playerGui = player:WaitForChild("PlayerGui", 10) :: Instance
local hud = IsleHud.New(playerGui, player)
local hands = IsleHands.New(IsleKit, player)
local views: { [string]: View } = {}
local still = Instance.new("Camera")
still.Name = "Isle camera"
still.FieldOfView = 66
still.NearPlaneZ = 0.1
still.FarPlaneZ = script:GetAttribute("FarPlaneZ") :: number
still.Parent = workspace
local published = Instance.new("ObjectValue")
published.Name = "PublishedCamera"
published.Parent = script

local walk: any = nil
-- What a view is of, in metres from the world's zero.
local seen: View? = nil

local function onFoot(at: Vector3, facing: number)
	seen = nil
	if walk == nil then
		walk = WildWalk.Start({ At = at, Facing = facing, Boxes = IsleBoats.Hulls })
	else
		walk.Put(at, facing)
	end
	published.Value = walk.Camera
	hud.Show(true)
end

local function look(view: View)
	if walk ~= nil then
		walk.Stop()
		walk.Camera:Destroy()
		walk = nil
	end
	seen = view
	local zero = WildScout.Zero()
	local ground = workspace.Terrain:FindGround(zero + Vector3.new(view.Eye.X, 3000, view.Eye.Z), Vector3.new(0, -6000, 0))
	local height = if ground ~= nil then math.max(ground.Y, zero.Y) else zero.Y
	still.CameraType = Enum.CameraType.Scriptable
	still.CFrame = CFrame.lookAt(Vector3.new(zero.X + view.Eye.X, height + view.Eye.Y, zero.Z + view.Eye.Z), zero + view.Aim)
	workspace.CurrentCamera = still
	published.Value = still
	hud.Show(false)
end

local function ashore()
	local spawn = state:GetAttribute("Spawn") :: Vector3
	onFoot(WildScout.Zero() + spawn, number("Facing"))
end

-- To a named place, or on foot from wherever the eye is.
local function go(name: string)
	if name == "On foot" then
		if seen ~= nil and next(views) ~= nil then
			local eye = still.CFrame
			onFoot(eye.Position, math.deg(math.atan2(eye.LookVector.X, -eye.LookVector.Z)))
		else
			ashore()
		end
	elseif views[name] ~= nil then
		look(views[name])
	end
	print(`isle camera: {name}`)
end

local function arrive()
	views = lookOver()
	-- A picture looks at the same place of the new island, and somebody on foot comes ashore again.
	local place = if seen ~= nil then seen.Name else script:GetAttribute("Place")
	if type(place) == "string" then
		-- A command line has no room for spaces.
		place = string.gsub(place, "_", " ")
	end
	if type(place) == "string" and views[place] ~= nil then
		go(place)
	else
		ashore()
	end
end
state:GetAttributeChangedSignal("Made"):Connect(arrive)
if state:GetAttribute("Made") ~= nil then
	arrive()
end

control.OnClientEvent:Connect(function(what: any, value: any)
	if what == "Place" then
		go(value)
	end
end)

-- --- hands -------------------------------------------------------------------

local WORDS: { [string]: string } = {
	crate = "crate", chest = "chest", barrel = "barrel", drum = "drum", sacks = "sacks", woodpile = "woodpile", axe = "chopping block", table = "table",
	workbench = "workbench", bed = "bed", shelf = "shelf", cupboard = "cupboard", stove = "stove", altar = "altar", radio = "radio", boat = "boat", pots = "lobster pots",
}
type Offer = { Wish: string, At: Vector3, Text: string }
local offer: Offer? = nil

-- What the hand would do: the marked thing nearest to the middle of the picture, else berries, else water.
local function reach(): Offer?
	local eye = (walk.Camera :: Camera).CFrame
	local feet = walk.Feet() :: Vector3
	local best, most = nil :: Offer?, 0.8
	for _, house in houses:GetChildren() do
		local anchor = house:FindFirstChild("Anchor") :: BasePart?
		if anchor == nil or (anchor.Position - feet).Magnitude > 40 then
			continue
		end
		for _, child in anchor:GetChildren() do
			local kind = child:GetAttribute("Loot")
			if type(kind) == "string" and child:GetAttribute("Searched") ~= true then
				local away = (child :: Attachment).WorldPosition - eye.Position
				local score = if away.Magnitude < 2.6 then away.Unit:Dot(eye.LookVector) else 0
				if score > most then
					best, most = { Wish = "Search", At = (child :: Attachment).WorldPosition, Text = `E   search the {WORDS[kind] or kind}` }, score
				end
			end
		end
	end
	if best ~= nil then
		return best
	end
	local front = feet + eye.LookVector * Vector3.new(1, 0, 1) * 0.8
	for _, plant in VegetationService:GetPlantsNear(front, 1.5, wood, { Ground = false, Standing = true }) do
		if plant.Species == "Wayfaring Bush" then
			return { Wish = "Pick", At = plant.Position, Text = "E   pick berries" }
		end
	end
	local water = workspace:GetWaterAt(front + Vector3.new(0, 0.5, 0))
	if water ~= nil and water.Height > front.Y + 0.05 and water.Height - WildScout.Zero().Y > 0.5 then
		return { Wish = "Fill", At = front, Text = "E   drink" }
	end
	return nil
end

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed or walk == nil then
		return
	end
	local key = input.KeyCode
	if (key == Enum.KeyCode.E or key == Enum.KeyCode.ButtonX) and offer ~= nil then
		control:FireServer(offer.Wish, offer.At)
	elseif key == Enum.KeyCode.One then
		control:FireServer("Eat")
	elseif key == Enum.KeyCode.Two then
		control:FireServer("Drink")
	elseif key == Enum.KeyCode.B then
		local eye = (walk.Camera :: Camera).CFrame
		control:FireServer("Fire", walk.Feet() + eye.LookVector * Vector3.new(1, 0, 1) * 1.4)
	elseif key == Enum.KeyCode.L or key == Enum.KeyCode.ButtonY then
		hands.Light()
	elseif (input.UserInputType == Enum.UserInputType.MouseButton1 and walk.Looking() or key == Enum.KeyCode.ButtonR2) and hands.Swing() then
		-- The edge arrives when the axe is down.
		task.wait(0.32)
		if walk ~= nil then
			local eye = (walk.Camera :: Camera).CFrame
			control:FireServer("Swing", { eye.Position, eye.LookVector })
		end
	end
end)

-- --- news from the server ----------------------------------------------------

local function burn(at: Vector3, seconds: number)
	local spot = Instance.new("Part")
	spot.Name = "Flames"
	spot.Size = Vector3.one * 0.2
	spot.Transparency = 1
	spot.Anchored, spot.CanCollide, spot.CanQuery, spot.CanTouch, spot.CastShadow = true, false, false, false, false
	spot.Position = at + Vector3.new(0, 0.25, 0)
	local light = Instance.new("PointLight")
	light.Color = Color3.fromRGB(255, 150, 70)
	light.Brightness = 4
	light.Range = 14
	light.Parent = spot
	local fire = Instance.new("ParticleEmitter")
	fire.Texture = "" -- a soft round spot
	fire.Rate = 46
	fire.Lifetime = NumberRange.new(0.35, 0.8)
	fire.Speed = NumberRange.new(0.7, 1.5)
	fire.SpreadAngle = Vector2.new(14, 14)
	fire.LightEmission = 1
	fire.Color = ColorSequence.new(Color3.fromRGB(255, 190, 90), Color3.fromRGB(255, 70, 20))
	fire.Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.26), NumberSequenceKeypoint.new(1, 0.03) })
	fire.Transparency = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.35), NumberSequenceKeypoint.new(1, 1) })
	fire.Parent = spot
	spot.Parent = workspace
	local hush = WildSound.Play("campfire", spot.Position, { Looped = true })
	local clock = 0
	local flicker = RunService.RenderStepped:Connect(function(passed: number)
		clock += passed
		light.Brightness = 4 + 1.1 * math.noise(clock * 5, 3.3) + 0.7 * math.noise(clock * 13, 8.1)
	end)
	task.delay(seconds, function()
		flicker:Disconnect()
		hush()
		spot:Destroy()
	end)
end

news.OnClientEvent:Connect(function(what: any, a: any, b: any, c: any)
	if what == "Say" then
		hud.Say(a)
		if type(b) == "string" then
			WildSound.Play(b, c)
		end
	elseif what == "Chop" then
		WildSound.Play("axe", a)
	elseif what == "Fell" then
		WildSound.Play("tree-creak", a)
		-- When its crown meets the ground: a taller one takes longer.
		task.delay(1.3 + 0.55 * math.sqrt(b), function()
			WildSound.Play("tree-crash", a)
		end)
	elseif what == "Fire" then
		burn(a, b)
	elseif what == "Wake" then
		ashore()
		hud.Say("You wake on the beach with nothing")
	end
end)

-- --- each frame --------------------------------------------------------------

WildSky.Adapt(wood, 1.7)
GroundCover.Follow(wood)
IsleLamps.Start(houses)
IsleBoats.Start(houses)
WildSound.Start({
	Layer = wood,
	Wind = function(): number
		return 1 + 13 * number("Wind")
	end,
	Hour = function(): number
		return number("Hour")
	end,
	Feet = function(): (Vector3?, boolean)
		if walk == nil then
			return nil, false
		end
		return walk.Feet()
	end,
} :: any)

RunService.RenderStepped:Connect(function(passed: number)
	hands.Follow(if walk ~= nil then walk.Camera else nil, passed, if walk ~= nil then walk.Speed() else 0)
end)

-- The first dusk on foot says how to make light.
local dark = false
local sinceLook, sinceTold = 0, 1
RunService.Heartbeat:Connect(function(passed: number)
	sinceLook += passed
	sinceTold += passed
	if sinceTold > 0.5 then
		sinceTold = 0
		control:FireServer("Here", if walk ~= nil then walk.Feet() else still.CFrame.Position)
		local night = number("Hour") > 18.4 or number("Hour") < 5.4
		if night and not dark and walk ~= nil then
			hud.Say("L lights the lantern")
		end
		dark = night and (dark or walk ~= nil)
	end
	if sinceLook > 0.15 then
		sinceLook = 0
		offer = if walk ~= nil then reach() else nil
		hud.Offer(if offer ~= nil then offer.Text else "")
	end
end)

-- --- panel -------------------------------------------------------------------

local function share(value: number): string
	return string.format("%.0f %%", value * 100)
end
local function metres(value: number): string
	return string.format("%.0f m", value)
end
local function whole(value: number): string
	return string.format("%.0f", value)
end
local function clockOf(value: number): string
	return string.format("%02d:%02d", math.floor(value), math.floor(value % 1 * 60))
end
if script:GetAttribute("Panel") ~= false then
	DemoBoard.Show({
		Title = "Survival isles",
		Screen = "IslePanel",
		Reset = "Another island",
		Figures = {
			{ Label = "Time", Read = function(): string
				return clockOf(number("Hour"))
			end },
			{ Label = "Seed", Read = function(): string
				return whole(number("Seed"))
			end },
			{ Label = "Houses built", Read = function(): string
				return if state:GetAttribute("Making") == true then "making land" else `{number("Built")} of {number("Houses")}`
			end },
		},
		Sections = {
			{ Name = "Go to", Open = true, Rows = { { Kind = "grid", Key = "Place", Columns = 3, Choices = PLACES } } },
			{ Name = "Kind of island", Open = true, Rows = {
				{ Kind = "grid", Key = "Kind", Choices = { "Green isle", "High isle", "Skerries", "Sheep moor", "Deep wood", "Fishing towns" } },
			} },
			{ Name = "Land", Open = false, Rows = {
				{ Kind = "slider", Key = "Radius", Label = "Size", Low = 400, High = 2500, Write = metres },
				{ Kind = "slider", Key = "Height", Label = "Highest top", Low = 30, High = 600, Write = metres },
				{ Kind = "slider", Key = "Mountains", Label = "Mountains", Low = 0, High = 1, Write = share },
				{ Kind = "slider", Key = "Ruggedness", Label = "Broken ground", Low = 0, High = 1, Write = share },
				{ Kind = "slider", Key = "Coast", Label = "Bays and capes", Low = 0, High = 1, Write = share },
				{ Kind = "slider", Key = "Cliffs", Label = "Cliffs", Low = 0, High = 1, Write = share },
				{ Kind = "slider", Key = "Lowland", Label = "Low land", Low = 0, High = 1, Write = share },
				{ Kind = "slider", Key = "Woods", Label = "Woods", Low = 0, High = 1, Write = share },
			} },
			{ Name = "People", Open = false, Rows = {
				{ Kind = "slider", Key = "Towns", Label = "Settlements", Low = 0, High = 8, Write = whole },
				{ Kind = "slider", Key = "TownSize", Label = "Size of them", Low = 0, High = 1, Write = share },
			} },
			{ Name = "Air", Open = true, Rows = {
				{ Kind = "slider", Key = "Hour", Label = "Time of day", Low = 0, High = 23.9, Write = clockOf },
				{ Kind = "slider", Key = "Pace", Label = "Hours that pass in a minute", Low = 0, High = 12, Write = whole },
				{ Kind = "slider", Key = "Clouds", Label = "Clouds", Low = 0, High = 1, Write = share },
				{ Kind = "slider", Key = "Mist", Label = "Mist", Low = 0, High = 1, Write = share },
				{ Kind = "slider", Key = "Wind", Label = "Wind", Hint = "Leaves, waves and sound", Low = 0, High = 1, Write = share },
				{ Kind = "slider", Key = "Season", Label = "Spring to autumn", Low = 0, High = 0.6, Write = function(value: number): string
					return if value < 0.13 then "spring" elseif value < 0.38 then "summer" else "autumn"
				end },
			} },
		},
	}, state, control, playerGui)
end
-- Nobody chats here, and the bar of it would lie over every picture.
local chat = playerGui:WaitForChild("Chat", 5)
if chat ~= nil then
	(chat :: ScreenGui).Enabled = false
end
