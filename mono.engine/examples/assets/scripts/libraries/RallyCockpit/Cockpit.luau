--!strict
-- The inside of the car: cabin, driver, steering wheel, display and wiper. `Cockpit.new(parent)`, then `Step` once a
-- tick and `Draw` once a drawn frame.
--
-- Every part stands on the car, unturned, and is moved with it once a tick; the engine draws all of them where it draws the
-- car. What moves in the car hangs on bones, and those are posed in the drawn frame, on the camera's own beat: hands, arms
-- and wheel of one frame belong to the same moment. All parts wear the shader in `Shaders`; none collides, casts a shadow or
-- asks the engine's lamps for light.

local Builder = require(script.Parent.Builder)
local Driver = require(script.Parent.Driver)
local Hand = require(script.Parent.Hand)
local Interior = require(script.Parent.Interior)
local Letters = require(script.Parent.Letters)
local Light = require(script.Parent.Light)
local Mirror = require(script.Parent.Mirror)
local Moving = require(script.Parent.Moving)
local Shaders = require(script.Parent.Shaders)
local Slots = require(script.Parent.Slots)
local Smear = require(script.Parent.Smear)
local Worn = require(script.Parent.Worn)
local Ask = require(script.Parent.Parent.RallyShared.Ask)
local Pace = require(script.Parent.Parent.RallyShared.Pace)
local Types = require(script.Parent.Parent.RallyShared.Types)

local Cockpit = {}
Cockpit.__index = Cockpit

-- Radians the wheel is drawn turned at full lock. The rack is so quick that he never lets go of the rim.
Cockpit.Lock = math.rad(22)
-- How far the wheel is drawn turned in a long fast bend, on top of its share of the lock, and the steer that is most of it.
Cockpit.Bend = math.rad(20)
local FAST_STEER = 0.05
-- To the left it is drawn turned less: further on, his right hand would hide the speed on the display.
local LEFTWARD = 0.70
-- His hands never rest: radians that they mend the line by at speed, about once a second.
local MENDS, MENDS_OFTEN = math.rad(2.6), 1.3
-- Arms are heavy. The wheel is drawn after its goal with this pull and calm a second, no faster than so many radians a second,
-- and gathers and loses speed no quicker than so many a second squared.
local FOLLOW, SETTLE = 11, 40
local FASTEST, HARDEST = math.rad(400), 55
-- Seconds over which a jump of the goal is spread, so the push on the wheel starts softly too.
local SOFTEN = 0.05
-- And over which the handbrake comes up, twice in a row.
local LEVER = 0.07

-- What moves with one bone alone.
type Piece = {
	Part: BasePart,
	Bone: Bone,
	Paint: Material,
	Slot: number,
	Shown: boolean,
}
type Fields = {
	Cabin: BasePart,
	Figures: BasePart,
	Pieces: { Piece },
	Worn: Worn.Worn,
	Mirror: Mirror.Mirror,
	Smear: Smear.Smear,
	Parts: { Instance }, -- the cabin, the figures, the door mirror's glass, then the pieces, then what comes from Blender
	Places: { CFrame },
	Screen: Material,
	Moved: { Material }, -- what mirrors the wood going by, told of it and of the light each tick
	Lit: { Material }, -- the rest of what shows, told of the light alone
	SaidDay: number, -- the light they were told last
	SaidSky: number,
	Driver: Driver.Driver,
	Frames: { [number]: CFrame }, -- of this drawn frame, by bone, in the car's frame
	State: Types.CarState?, -- of the last tick
	Clock: number, -- the drive's seconds in the drawn frame
	Since: number, -- seconds since the gear changed there
	Shifted: number, -- the same in the last tick
	Resets: number,
	View: string, -- the view the parts are shown for
	Travel: number,
	Told: number, -- seconds until it is read again
	Glide: number, -- how far the reflection in the display has moved, in widths of it
	Pulled: number, -- how far the handbrake is asked up, 0 to 1
	Brake: number, -- and how far it is
	Asked: number, -- radians the hands are asked to turn the wheel to, after the tick's jumps are taken out
	Turn: number, -- where it is drawn
	Turning: number, -- and how fast it goes
	Day: number, -- how much light the sides give, about 1
	Sky: number, -- how much the gap in the wood ahead gives, 1 as a mean of the whole road
	Skies: { number }, -- the same all along the road, every `STRIDE` metres; empty without a wood
}
export type Cockpit = typeof(setmetatable({} :: Fields, Cockpit))

-- Seconds one speed stays on the display at least.
local HOLD = 0.2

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

-- Ticks that the cab waits for the gloves of the pack before it makes hands of its own: about two seconds.
local PATIENCE = 120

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

-- The middle of a closed hand, from the rim it holds.
local PALM = Vector3.new(0.018, 0, 0.012)

-- Whether a part shows in a view. In the seat it is his own eye that looks: all of him is there but the head, for he can look
-- down at himself and over his shoulder. There the glass draws its own wiper, with exact edges at the picture's full size,
-- which a drawn mesh that swings before a moving world does not get. From behind the car his hands are less than a pixel or
-- two behind dark glass. From the bonnet all of it is behind the lens but the wiper, which would sweep past a hand's breadth
-- under it.
local function Shows(view: string, slot: number): boolean
	if view == "Cockpit" then
		return slot ~= Slots.Wiper and slot ~= Slots.Head
	end
	return view == "Chase" and not IsHand(slot)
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

-- Puts the cab's shaders in the world, asked for under `parent`. Called ahead of `new`, they are compiled with those of the
-- other libraries.
function Cockpit.Warm(parent: Instance)
	Shaders.Install()
	Mirror.Install()
	Smear.Install()
	for _, shader in { "RallyCabin", "RallyGlove", "RallySleeve", "RallyMirror" } do
		Ask(parent, shader)
	end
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
	local function Wear(part: BasePart, builder: Builder.Builder, name: string, hung: boolean)
		-- Booked here and not in the thread: a pause there would let this one begin a second frame's work in the same frame.
		Pace.Spend(builder.Count * Builder.PACKED)
		waiting += 1
		task.spawn(function()
			local fine, why = pcall(function()
				(part :: any).MeshId = builder:Finish(`{name}Mesh`, folder, Light.Of(name, builder.Count + 2), hung).ContentId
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
		paint:SetMaterialTexture("hold", "demoassets/rally/wheel-hold.atex")
		return paint
	end

	local shown = Builder.new()
	Interior.Figures(shown)
	local figures = Instance.new("MeshPart")
	Settle(figures, "Figures")
	local figuresPaint = Paint(figures)
	Wear(figures, shown, "Figures", false)
	local mirror = Mirror.new(folder, Settle)
	local worn = Worn.new(folder, Settle)

	local still = Builder.new()
	Interior.Build(still)
	Moving.Stand(still)
	local cabin = Instance.new("MeshPart")
	Settle(cabin, "Cabin")
	local cabinPaint = Paint(cabin)
	Wear(cabin, still, "Cabin", false)

	local rest = Driver.Rest()
	Moving.Rest(rest)
	local pieces: { Piece } = {}
	-- Each bone's share of what was built becomes a part of its own.
	local function Hang(built: Builder.Builder)
		for slot, own in built:Split(rest, Tuck) do
			local part = Instance.new("SkinnedMeshPart")
			Settle(part, `Piece{slot}`)
			local bone = Instance.new("Bone")
			bone.Name = "Place"
			bone.Parent = part
			part:SetBones({ bone } :: { any })
			local paint = Paint(part)
			Wear(part, own, `Piece{slot}`, true)
			table.insert(pieces, { Part = part, Bone = bone, Paint = paint, Slot = slot, Shown = false })
		end
	end
	local live = Builder.new()
	Moving.Build(live)
	Driver.Build(live)
	Hang(live)
	-- The gloves from Blender have mostly come by now. Where they have not after a while, the pack is missing or slow.
	for _ = 1, PATIENCE do
		if worn:Arrive() then
			break
		end
		task.wait()
	end
	if not worn.Ready then
		local hands = Builder.new()
		Driver.Hands(hands)
		Hang(hands)
	end

	while waiting > 0 do
		task.wait()
	end
	assert(failed == nil, failed)

	local fields: Fields = {
		Cabin = cabin,
		Pieces = pieces,
		Worn = worn,
		Mirror = mirror,
		Smear = Smear.new(),
		Figures = figures,
		Parts = { cabin, figures, mirror.Part },
		Places = {},
		Screen = figuresPaint,
		Moved = { cabinPaint, figuresPaint },
		Lit = {},
		SaidDay = -1,
		SaidSky = -1,
		Driver = Driver.new(),
		Frames = {},
		State = nil,
		Clock = 0,
		Since = 10,
		Shifted = 10,
		Resets = -1,
		View = "", -- none yet: the first step settles what shows
		Travel = 0,
		Told = 0,
		Glide = 0,
		Pulled = 0,
		Brake = 0,
		Asked = 0,
		Turn = 0,
		Turning = 0,
		Day = 1,
		Sky = 1,
		Skies = Skies(),
	}
	for _, piece in pieces do
		table.insert(fields.Parts, piece.Part)
		if piece.Slot == Slots.Wheel then
			table.insert(fields.Moved, piece.Paint)
		end
	end
	for _, piece in worn.Pieces do
		table.insert(fields.Parts, piece.Part)
	end
	return setmetatable(fields, Cockpit)
end

-- Settles what shows, when the view changes and when what comes from Blender has arrived.
local function Reveal(self: Cockpit, view: string)
	local worn = self.Worn
	if not worn:Arrive() and view == self.View then
		return
	end
	-- They go on standing in the car unseen: the engine blends a jump over one tick.
	self.View = view
	self.Cabin.Transparency = if Shows(view, Slots.Root) then 0 else 1
	self.Figures.Transparency = if Shows(view, Slots.Root) then 0.01 else 1
	for _, piece in self.Pieces do
		piece.Shown = Shows(view, piece.Slot) and not (worn.Ready and view == "Cockpit" and Worn.Replaces(piece.Slot))
		piece.Part.Transparency = if piece.Shown then 0 else 1
	end
	worn:Show(view == "Cockpit")
	self.Mirror:Show(view == "Cockpit")
	table.clear(self.Lit)
	self.SaidDay = -1
	for _, piece in self.Pieces do
		if piece.Shown and piece.Slot ~= Slots.Wheel then
			table.insert(self.Lit, piece.Paint)
		end
	end
	if view == "Cockpit" and worn.Ready then
		for _, piece in worn.Pieces do
			table.insert(self.Lit, piece.Paint)
		end
	end
end

-- One tick: the parts go with the car, the display and the light change.
function Cockpit.Step(self: Cockpit, state: Types.CarState, dt: number)
	self.State = state
	if self.Resets ~= state.Resets then
		self.Resets = state.Resets
		self.Clock, self.Asked, self.Turn, self.Turning = state.Seconds, 0, 0, 0
		self.Pulled, self.Brake = 0, 0
	end
	if state.SinceShift < self.Shifted then
		self.Since = state.SinceShift
	end
	self.Shifted = state.SinceShift
	Driver.Feel(self.Driver, state, dt)
	Reveal(self, state.View)
	self.Mirror:Step(state, dt)

	-- The eye of a camera takes half a second to believe it, and the light on the dash with it.
	local skies = self.Skies
	if #skies > 0 then
		local place = math.max(state.Along, 0) / STRIDE
		local here, next = skies[math.floor(place) % #skies + 1], skies[(math.floor(place) + 1) % #skies + 1]
		self.Sky += (here + (next - here) * (place % 1) - self.Sky) * (1 - math.exp(-dt / 0.45))
	end
	self.Travel = (self.Travel + math.abs(state.Speed) * dt) % 4096
	-- Woods close by take light from the sides, slowly: a cabin that flickers with every tree reads as a fault.
	local open = 1 + 0.26 * math.clamp(math.noise(self.Travel * 0.017, 3.5) * 1.6, -1, 1)
	self.Day += (open - self.Day) * (1 - math.exp(-dt / 0.6))
	local screen = self.Screen
	screen:SetMaterialParameter("gear", state.Gear)
	local revs = state.Rpm / math.max(state.MaxRpm, 1)
	-- A last figure that runs with every tick is a smear.
	self.Told -= dt
	if self.Told <= 0 then
		self.Told = HOLD
		screen:SetMaterialParameter("kmh", math.round(math.abs(state.Speed) * 3.6))
		screen:SetMaterialParameter("turns", math.round(math.min(revs, 1) * 76))
	end
	-- The sky's reflection in the pane slides as the car turns and leans, and stays between the figures.
	local ahead, aside = state.Frame.LookVector, state.Frame.RightVector
	local glide = math.clamp(0.022 * math.sin(2 * math.atan2(ahead.X, ahead.Z)) + 0.35 * aside.Y + 0.15 * ahead.Y, -0.028, 0.028)
	if math.abs(glide - self.Glide) > 0.001 then
		self.Glide = glide
		screen:SetMaterialParameter("glide", glide)
	end
	-- At the shift point the whole row flashes.
	screen:SetMaterialParameter("revs", if revs > 0.94 and state.Seconds * 14 % 1 > 0.5 then 2 else revs)

	local places, stood = self.Places, #self.Parts - #self.Worn.Pieces
	local hands = state.Frame * Worn.Stand
	for index = 1, #self.Parts do
		places[index] = if index <= stood then state.Frame else hands
	end
	workspace:BulkMoveTo(self.Parts, places)
	-- Telling costs more than all the rest here: only what shows is told, and only a change that an eye could find.
	if math.abs(self.Day - self.SaidDay) + math.abs(self.Sky - self.SaidSky) > 0.004 then
		self.SaidDay, self.SaidSky = self.Day, self.Sky
		for _, paint in self.Lit do
			paint:SetMaterialParameter("day", self.Day)
			paint:SetMaterialParameter("gap", self.Sky)
		end
	end
	-- Hands that did not come from the pack lie otherwise: they leave no shade of these.
	local on = if self.Worn.Ready then 1 else 0
	local grips = self.Driver.Grips
	for _, paint in self.Moved do
		paint:SetMaterialParameter("holdRight", on * (1 - math.clamp(grips[1].Lever * 12, 0, 1)))
		paint:SetMaterialParameter("holdLeft", on * (1 - math.clamp(grips[2].Lever * 12, 0, 1)))
		paint:SetMaterialParameter("travel", self.Travel)
		paint:SetMaterialParameter("day", self.Day)
		paint:SetMaterialParameter("gap", self.Sky)
	end
end

-- Where the hands would have the wheel, in radians, left is positive. At speed the front wheels turn by a degree or two where
-- a rally driver's arms go round a quarter, so small angles are drawn large.
local function Goal(state: Types.CarState, clock: number): number
	local going = math.clamp(math.abs(state.Speed) / 12, 0, 1)
	local lock = math.tanh(state.Steer / 0.5) * (Cockpit.Lock + Cockpit.Bend * (1 - going))
	local mends = math.noise(clock * MENDS_OFTEN, 4.5) * 2 * MENDS
	local goal = mends * going - lock - math.tanh(state.Steer / FAST_STEER) * Cockpit.Bend * going
	return if goal > 0 then goal * LEFTWARD else goal
end

-- Turns the wheel for `dt` seconds after its goal, as arms do.
local function Turn(self: Cockpit, goal: number, dt: number)
	local steps = math.clamp(math.ceil(dt * 240), 1, 24)
	local step = dt / steps
	for _ = 1, steps do
		self.Asked += (goal - self.Asked) * (1 - math.exp(-step / SOFTEN))
		local fast = math.clamp((self.Asked - self.Turn) * FOLLOW, -FASTEST, FASTEST)
		self.Turning += math.clamp((fast - self.Turning) * SETTLE, -HARDEST, HARDEST) * step
		self.Turn += self.Turning * step
	end
end

-- One drawn frame: machinery, arms and hands, all of the same moment.
function Cockpit.Draw(self: Cockpit, _state: Types.CarState, dt: number)
	local state = self.State
	if state == nil then
		return
	end
	-- Ticks come unevenly between the drawn frames. The clock runs with the frames and is drawn to the ticks' slowly.
	self.Clock += dt + (state.Seconds - self.Clock - dt) * (1 - math.exp(-dt * 2))
	self.Since += dt
	Turn(self, Goal(state, self.Clock), dt)
	-- The lever waits for his hand.
	local pulled = if state.Handbrake and self.Driver.Grips[1].Lever > 0.9 then 1 else 0
	self.Pulled += (pulled - self.Pulled) * (1 - math.exp(-dt / LEVER))
	self.Brake += (self.Pulled - self.Brake) * (1 - math.exp(-dt / LEVER))
	if not Shows(self.View, Slots.Root) then
		self.Smear:Off()
		return
	end
	local frames = self.Frames
	local rough = 1 + 1.2 * math.clamp((math.abs(state.Aside) - 6) / 2, 0, 1)
	local rattle = 0.25 * math.clamp(state.Rpm / math.max(state.MaxRpm, 1), 0, 1) + 0.75 * math.clamp(math.abs(state.Speed) / 30, 0, 1) * rough
	local brake = Moving.Pose(self.Clock, self.Since, self.Turn, self.Brake, rattle, frames)
	Driver.Pose(self.Driver, state, self.Clock, self.Turn, brake, dt, frames)
	for _, piece in self.Pieces do
		if piece.Shown then
			piece.Bone.Transform = frames[piece.Slot]
		end
	end
	if self.View == "Cockpit" and self.Worn.Ready then
		self.Worn:Pose(frames, self.Driver.Grips)
		local lever, palm, fore = self.Driver.Grips[1].Lever, frames[Slots.HandRight], frames[Slots.ForeRight]
		local car = self.Worn:Car()
		self.Smear:Draw(car, lever > 0.005 and lever < 0.995, palm:PointToWorldSpace(PALM), palm:PointToWorldSpace(Hand.Wrist), fore.Position, dt)
	else
		self.Smear:Off()
	end
	self.Mirror:Draw(self.Sky, self.Clock, rattle, dt)
end

return Cockpit
