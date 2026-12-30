--!strict
-- A picture that moves: a camera of its own watches one firework go up again and again, high over
-- the field where nobody sees it, and draws into a label. Only this player's machine has it.

local Desk = require(script.Parent.Desk)
local Shell = require(script.Parent.Parent.FireworkKit.Shell)

local Preview = {}

-- Further up than any camera of the editor sees.
local AT = Vector3.new(0, 5200, 0)
local LENS = 40

local camera: RenderCamera? = nil
local templates: { [string]: VisualEffect } = {}
-- How much further up than the ground each of them starts.
local raised: { [string]: number } = {}
local flying: VisualEffect? = nil
local playing: string? = nil
local since, length = 0, 0

-- Where to stand so that a firework fills a picture this many times as wide as it is high.
-- A shell is watched where it opens, and the rest from the ground up.
function Preview.Frame(entry: Desk.Entry, aspect: number): CFrame
	local wide, high, middle = entry.Wide * 1.06, 0, 0
	if entry.Kind == "Shell" or #entry.Preset.Pops > 0 then
		high, middle = math.max(entry.Wide * 1.06, 16), entry.High - entry.Wide * 0.06
	else
		high, middle = math.max(entry.High * 1.12, 3), entry.High * 0.52
	end
	local reach = math.max(high, wide / aspect) / 2 / math.tan(math.rad(LENS / 2))
	return CFrame.lookAt(Vector3.new(0, middle, reach), Vector3.new(0, middle, 0))
end

local function Camera(): RenderCamera
	local made = camera
	if made == nil then
		made = Instance.new("RenderCamera")
		made.Name = "FireworkPreview"
		made.FieldOfView = LENS
		made.FarPlaneZ = 900
		made.ImageWidth, made.ImageHeight = 512, 288
		made.FPS = 30
		made.CameraType = Enum.CameraType.Scriptable
		made.Parent = workspace
		camera = made
	end
	return made :: RenderCamera
end
function Preview.Image(): string
	return Camera().ContentId
end

local function Stop()
	if flying ~= nil then
		(flying :: VisualEffect):Destroy()
		flying = nil
	end
end

-- Of a shell only the end of its climb is shown, or the picture were empty half of the time.
local RISE = 0.4
local function Short(entry: Desk.Entry): boolean
	return entry.Kind == "Shell" and #entry.Preset.Pops > 0
end
local function Built(entry: Desk.Entry): (VisualEffect, number)
	if not Short(entry) then
		return Shell.Build(entry.Preset), 0
	end
	local preset = table.clone(entry.Preset)
	local launch = table.clone(preset.Launch)
	launch.Time, launch.Speed, launch.Flash, launch.Hush = RISE, 14, 0, true
	preset.Launch = launch
	return Shell.Build(preset), entry.High - (Shell.Size(preset))
end

-- Shows this firework from now on, or nothing.
function Preview.Show(work: string?)
	if playing == work then
		return
	end
	playing = work
	Stop()
	local watching = Camera()
	watching.AutoRender = work ~= nil
	local entry = if work ~= nil then Desk.Catalogue.Get(work) else nil
	if entry ~= nil then
		watching.CFrame = CFrame.new(AT) * Preview.Frame(entry, 512 / 288)
		length = (if Short(entry) then RISE else entry.Lift) + entry.Burn + 0.3
		since = -math.huge
	end
end

-- Sends it up again when it has burnt out.
function Preview.Step()
	local work = playing
	if work == nil or os.clock() - since < length then
		return
	end
	since = os.clock()
	Stop()
	local template = templates[work]
	if template == nil then
		template, raised[work] = Built(Desk.Catalogue.Get(work) :: Desk.Entry)
		-- Nothing up there is lit by it, and nobody should hear it.
		Shell.Lights(template, false)
		for _, piece in template:GetDescendants() do
			if piece:IsA("Sound") then
				(piece :: Sound).Volume = 0
			end
		end
		templates[work] = template
	end
	local effect = template:Clone() :: VisualEffect
	effect.CFrame = CFrame.new(AT + Vector3.new(0, raised[work], 0))
	effect.Parent = workspace
	effect:Play()
	flying = effect
end

return Preview
