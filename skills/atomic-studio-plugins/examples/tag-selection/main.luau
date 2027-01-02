--!strict
-- A toolbar button and a menu action that mark the selection, each as one undo
-- step, with a dock widget that shows how many instances are selected.

local Selection = game:GetService("Selection")
local ChangeHistoryService = game:GetService("ChangeHistoryService")

local info = DockWidgetPluginGuiInfo.new(Enum.InitialDockState.Right, true, false, 220, 80, 160, 60)
local widget = plugin:CreateDockWidgetPluginGui("TagSelection", info)
widget.Title = "Tag Selection"
widget.WindowsMenuSection = "General"

local label = Instance.new("TextLabel")
label.Size = UDim2.fromScale(1, 1)
label.Parent = widget

local function refresh()
	label.Text = `{#Selection:Get()} selected`
end

local function mark(value: boolean?)
	local chosen = Selection:Get()
	local recording = ChangeHistoryService:TryBeginRecording("MarkSelection", "Mark Selection")
	if not recording then
		warn("another recording is in progress")
		return
	end
	for _, instance in chosen do
		instance:SetAttribute("Marked", value)
	end
	local operation = if #chosen > 0
		then Enum.FinishRecordingOperation.Commit
		else Enum.FinishRecordingOperation.Cancel
	ChangeHistoryService:FinishRecording(recording, operation)
	print(`marked {#chosen} as {value}`)
end

local toolbar = plugin:CreateToolbar("Tag Selection")
local button = toolbar:CreateButton("tag-selection-mark", "Mark the selection", "", "Mark")
button.Click:Connect(function()
	mark(true)
end)

local clear = plugin:CreatePluginAction("tag-selection-clear", "Clear Marks", "Remove the mark from the selection")
clear.Triggered:Connect(function()
	mark(nil)
end)

Selection.SelectionChanged:Connect(refresh)
refresh()
