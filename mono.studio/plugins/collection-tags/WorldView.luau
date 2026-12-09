--!strict
-- Draws tagged instances in the viewport, one look per tag.
--
-- The adornments live under the plugin's own instance, inside
-- PluginGuiService, so they are never saved, never reach a Play session and go
-- away with the plugin. A part is drawn as itself; any other instance is drawn
-- through the parts under it.

local TagManager = require("./TagManager")

type TagInfo = TagManager.TagInfo

local WorldView = {}

-- At most this many adornments, so a tag on ten thousand parts cannot stall
-- the editor.
WorldView.LIMIT = 500

-- Parts under one non-part carrier that get drawn.
local PARTS_PER_CARRIER = 32

local root: Instance? = nil

local function folder(): Instance
	local existing = root
	if existing and existing.Parent ~= nil then
		return existing
	end
	local made = Instance.new("Folder")
	made.Name = "Adornments"
	made.Parent = plugin
	root = made
	return made
end

local function partsOf(instance: Instance): { Instance }
	if instance:IsA("BasePart") then
		return { instance }
	end
	local parts: { Instance } = {}
	for _, descendant in instance:GetDescendants() do
		if descendant:IsA("BasePart") then
			table.insert(parts, descendant)
			if #parts >= PARTS_PER_CARRIER then
				break
			end
		end
	end
	return parts
end

local function billboard(part: Instance, tag: TagInfo, parent: Instance, text: string, boxed: boolean)
	local size: Vector3 = (part :: any).Size
	local gui = Instance.new("BillboardGui")
	gui.Name = tag.Name
	gui.Adornee = part
	gui.AlwaysOnTop = tag.AlwaysOnTop
	gui.Size = if boxed then UDim2.fromOffset(20, 20) else UDim2.fromOffset(160, 18)
	gui.StudsOffset = Vector3.new(0, size.Y / 2 + 1, 0)
	local label = Instance.new("TextLabel")
	label.Size = UDim2.fromScale(1, 1)
	label.Text = text
	label.TextSize = 14
	label.TextStrokeTransparency = 0
	label.TextStrokeColor3 = Color3.new(0, 0, 0)
	if boxed then
		label.BackgroundColor3 = tag.Color
		label.BackgroundTransparency = 0
		label.BorderSizePixel = 0
		label.TextColor3 = Color3.new(0, 0, 0)
	else
		label.BackgroundTransparency = 1
		label.TextColor3 = tag.Color
	end
	label.Parent = gui
	gui.Parent = parent
end

local function adorn(part: Instance, tag: TagInfo, parent: Instance)
	local draw = tag.DrawType
	if draw == "Box" or draw == "Outline" then
		local box = Instance.new("SelectionBox")
		box.Name = tag.Name
		box.Adornee = part
		box.Color3 = tag.Color
		box.AlwaysOnTop = tag.AlwaysOnTop
		box.LineThickness = if draw == "Box" then 0.03 else 0.08
		box.SurfaceColor3 = tag.Color
		box.SurfaceTransparency = if draw == "Box" then 0.75 else 1
		box.Parent = parent
	elseif draw == "Sphere" then
		local size: Vector3 = (part :: any).Size
		local sphere = Instance.new("SphereHandleAdornment")
		sphere.Name = tag.Name
		sphere.Adornee = part
		sphere.Radius = size.Magnitude / 2
		sphere.Color3 = tag.Color
		sphere.Transparency = 0.6
		sphere.AlwaysOnTop = tag.AlwaysOnTop
		sphere.Parent = parent
	elseif draw == "Text" then
		billboard(part, tag, parent, tag.Name, false)
	else
		local glyph = if tag.Icon ~= "" then tag.Icon else string.upper(string.sub(tag.Name, 1, 1))
		billboard(part, tag, parent, glyph, true)
	end
end

-- One Highlight over a whole carrier: it tints and outlines every part under
-- it, so it is not drawn part by part.
local function highlight(carrier: Instance, tag: TagInfo, parent: Instance)
	local made = Instance.new("Highlight")
	made.Name = tag.Name
	made.Adornee = carrier
	made.FillColor = tag.Color
	made.OutlineColor = tag.Color
	made.DepthMode = if tag.AlwaysOnTop
		then Enum.HighlightDepthMode.AlwaysOnTop
		else Enum.HighlightDepthMode.Occluded
	made.Parent = parent
end

-- Rebuilds every adornment. `enabled` false clears them; hidden tags are
-- drawn only with `showHidden`, as the list shows them.
function WorldView.Refresh(enabled: boolean, showHidden: boolean?): number
	local parent = folder()
	parent:ClearAllChildren()
	if not enabled then
		return 0
	end
	local drawn = 0
	for _, tag in TagManager.List(showHidden) do
		if tag.Visible then
			for _, carrier in TagManager.Tagged(tag.Name) do
				if tag.DrawType == "Highlight" then
					if drawn >= WorldView.LIMIT then
						return drawn
					end
					highlight(carrier, tag, parent)
					drawn += 1
					continue
				end
				for _, part in partsOf(carrier) do
					if drawn >= WorldView.LIMIT then
						return drawn
					end
					adorn(part, tag, parent)
					drawn += 1
				end
			end
		end
	end
	return drawn
end

-- Removes the folder, for unloading.
function WorldView.Clear()
	if root then
		root:Destroy()
		root = nil
	end
end

return WorldView
