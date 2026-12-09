--!strict
-- A small box beside the pointer naming what it is over in the viewport and
-- the tags that instance carries, each in its tag's colour and icon.
--
-- The pointer comes from UserInputService and the ray from the camera, which
-- Studio maps through the viewport the pointer is over. The box is a ScreenGui
-- under the plugin, so Studio draws it over the edit view and never saves it.

local CollectionService = game:GetService("CollectionService")

local TagManager = require("./TagManager")

local TooltipView = {}

-- How far the pointer ray looks, in metres.
TooltipView.RANGE = 1000

-- How many near-invisible parts a ray looks through before giving up.
TooltipView.STEPS = 10

-- A part this transparent or more is looked through, as the reference does.
local SEE_THROUGH = 0.9

local BLACK = Color3.new(0, 0, 0)
local WHITE = Color3.new(1, 1, 1)
local DIM = Color3.fromRGB(140, 140, 140)
local LINE = Color3.fromRGB(48, 48, 48)
local ROW = 18
local CHAR = 7

local function tagsOf(instance: Instance, showHidden: boolean): { string }
	local tags = TagManager.Shown(CollectionService:GetTags(instance), showHidden)
	table.sort(tags)
	return tags
end

-- The tagged instance under a viewport pixel and its sorted tags: the part
-- the ray meets, or that part's Model when the part carries none. A part
-- that carries nothing and is near invisible is looked through.
function TooltipView.Pick(x: number, y: number, showHidden: boolean): (Instance?, { string })
	local camera = workspace.CurrentCamera
	if camera == nil then
		return nil, {}
	end
	local ray = camera:ViewportPointToRay(x, y)
	local origin = ray.Origin
	local direction = ray.Direction
	local left = TooltipView.RANGE
	for _ = 1, TooltipView.STEPS do
		local hit = workspace:Raycast(origin, direction * left)
		if hit == nil then
			break
		end
		local object = hit.Instance
		local tags = tagsOf(object, showHidden)
		if #tags > 0 then
			return object, tags
		end
		local model = object.Parent
		if model and model:IsA("Model") then
			local modelTags = tagsOf(model, showHidden)
			if #modelTags > 0 then
				return model, modelTags
			end
		end
		if not object:IsA("BasePart") or (object :: any).Transparency < SEE_THROUGH then
			break
		end
		left -= hit.Distance + 0.01
		origin = hit.Position + direction * 0.01
		if left <= 0 then
			break
		end
	end
	return nil, {}
end

export type Tooltip = {
	Gui: ScreenGui,
	-- Shows the box for `instance` at a pointer position, rebuilding its rows
	-- only when the instance or its tags changed.
	Show: (self: Tooltip, x: number, y: number, instance: Instance, tags: { string }) -> (),
	Hide: (self: Tooltip) -> (),
	Destroy: (self: Tooltip) -> (),
}

-- Makes the box, hidden, as a ScreenGui under `parent`.
function TooltipView.new(parent: Instance): Tooltip
	local gui = Instance.new("ScreenGui")
	gui.Name = "CollectionTagsTooltip"
	gui.IgnoreGuiInset = true
	gui.DisplayOrder = 100
	gui.Enabled = false

	local window = Instance.new("Frame")
	window.Name = "Window"
	window.BackgroundColor3 = BLACK
	window.BorderColor3 = LINE
	window.BorderSizePixel = 1
	window.Parent = gui
	gui.Parent = parent

	local shown = ""

	local function text(name: string, value: string, color: Color3, x: number, y: number, width: number)
		local label = Instance.new("TextLabel")
		label.Name = name
		label.Text = value
		label.TextColor3 = color
		label.TextSize = 13
		label.TextXAlignment = Enum.TextXAlignment.Left
		label.BackgroundTransparency = 1
		label.BorderSizePixel = 0
		label.Position = UDim2.fromOffset(x, y)
		label.Size = UDim2.fromOffset(width, ROW)
		label.Parent = window
	end

	local function show(self: Tooltip, x: number, y: number, instance: Instance, tags: { string })
		local key = instance:GetFullName() .. "\n" .. table.concat(tags, "\n")
		if key ~= shown then
			shown = key
			window:ClearAllChildren()
			local width = (#instance.Name + #instance.ClassName + 2) * CHAR
			for _, name in tags do
				width = math.max(width, (#name + 3) * CHAR + 16)
			end
			width += 16
			text("Title", instance.Name, WHITE, 8, 2, width - 16)
			text("Class", instance.ClassName, DIM, 8 + (#instance.Name + 1) * CHAR, 2, width)
			for index, name in tags do
				local tag = TagManager.Get(name)
				local top = 2 + index * ROW
				local swatch = Instance.new("Frame")
				swatch.Name = "Swatch"
				swatch.BackgroundColor3 = tag.Color
				swatch.BorderSizePixel = 0
				swatch.Position = UDim2.fromOffset(8, top + 4)
				swatch.Size = UDim2.fromOffset(10, 10)
				swatch.Parent = window
				local caption = if tag.Icon ~= "" then tag.Icon .. " " .. name else name
				text(name, caption, tag.Color, 24, top, width - 30)
			end
			window.Size = UDim2.fromOffset(width, (#tags + 1) * ROW + 6)
		end
		window.Position = UDim2.fromOffset(x + 20, y)
		self.Gui.Enabled = true
	end

	local function hide(self: Tooltip)
		self.Gui.Enabled = false
	end

	local function destroy(self: Tooltip)
		self.Gui:Destroy()
	end

	local tooltip: Tooltip = { Gui = gui, Show = show, Hide = hide, Destroy = destroy }
	return tooltip
end

return TooltipView
