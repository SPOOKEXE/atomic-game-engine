--!strict
-- The tag data behind the Collection Tags panel.
--
-- Membership lives in CollectionService. How a tag looks lives in the place, as
-- one Configuration per tag under ServerStorage/TagList, so it saves with the
-- game and every editor of the place sees the same colours. The attributes are
-- the ones Roblox's Tag Editor writes: Color, Icon, Group, DrawType, Visible
-- and AlwaysOnTop. A tag that instances carry but that has no Configuration
-- yet is listed with defaults, and gets one the first time it is edited. A
-- tag whose name starts with "." is hidden from people unless they ask.
--
-- Every edit runs inside a ChangeHistoryService recording. Studio's history
-- does not capture plugin script writes, so those recordings hold nothing.

local CollectionService = game:GetService("CollectionService")
local ServerStorage = game:GetService("ServerStorage")
local ChangeHistoryService = game:GetService("ChangeHistoryService")

export type DrawType = "Box" | "Outline" | "Sphere" | "Text" | "Icon"

export type TagInfo = {
	Name: string,
	Color: Color3,
	Icon: string,
	Group: string,
	DrawType: DrawType,
	Visible: boolean,
	AlwaysOnTop: boolean,
	-- Whether a Configuration holds this tag's settings.
	Stored: boolean,
}

export type Membership = "all" | "some" | "none"

local TagManager = {}

TagManager.FOLDER_NAME = "TagList"
TagManager.DRAW_TYPES = { "Box", "Outline", "Sphere", "Text", "Icon" } :: { DrawType }

-- Roblox's Tag Editor marks its folder with this tag. It is bookkeeping, not
-- a tag anybody applies, so the list leaves it out.
local CONTAINER_TAG = "TagEditorTagContainer"

local DEFAULT_DRAW: DrawType = "Box"

-- A stable colour per name, so a fresh tag is told apart from its neighbours
-- before anybody picks one. A polynomial hash of the bytes picks the hue.
function TagManager.DefaultColor(name: string): Color3
	local hash = 7
	for index = 1, #name do
		hash = (hash * 31 + string.byte(name, index)) % 1000003
	end
	return Color3.fromHSV((hash % 360) / 360, 0.6, 0.95)
end

local function validDraw(value: any): DrawType
	for _, draw in TagManager.DRAW_TYPES do
		if value == draw then
			return draw
		end
	end
	-- The reference's Highlight has no class here; Outline is its nearest look.
	if value == "Highlight" then
		return "Outline"
	end
	return DEFAULT_DRAW
end

-- The folder of tag settings, made on request.
function TagManager.Folder(create: boolean?): Instance?
	local folder = ServerStorage:FindFirstChild(TagManager.FOLDER_NAME)
	if folder == nil and create then
		folder = Instance.new("Folder")
		folder.Name = TagManager.FOLDER_NAME
		folder.Parent = ServerStorage
	end
	return folder
end

local function configOf(name: string): Instance?
	local folder = TagManager.Folder(false)
	if folder == nil then
		return nil
	end
	for _, child in folder:GetChildren() do
		if child.Name == name and child:IsA("Configuration") then
			return child
		end
	end
	return nil
end

local function ensureConfig(name: string): Instance
	local existing = configOf(name)
	if existing then
		return existing
	end
	local config = Instance.new("Configuration")
	config.Name = name
	config:SetAttribute("Color", TagManager.DefaultColor(name))
	config:SetAttribute("Icon", "")
	config:SetAttribute("Group", "")
	config:SetAttribute("DrawType", DEFAULT_DRAW)
	config:SetAttribute("Visible", true)
	config:SetAttribute("AlwaysOnTop", false)
	config.Parent = TagManager.Folder(true) :: Instance
	return config
end

-- One tag's settings, with defaults for whatever is missing.
function TagManager.Get(name: string): TagInfo
	local config = configOf(name)
	local function read(key: string): any
		return if config then config:GetAttribute(key) else nil
	end
	local color = read("Color")
	local icon = read("Icon")
	local group = read("Group")
	local visible = read("Visible")
	local onTop = read("AlwaysOnTop")
	return {
		Name = name,
		Color = if typeof(color) == "Color3" then color else TagManager.DefaultColor(name),
		Icon = if type(icon) == "string" then icon else "",
		Group = if type(group) == "string" then group else "",
		DrawType = validDraw(read("DrawType")),
		Visible = if type(visible) == "boolean" then visible else true,
		AlwaysOnTop = if type(onTop) == "boolean" then onTop else false,
		Stored = config ~= nil,
	}
end

-- Whether a tag is hidden: its name starts with ".", which the reference
-- uses for tags meant for code rather than for people.
function TagManager.IsHidden(name: string): boolean
	return string.sub(name, 1, 1) == "."
end

-- The names of `tags` a person sees: all of them with `showHidden`, else the
-- ones not hidden.
function TagManager.Shown(tags: { string }, showHidden: boolean?): { string }
	local shown: { string } = {}
	for _, name in tags do
		if showHidden or not TagManager.IsHidden(name) then
			table.insert(shown, name)
		end
	end
	return shown
end

-- Every tag with settings or carriers, sorted by group and then name. Hidden
-- tags are left out unless `showHidden`.
function TagManager.List(showHidden: boolean?): { TagInfo }
	local names: { [string]: boolean } = {}
	local folder = TagManager.Folder(false)
	if folder then
		for _, child in folder:GetChildren() do
			if child:IsA("Configuration") then
				names[child.Name] = true
			end
		end
	end
	for _, name in CollectionService:GetAllTags() do
		-- A registered name nothing carries and nothing describes is a
		-- leftover of an edit, not a tag anybody keeps.
		if names[name] == nil and #CollectionService:GetTagged(name) > 0 then
			names[name] = true
		end
	end
	names[CONTAINER_TAG] = nil

	local list: { TagInfo } = {}
	for name in names do
		if showHidden or not TagManager.IsHidden(name) then
			table.insert(list, TagManager.Get(name))
		end
	end
	table.sort(list, function(a: TagInfo, b: TagInfo): boolean
		if a.Group ~= b.Group then
			return a.Group < b.Group
		end
		return a.Name < b.Name
	end)
	return list
end

local listeners: { () -> () } = {}

-- Calls `listener` after every edit made through this module.
function TagManager.OnChanged(listener: () -> ())
	table.insert(listeners, listener)
end

-- Runs one edit as one undo step. The edit still happens when the editor has
-- no history or another recording is open.
function TagManager.Recorded(label: string, edit: () -> ())
	local began, identifier = pcall(function(): string?
		return ChangeHistoryService:TryBeginRecording(label)
	end)
	local ok, failure = pcall(edit)
	if began and identifier then
		local operation = if ok
			then Enum.FinishRecordingOperation.Commit
			else Enum.FinishRecordingOperation.Cancel
		pcall(function()
			ChangeHistoryService:FinishRecording(identifier, operation)
		end)
	end
	for _, listener in listeners do
		listener()
	end
	if not ok then
		error(failure, 0)
	end
end

local function cleanName(name: string): string?
	local trimmed = string.match(name, "^%s*(.-)%s*$") or ""
	if trimmed == "" or trimmed == CONTAINER_TAG then
		return nil
	end
	return trimmed
end

-- Adds a tag's settings. Returns the name used, or nil and why not.
function TagManager.Create(name: string): (string?, string?)
	local clean = cleanName(name)
	if clean == nil then
		return nil, "a tag needs a name"
	end
	if configOf(clean) then
		return clean, nil
	end
	TagManager.Recorded("Create Tag", function()
		ensureConfig(clean)
	end)
	return clean, nil
end

-- Changes one setting: Color, Icon, Group, DrawType, Visible or AlwaysOnTop.
function TagManager.Set(name: string, key: string, value: any)
	TagManager.Recorded("Edit Tag", function()
		ensureConfig(name):SetAttribute(key, value)
	end)
end

-- Every group name in use, sorted.
function TagManager.Groups(): { string }
	local seen: { [string]: boolean } = {}
	local groups: { string } = {}
	for _, tag in TagManager.List(true) do
		if tag.Group ~= "" and not seen[tag.Group] then
			seen[tag.Group] = true
			table.insert(groups, tag.Group)
		end
	end
	table.sort(groups)
	return groups
end

-- Shows every tag of a group in the viewport, or hides them all when they are
-- all shown already, as the reference's group bulb does.
function TagManager.ToggleGroupVisible(group: string)
	local members: { TagInfo } = {}
	local allShown = true
	for _, tag in TagManager.List(true) do
		if tag.Group == group then
			table.insert(members, tag)
			allShown = allShown and tag.Visible
		end
	end
	TagManager.Recorded("Edit Group", function()
		for _, tag in members do
			ensureConfig(tag.Name):SetAttribute("Visible", not allShown)
		end
	end)
end

-- Takes every tag out of a group; the tags themselves stay.
function TagManager.Ungroup(group: string)
	TagManager.Recorded("Ungroup", function()
		for _, tag in TagManager.List(true) do
			if tag.Group == group then
				ensureConfig(tag.Name):SetAttribute("Group", "")
			end
		end
	end)
end

-- Every instance carrying the tag.
function TagManager.Tagged(name: string): { Instance }
	return CollectionService:GetTagged(name)
end

-- Moves every carrier and the settings to a new name. Fails without changing
-- anything when the new name is taken or the world's tag table is full.
function TagManager.Rename(old: string, new: string): (boolean, string?)
	local clean = cleanName(new)
	if clean == nil then
		return false, "a tag needs a name"
	end
	if clean == old then
		return true, nil
	end
	if configOf(clean) or #CollectionService:GetTagged(clean) > 0 then
		return false, `'{clean}' already exists`
	end
	local carriers = CollectionService:GetTagged(old)
	local refused = false
	TagManager.Recorded("Rename Tag", function()
		for _, instance in carriers do
			if not CollectionService:AddTag(instance, clean) then
				refused = true
				break
			end
		end
		if refused then
			for _, instance in carriers do
				CollectionService:RemoveTag(instance, clean)
			end
			return
		end
		for _, instance in carriers do
			CollectionService:RemoveTag(instance, old)
		end
		local config = configOf(old)
		if config then
			config.Name = clean
		end
	end)
	if refused then
		return false, "this world already holds 32 tags"
	end
	return true, nil
end

-- Removes the tag from every carrier and drops its settings.
function TagManager.Delete(name: string)
	TagManager.Recorded("Delete Tag", function()
		for _, instance in CollectionService:GetTagged(name) do
			CollectionService:RemoveTag(instance, name)
		end
		local config = configOf(name)
		if config then
			config:Destroy()
		end
	end)
end

-- Whether all, some or none of `instances` carry the tag.
function TagManager.Membership(instances: { Instance }, name: string): Membership
	local count = 0
	for _, instance in instances do
		if CollectionService:HasTag(instance, name) then
			count += 1
		end
	end
	if count == 0 then
		return "none"
	end
	return if count == #instances then "all" else "some"
end

-- Adds the tag to every instance, or removes it from every one. Returns how
-- many changed, or nil and why when the tag table refused the name.
function TagManager.Apply(instances: { Instance }, name: string, on: boolean): (number?, string?)
	local changed = 0
	local refused = false
	TagManager.Recorded(if on then "Add Tag" else "Remove Tag", function()
		for _, instance in instances do
			local had = CollectionService:HasTag(instance, name)
			if on and not had then
				if CollectionService:AddTag(instance, name) then
					changed += 1
				else
					refused = true
				end
			elseif not on and had then
				CollectionService:RemoveTag(instance, name)
				changed += 1
			end
		end
		-- Tagging from the panel records the tag in the place, so its colour
		-- is there for the next person even before anybody edits it.
		if on and changed > 0 then
			ensureConfig(name)
		end
	end)
	if refused then
		return nil, "this world already holds 32 tags"
	end
	return changed, nil
end

return TagManager
