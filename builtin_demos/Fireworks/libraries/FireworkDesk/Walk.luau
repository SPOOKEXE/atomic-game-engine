--!strict
-- The show as one builds it on the ground: the player walks the field, holds a firework and loads
-- it into the rack they look at, lights one by hand, and carries racks about.

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local UserInputService = game:GetService("UserInputService")

local Desk = require(script.Parent.Desk)
local Library = require(script.Parent.Library)
local Stage = require(script.Parent.Stage)
local Theme = require(script.Parent.Theme)
type Place = Desk.Place

local Walk = {}

-- How far an arm and a glance reach, in metres.
local REACH = 6
local SLOTS = 9
local held: { string } = { "FW-101", "FW-103", "FW-110", "FW-112", "FW-216", "FW-304", "FW-402", "FW-501", "FW-602" }
local slot = 1

type Walker = { Camera: Camera, Feet: () -> (Vector3, boolean), Speed: () -> number, Looking: () -> boolean, Put: (at: Vector3, facing: number?) -> (), Look: (turn: number, tilt: number) -> (), Release: () -> (), Stop: () -> () }
local walker: Walker? = nil
local carried: { Id: number, Kind: string, Part: BasePart }? = nil
local screen: ScreenGui
local prompt: TextLabel
local name: TextLabel
local cards: { Frame } = {}
local steps: { Sound } = {}
local went, stepped = 0, 1

function Walk.On(): boolean
	return walker ~= nil
end
-- Whether the mouse turns the head, and not the pointer.
function Walk.Looking(): boolean
	return walker ~= nil and (walker :: Walker).Looking()
end

local function PartOf(id: number): BasePart?
	local line = workspace:FindFirstChild("FiringLine")
	for _, part in if line ~= nil then line:GetChildren() else {} do
		if part:GetAttribute("Place") == id then
			return part :: BasePart
		end
	end
	return nil
end
-- The rack that is looked at and near enough.
local function Aimed(from: CFrame): Place?
	local best: Place?, most = nil, 0
	for _, place in Desk.Show.Places do
		local size = (Desk.Racks.Get(place.Rack) :: any).Size
		local way = Vector3.new(place.X, size.Y / 2, place.Z) - from.Position
		local far = way.Magnitude
		if far < REACH then
			local dot = from.LookVector:Dot(way.Unit)
			-- As wide as the rack looks from here, and a little more.
			if dot > math.cos(math.atan((size.X / 2 + 0.35) / far)) and dot > most then
				best, most = place, dot
			end
		end
	end
	return best
end
-- A spot on the grass before the feet, and which way a rack there faces.
local function Before(from: CFrame): (Vector3, number)
	local ahead = Vector3.new(from.LookVector.X, 0, from.LookVector.Z).Unit
	local at = from.Position + ahead * 1.9
	return Vector3.new(at.X, 0, at.Z), math.deg(math.atan2(ahead.X, -ahead.Z))
end

local function Paint()
	for index, card in cards do
		card.BorderColor3 = if index == slot then Theme.ACCENT else Theme.LINE;
		(card:FindFirstChild("Picture") :: ImageLabel).Image = Library.Picture(held[index])
	end
	local entry = Desk.Catalogue.Get(held[slot]) :: Desk.Entry
	name.Text = `{entry.Name}   {Theme.Money(Desk.Cost(entry.Id))}` .. (if Desk.Lean ~= 0 then string.format("   leans %g", Desk.Lean) else "")
end
local function Hold(index: number)
	slot = (index - 1) % SLOTS + 1
	Desk.Pick(held[slot])
	Paint()
end

local function Load()
	local place = if Desk.Aimed ~= nil then Desk.Document.Place(Desk.Show, Desk.Aimed) else nil
	if place == nil then
		return
	end
	local work = held[slot]
	local entry = Desk.Catalogue.Get(work) :: Desk.Entry
	if Desk.Playing() then
		-- Played by hand: it goes up at once, and the show keeps it.
		local now = math.max(Desk.Time() - 0.05, 0)
		Desk.Fire(place.Id, work, Desk.Lean, Desk.Near)
		Desk.AddAll({ { Time = now, Work = work, Place = place.Id, Lean = Desk.Lean, Near = Desk.Near } })
		Desk.Say(`{entry.Name} from {place.Name} kept at {Theme.Clock(now)}`)
	else
		local burst = Desk.Light(work, Desk.Time()) + entry.Lift
		Desk.Add(place.Id, Desk.Time(), work)
		Desk.Say(`{entry.Name} in {place.Name}, bursts at {Theme.Clock(burst)}`)
	end
end
-- Takes out the cue nearest to the playhead, or the rack itself once it is empty.
local function TakeOut()
	local place = if Desk.Aimed ~= nil then Desk.Document.Place(Desk.Show, Desk.Aimed) else nil
	if place == nil then
		return
	end
	local best: Desk.Cue?, near = nil, math.huge
	local now = Desk.Time()
	for _, cue in Desk.Show.Cues do
		local away = math.abs(cue.Time + (Desk.Catalogue.Get(cue.Work) :: Desk.Entry).Lift - now)
		if cue.Place == place.Id and away < near then
			best, near = cue, away
		end
	end
	if best ~= nil then
		Desk.Ask({ Op = "Remove", Ids = { best.Id } })
		Desk.Say(`took {(Desk.Catalogue.Get(best.Work) :: Desk.Entry).Name} at {Theme.Clock(best.Time)} out of {place.Name}`)
	else
		Desk.Ask({ Op = "RemovePlace", Id = place.Id })
		Desk.Say(`took {place.Name} away`)
	end
end
local function Carry(from: CFrame)
	local now = carried
	if now ~= nil then
		local at, turn = Before(from)
		carried = nil
		Desk.Ask({ Op = "SetPlace", Id = now.Id, X = at.X, Z = at.Z, Turn = turn })
		return
	end
	local place = if Desk.Aimed ~= nil then Desk.Document.Place(Desk.Show, Desk.Aimed) else nil
	local part = if place ~= nil then PartOf(place.Id) else nil
	if place ~= nil and part ~= nil then
		carried = { Id = place.Id, Kind = place.Rack, Part = part }
	end
end
local function NextKind()
	local place = if Desk.Aimed ~= nil then Desk.Document.Place(Desk.Show, Desk.Aimed) else nil
	if place ~= nil then
		local kinds = Desk.Racks.Kinds
		for index, kind in kinds do
			if kind.Id == place.Rack then
				Desk.Ask({ Op = "SetPlace", Id = place.Id, Rack = kinds[index % #kinds + 1].Id })
			end
		end
	end
end

local DIGITS: { [Enum_KeyCode]: number } = {
	[Enum.KeyCode.One] = 1,
	[Enum.KeyCode.Two] = 2,
	[Enum.KeyCode.Three] = 3,
	[Enum.KeyCode.Four] = 4,
	[Enum.KeyCode.Five] = 5,
	[Enum.KeyCode.Six] = 6,
	[Enum.KeyCode.Seven] = 7,
	[Enum.KeyCode.Eight] = 8,
	[Enum.KeyCode.Nine] = 9,
}
local function Key(input: InputObject, processed: boolean)
	local on = walker
	if on == nil or processed or UserInputService:GetFocusedTextBox() ~= nil or UserInputService:IsKeyDown(Enum.KeyCode.LeftControl) then
		return
	end
	local key = input.KeyCode
	local from = on.Camera.CFrame
	if DIGITS[key] ~= nil then
		Hold(DIGITS[key])
	elseif not on.Looking() then
		return
	elseif input.UserInputType == Enum.UserInputType.MouseButton1 then
		if carried ~= nil then
			Carry(from)
		else
			Load()
		end
	elseif key == Enum.KeyCode.F then
		if Desk.Aimed ~= nil then
			Desk.Fire(Desk.Aimed :: number, held[slot], Desk.Lean, Desk.Near)
		end
	elseif key == Enum.KeyCode.E then
		Carry(from)
	elseif key == Enum.KeyCode.G then
		local at, turn = Before(from)
		Desk.AddRack("SingleTube", at, turn)
	elseif key == Enum.KeyCode.T then
		NextKind()
	elseif key == Enum.KeyCode.X then
		TakeOut()
	elseif key == Enum.KeyCode.LeftBracket or key == Enum.KeyCode.RightBracket then
		local steep = Desk.Document.STEEPEST
		Desk.Lean = math.clamp(Desk.Lean + (if key == Enum.KeyCode.LeftBracket then -5 else 5), -steep, steep)
		Desk.Tell("Point")
		Paint()
	elseif key == Enum.KeyCode.Q then
		on.Release()
	end
end

function Walk.Start()
	if walker ~= nil then
		return
	end
	local libraries = ReplicatedStorage:FindFirstChild("FireworksLibraries") :: Instance
	local WildWalk = (require :: any)(libraries:FindFirstChild("WildWalk"))
	local eye, facing = Stage.Where()
	local at = Vector3.new(eye.X, 0, eye.Z)
	-- From far off one is put before the rack that is selected, or the middle one.
	local places = Desk.Show.Places
	local near = false
	for _, place in places do
		near = near or (Vector3.new(place.X, 0, place.Z) - at).Magnitude < 22
	end
	if not near and #places > 0 then
		local place = Desk.Document.Place(Desk.Show, Desk.Rack or 0) or places[(#places + 1) // 2]
		at, facing = Vector3.new(place.X, 0, place.Z + 3.2), 0
	end
	local made = WildWalk.Start({ At = at, Facing = facing }) :: Walker
	made.Look(facing, -12)
	made.Camera.FarPlaneZ = 2400
	walker = made
	screen.Enabled = true
	Hold(slot)
end
function Walk.Stop()
	local on = walker
	if on == nil then
		return
	end
	walker, carried = nil, nil
	local feet = on.Feet()
	local look = on.Camera.CFrame.LookVector
	on.Stop()
	on.Camera:Destroy()
	screen.Enabled = false
	Stage.Plan({})
	Desk.Aim(nil)
	Stage.Return(feet + Vector3.new(0, 2.2, 0), math.deg(math.atan2(look.X, -look.Z)))
	workspace.CurrentCamera = Stage.Camera()
end

function Walk.Step(delta: number)
	local on = walker
	if on == nil then
		return
	end
	local from = on.Camera.CFrame
	if carried ~= nil then
		local at, turn = Before(from)
		carried.Part.CFrame = CFrame.new(at + Vector3.new(0, carried.Part.Size.Y / 2 + 0.25, 0)) * CFrame.Angles(0, -math.rad(turn), 0)
		prompt.Text = "Click or E puts it down"
	else
		local place = Aimed(from)
		Desk.Aim(if place ~= nil then place.Id else nil)
		if place == nil then
			prompt.Text = "Walk up to a rack, or G for a new tube"
			Stage.Plan({})
		else
			local kind = Desk.Racks.Get(place.Rack) :: any
			local loaded = 0
			for _, cue in Desk.Show.Cues do
				if cue.Place == place.Id then
					loaded += 1
				end
			end
			prompt.Text = `{place.Name}, {string.lower(kind.Name)}, {loaded} loaded.   `
				.. (if Desk.Playing() then "Click fires and keeps it" else `Click loads it at {Theme.Clock(Desk.Time())}`)
				.. "   F lights one   E carries   T other rack   X takes out"
			Stage.Plan({ { Mouth = Desk.Racks.Mouth(kind, Desk.Document.Foot(place), Desk.Lean, Desk.Near, 1), Work = held[slot], Tint = Color3.new(1, 0.25, 0.03) } })
		end
	end
	-- Steps are heard as often as feet fall.
	local _, stands = on.Feet()
	went += if stands then on.Speed() * delta else 0
	if went > 1.25 and #steps > 0 then
		went = 0
		stepped = stepped % #steps + 1
		steps[stepped]:Play()
	end
end

function Walk.Build()
	screen = Theme.Screen("FireworkWalk", 14)
	screen.Enabled = false
	for _, size in { UDim2.fromOffset(11, 1), UDim2.fromOffset(1, 11) } do
		Theme.Make("Frame", screen, { Name = "Aim", AnchorPoint = Vector2.new(0.5, 0.5), Position = UDim2.fromScale(0.5, 0.5), Size = size, BackgroundColor3 = Theme.TEXT, BackgroundTransparency = 0.2 })
	end
	prompt = Theme.Label(screen, "", { Name = "Prompt", AnchorPoint = Vector2.new(0.5, 0), Position = UDim2.new(0.5, 0, 0.5, 26), Size = UDim2.new(1, -40, 0, 18), TextXAlignment = Enum.TextXAlignment.Center, TextStrokeTransparency = 0.3, TextStrokeColor3 = Theme.BLACK })
	local WIDE = SLOTS * 58 + 4
	local bar = Theme.Make("Frame", screen, { Name = "Hand", BackgroundTransparency = 0.15, BackgroundColor3 = Theme.PANEL, AnchorPoint = Vector2.new(0.5, 0), Size = UDim2.fromOffset(WIDE, 66) })
	name = Theme.Label(bar, "", { Position = UDim2.fromOffset(6, 1), Size = UDim2.new(1, -12, 0, 18), TextXAlignment = Enum.TextXAlignment.Center })
	for index = 1, SLOTS do
		local card = Theme.Make("Frame", bar, { Name = `Slot{index}`, BackgroundColor3 = Theme.BLACK, BorderSizePixel = 1, BorderColor3 = Theme.LINE, Position = UDim2.fromOffset(4 + (index - 1) * 58, 20), Size = UDim2.fromOffset(54, 42) })
		Theme.Make("ImageLabel", card, { Name = "Picture", ScaleType = Enum.ScaleType.Crop, Size = UDim2.fromScale(1, 1) })
		Theme.Label(card, tostring(index), { Position = UDim2.fromOffset(4, 0), Size = UDim2.fromOffset(12, 14), TextSize = 11, Font = Theme.MONO, TextStrokeTransparency = 0.2, TextStrokeColor3 = Theme.BLACK })
		cards[index] = card
	end
	for index = 1, 4 do
		steps[index] = Theme.Make("Sound", screen, { Name = "Step", SoundId = `demoassets/Fireworks/audio/step{index}.mp3`, Volume = 0.25 })
	end
	UserInputService.InputBegan:Connect(Key)
	UserInputService.InputChanged:Connect(function(input: InputObject)
		if input.UserInputType == Enum.UserInputType.MouseWheel and Walk.Looking() then
			Hold(slot - (if input.Position.Z > 0 then 1 else -1))
		end
	end)
	-- What is picked in the library goes into the hand.
	Desk.On({ "Pick" }, function()
		if walker ~= nil and held[slot] ~= Desk.Work then
			held[slot] = Desk.Work
			Paint()
		end
	end)
	Desk.On({ "Show" }, function()
		if walker ~= nil then
			Paint()
		end
	end)
end
-- Puts what is in the hand right above the dock, whose top is at `y`.
function Walk.Lay(y: number)
	(screen:FindFirstChild("Hand") :: Frame).Position = UDim2.new(0.5, 0, 0, y - 72)
end

return Walk
