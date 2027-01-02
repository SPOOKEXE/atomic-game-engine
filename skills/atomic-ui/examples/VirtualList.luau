--!strict
-- Ten thousand rows from one row template. The script publishes only the page
-- around the scroll position, as keyed records. Prints the canvas and the page.

local screen = Instance.new("ScreenGui")
local player = game:GetService("Players").LocalPlayer
screen.Parent = if player then player:WaitForChild("PlayerGui", 10) :: Instance else game:GetService("StarterGui")

local scroller = Instance.new("ScrollingFrame")
scroller.Size = UDim2.fromOffset(240, 240)
scroller.ScrollingDirection = Enum.ScrollingDirection.Y
scroller.CanvasSize = UDim2.fromOffset(0, 0)
scroller.Parent = screen

local COUNT, HEIGHT, PAGE = 10000, 24, 32
local collection = Instance.new("UIVirtualCollection")
collection.ItemCount = COUNT
collection.FixedExtent = HEIGHT
collection.Parent = scroller

-- The first GuiObject under the collection is the row template.
local row = Instance.new("TextLabel")
row.Size = UDim2.new(1, 0, 0, HEIGHT)
row.Parent = collection
-- `$item.<field>` reads the record the row shows.
local binding = Instance.new("UIBinding")
binding.SourcePath = "$item.Title"
binding.Target = "Text"
binding.Parent = row

local revision = 0
local function publish()
	local first = math.clamp(math.floor(scroller.CanvasPosition.Y / HEIGHT) - 4, 0, COUNT - PAGE)
	local records = {}
	for offset = 0, PAGE - 1 do
		local index = first + offset
		table.insert(records, { Key = "item" .. index, Fields = { Title = "Item " .. index } })
	end
	revision += 1
	collection:SetVirtualPage(first, first * HEIGHT, records, revision)
	print("published", first, "to", first + PAGE - 1, "revision", collection.Revision)
end

scroller:GetPropertyChangedSignal("CanvasPosition"):Connect(publish)
publish()
task.wait(0.2)
scroller.CanvasPosition = Vector2.new(0, 5000 * HEIGHT)
task.wait(0.2)
print("canvas height", scroller.AbsoluteCanvasSize.Y, "of", COUNT * HEIGHT)
