--!strict
-- The inside of the car: cabin, driver, steering wheel, display and wiper. `Cockpit.new(parent)`, then `Step` once a
-- tick.
--
-- One part is all that stands still in the car, and each bone has a stiff part, which goes on under its neighbours. No
-- part is skinned: the traced light would pose it on the processor in each frame. All wear the shader in `Shaders`;
-- none collides, casts a shadow or asks the engine's lamps for light.

local Builder = require(script.Parent.Builder)
local Driver = require(script.Parent.Driver)
local Hand = require(script.Parent.Hand)
local Interior = require(script.Parent.Interior)
local Letters = require(script.Parent.Letters)
local Light = require(script.Parent.Light)
local Moving = require(script.Parent.Moving)
local Shaders = require(script.Parent.Shaders)
local Slots = require(script.Parent.Slots)
local Worn = require(script.Parent.Worn)
local Types = require(script.Parent.Parent.RallyShared.Types)

local Cockpit = {}
Cockpit.__index = Cockpit

-- Radians the wheel is drawn turned at full lock. The rack is so quick that he never lets go of the rim, and with this and
-- `Bend` together his arm stays below the hub and off the display's gear.
Cockpit.Lock = math.rad(22)
-- How far the wheel is drawn turned in a long fast bend, on top of its share of the lock.
Cockpit.Bend = math.rad(20)
-- To the left the wheel is drawn turned less: further on, its right spoke would hide the speed on the display.
Cockpit.Leftward = 0.70

-- What moves with one bone alone.
type Piece = {
	Part: BasePart,
	Paint: Material,
	Slot: number,
	Told: CFrame, -- where its shader thinks it lies in the car
	Sky: number, -- and how bright it thinks the sky ahead is
}
type Fields = {
	Cabin: BasePart,
	Figures: BasePart,
	Pieces: { Piece },
	Worn: Worn.Worn,
	Parts: { Instance }, -- the cabin, the figures, then the pieces, then what comes from Blender
	Places: { CFrame },
	Screen: Material,
	Moved: { Material }, -- what mirrors the wood going by, told of it and of the light each tick
	Driver: Driver.Driver,
	Frames: { [number]: CFrame }, -- of this tick, by bone, in the car's frame
	Next: number, -- the last piece whose shader was told
	View: string, -- the view the parts are shown for
	Travel: number,
	Told: number, -- seconds until it is read again
	Brake: number,
	Turn: number,
	Wheel: number, -- the same before it trembles
	Day: number, -- how much light the sides give, about 1
	Sky: number, -- how much the gap in the wood ahead gives, 1 as a mean of the whole road
	Skies: { number }, -- the same all along the road, every `STRIDE` metres; empty without a wood
}
export type Cockpit = typeof(setmetatable({} :: Fields, Cockpit))

-- How many pieces a tick may tell their shaders where they lie.
local TELLS = 5
-- Seconds one speed stays on the display at least.
local HOLD = 0.2
-- The parts that lie still in the car: the cabin and the figures on its display.
local FIXED = 2

-- Metres between two places where the sky over the road is known, and how many of them ahead light the cabin.
local STRIDE, AHEAD = 10, 7
-- How much of the sky each kind of wood hides from the road.
local HIDES: { [string]: number } = { Wall = 1, Pines = 0.85, Birches = 0.7, Plantation = 0.3, Clearing = 0.1 }

-- How bright the sky ahead is from every place of the road, by the woods on both sides of it. A wall of firs leaves a
-- slit over the road, a clearing half the sky.
local function Skies(): { number }
	local folder = script.Parent.Parent:FindFirstChild("RallyTrees")
	local module, road = folder and folder:FindFirstChild("Stands"), script.Parent.Parent:FindFirstChild("RallyTrack")
	local path = road and road:FindFirstChild("Path")
	if module == nil or path == nil then
		return {}
	end
	local stands, Path = (require :: any)(module), (require :: any)(path)
	local count = math.floor(Path.Length / STRIDE)
	local over: { number } = table.create(count, 0)
	for index = 1, count do
		local along = (index - 1) * STRIDE
		for _, side in { -1, 1 } do
			over[index] += 0.5 * (1 - (HIDES[stands.At(along, side * (Path.HalfWidth + 9))] or 0.8))
		end
	end
	local skies: { number } = table.create(count, 0)
	local sum = 0
	for index = 1, count do
		local open, weight = 0, 0
		for step = 0, AHEAD do
			local share = 1 - 0.6 * step / AHEAD
			open += over[(index + step - 1) % count + 1] * share
			weight += share
		end
		-- No wall is even: single tops stand out of it, and a tree is missing here and there.
		local uneven = math.noise(index * STRIDE / 34, 6.5) * 0.36
		skies[index] = math.max(0.40 + 1.25 * open / weight + uneven, 0.25)
		sum += skies[index]
	end
	for index, sky in skies do
		-- A camera opens its iris a little under dark trees.
		skies[index] = math.min(sky * count / sum, 1.9) ^ 0.85
	end
	return skies
end

-- Whether a slot is of the hands that Hand.luau makes.
local function IsHand(slot: number): boolean
	return slot >= Slots.HandRight and slot < Slots.UpperRight
end

-- Metres a bone's skin sinks under its neighbour's: as far as the joint can lift it out again.
local function Tuck(bone: number): number
	if IsHand(bone) then
		local part = (bone - Slots.HandRight) % Hand.Count
		-- The wrist turns much further than a finger, and it is the gauntlet that goes under.
		return if part == Hand.Bones.Cuff then 0.017 elseif part == Hand.Bones.Palm then 0.007 else 0.0045
	end
	return 0.018
end

-- Whether a part shows in a view. Each part drawn is one more box in the way of the traced light. From behind the car
-- his hands are less than a pixel or two behind dark glass; from the bonnet all of it is behind the lens but the wiper,
-- which would sweep past a hand's breadth under it. In the seat view the glass draws its own wiper, with exact edges at the
-- picture's full size, which a drawn mesh that swings before a moving world does not get.
local function Shows(view: string, slot: number): boolean
	return view == "Cockpit" and slot ~= Slots.Wiper or view == "Chase" and not IsHand(slot)
end

local function Settle(part: BasePart, name: string)
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CanTouch = false
	part.CastShadow = false
	-- A shorter copy of the mesh would lose the channels the shader reads.
	part.AutoLodEnabled = false
	-- For the traced light a shader's part has the mean colour of its mesh, drawn anew from six sides whenever a value
	-- given to the shader changes, which here is each tick. In this mode it takes the part's own colour. The picture is
	-- the same: the shader never lets the light through.
	part.AlphaMode = Enum.AlphaMode.Transparency
	part.Color = Color3.fromRGB(34, 35, 37)
	part.Size = Vector3.one * Builder.HALF * 2
end

function Cockpit.new(parent: Instance): Cockpit
	Shaders.Install()
	local folder = Instance.new("Folder")
	folder.Name = "Cockpit"
	folder.Parent = parent
	local letters = Letters.Sheet(folder)
	-- The engine takes a tick over each mesh, and a tick is long while the demo loads. So all are handed over at once.
	local waiting = 0
	local failed: string? = nil
	local function Wear(part: MeshPart, builder: Builder.Builder, name: string)
		waiting += 1
		task.spawn(function()
			local fine, why = pcall(function()
				part.MeshId = builder:Finish(`{name}Mesh`, folder, Light.Of(name, builder.Count + 2)).ContentId
				part.Parent = folder
			end)
			if not fine then
				failed = tostring(why)
			end
			waiting -= 1
		end)
	end

	local function Paint(part: BasePart): Material
		local paint = Instance.new("Material")
		paint.Name = "Paint"
		paint.Shader = "RallyCabin"
		paint.Parent = part
		paint:SetMaterialTexture("letters", letters.ContentId)
		return paint
	end

	local still = Builder.new()
	Interior.Build(still)
	Moving.Stand(still)
	local cabin = Instance.new("MeshPart")
	Settle(cabin, "Cabin")
	local cabinPaint = Paint(cabin)
	Wear(cabin, still, "Cabin")

	local shown = Builder.new()
	Interior.Figures(shown)
	local figures = Instance.new("MeshPart")
	Settle(figures, "Figures")
	local figuresPaint = Paint(figures)
	Wear(figures, shown, "Figures")

	local live = Builder.new()
	Moving.Build(live)
	Driver.Build(live)
	local rest = Driver.Rest()
	Moving.Rest(rest)
	local pieces: { Piece } = {}
	for slot, own in live:Split(rest, Tuck) do
		local part = Instance.new("MeshPart")
		Settle(part, `Piece{slot}`)
		local paint = Paint(part)
		Wear(part, own, `Piece{slot}`)
		table.insert(pieces, { Part = part, Paint = paint, Slot = slot, Told = CFrame.new(0, -99, 0), Sky = 1 })
	end

	local worn = Worn.new(folder, Settle)

	while waiting > 0 do
		task.wait()
	end
	assert(failed == nil, failed)

	local fields: Fields = {
		Cabin = cabin,
		Pieces = pieces,
		Worn = worn,
		Figures = figures,
		Parts = { cabin, figures },
		Places = {},
		Screen = figuresPaint,
		Moved = { cabinPaint, figuresPaint },
		Driver = Driver.new(),
		Frames = {},
		Next = 0,
		View = "", -- none yet: the first step settles what shows
		Travel = 0,
		Told = 0,
			Brake = 0,
		Turn = 0,
		Wheel = 0,
		Day = 1,
		Sky = 1,
		Skies = Skies(),
		}
	for _, piece in pieces do
		table.insert(fields.Parts, piece.Part)
		if piece.Slot == Slots.Head or piece.Slot == Slots.Wheel then
			table.insert(fields.Moved, piece.Paint)
		end
	end
	for _, piece in worn.Pieces do
		table.insert(fields.Parts, piece.Part)
	end
	return setmetatable(fields, Cockpit)
end

function Cockpit.Step(self: Cockpit, state: Types.CarState, dt: number)
	local shake = math.clamp(math.abs(state.Speed) / 30, 0, 1) * (if math.abs(state.Aside) > 7 then 0.030 else 0.010)
	-- At speed the front wheels turn by a degree or two where a rally driver's arms go round a quarter, so small angles
	-- are drawn large. His hands never rest: every fifth of a second they ask for a little more or less.
	local going = math.clamp(math.abs(state.Speed) / 12, 0, 1)
	local asked = math.floor(state.Seconds / 0.21)
	local mends = math.noise(asked * 0.77 + 0.3, 4.5) * 2 * math.rad(2.5 + 1.5 * math.clamp(math.abs(state.Steer) / 0.04, 0, 1))
	local lock = math.tanh(state.Steer / 0.5) * (Cockpit.Lock + Cockpit.Bend * (1 - going))
	local goal = mends * going - lock - math.tanh(state.Steer / 0.035) * Cockpit.Bend * going
	if goal > 0 then
		goal *= Cockpit.Leftward
	end
	self.Wheel += math.clamp((goal - self.Wheel) * (1 - math.exp(-dt / 0.085)), -6 * dt, 6 * dt)
	local turn = self.Wheel + shake * math.noise(state.Seconds * 13, 2.5) * 2
	self.Turn = turn
	-- The lever waits for his hand.
	self.Brake += ((if state.Handbrake and self.Driver.Grips[1].Lever > 0.9 then 1 else 0) - self.Brake) * math.min(dt * 16, 1)

	local frames = self.Frames
	local brake = Moving.Pose(state, turn, self.Brake, frames)
	Driver.Pose(self.Driver, state, turn, frames[Slots.Wheel], brake, dt, frames)
	local places = self.Places
	for index = 1, FIXED do
		places[index] = state.Frame
	end
	local view = state.View
	local worn = self.Worn
	if worn:Arrive() or view ~= self.View then
		-- They go on moving unseen: the engine blends a jump over one tick, and the picture is black no longer than that.
		self.View = view
		self.Cabin.Transparency = if Shows(view, Slots.Root) then 0 else 1
		self.Figures.Transparency = if Shows(view, Slots.Root) then 0.01 else 1
		for _, piece in self.Pieces do
			piece.Part.Transparency = if Shows(view, piece.Slot) and not (worn.Ready and view == "Cockpit" and Worn.Replaces(piece.Slot)) then 0 else 1
		end
		worn:Show(view == "Cockpit")
	end
	local seen = view == "Cockpit"
	-- The eye of a camera takes half a second to believe it, and the light on the dash with it.
	local skies = self.Skies
	if #skies > 0 then
		local place = math.max(state.Along, 0) / STRIDE
		local here, next = skies[math.floor(place) % #skies + 1], skies[(math.floor(place) + 1) % #skies + 1]
		self.Sky += (here + (next - here) * (place % 1) - self.Sky) * (1 - math.exp(-dt / 0.45))
	end
	-- Telling costs more than all the rest here, so only so many are told a tick, and all in turn.
	local tells, count, first = 0, #self.Pieces, self.Next
	for step = 1, count do
		local index = (first + step) % count + 1
		local piece = self.Pieces[index]
		local frame = frames[piece.Slot] or CFrame.identity
		places[FIXED + index] = state.Frame * frame
		local told = piece.Told
		-- From outside only the wiper shows as more than a dark shape.
		if tells == TELLS or worn.Ready and Worn.Replaces(piece.Slot) or not seen and (piece.Slot ~= Slots.Wiper or view ~= "Chase") then
			continue
		end
		if
			(frame.Position - told.Position).Magnitude > 0.015
			or frame.XVector:Dot(told.XVector) < 0.9986
			or frame.YVector:Dot(told.YVector) < 0.9986
			or math.abs(self.Sky - piece.Sky) > 0.04
		then
			tells += 1
			self.Next = index - 1
			piece.Told, piece.Sky = frame, self.Sky
			piece.Paint:SetMaterialParameter("carAt", frame.Position)
			piece.Paint:SetMaterialParameter("carSide", frame.XVector)
			piece.Paint:SetMaterialParameter("carUp", frame.YVector)
			piece.Paint:SetMaterialParameter("gap", self.Sky)
		end
	end

	if seen then
		-- As Driver opens the bones of the hand on its way to the lever.
		worn:Step(frames, self.Driver.Open, self.Sky, self.Day, state.Frame, places, FIXED + count + 1)
	else
		-- Out of sight, but a list of places has no holes.
		for index = 1, #worn.Pieces do
			places[FIXED + count + index] = state.Frame
		end
	end

	self.Travel = (self.Travel + math.abs(state.Speed) * dt) % 4096
	-- Woods close by take light from the sides, slowly: a cabin that flickers with every tree reads as a fault.
	local open = 1 + 0.26 * math.clamp(math.noise(self.Travel * 0.017, 3.5) * 1.6, -1, 1)
	self.Day += (open - self.Day) * (1 - math.exp(-dt / 0.6))
	local screen = self.Screen
	screen:SetMaterialParameter("gear", state.Gear)
	-- A last figure that runs with every tick is a smear.
	self.Told -= dt
	if self.Told <= 0 then
		self.Told = HOLD
		screen:SetMaterialParameter("kmh", math.round(math.abs(state.Speed) * 3.6))
	end
	-- At the shift point the whole row flashes.
	local revs = state.Rpm / math.max(state.MaxRpm, 1)
	screen:SetMaterialParameter("revs", if revs > 0.94 and state.Seconds * 14 % 1 > 0.5 then 2 else revs)

	workspace:BulkMoveTo(self.Parts, places)
	for _, paint in self.Moved do
		paint:SetMaterialParameter("travel", self.Travel)
		paint:SetMaterialParameter("day", self.Day)
		paint:SetMaterialParameter("gap", self.Sky)
	end
end

return Cockpit
