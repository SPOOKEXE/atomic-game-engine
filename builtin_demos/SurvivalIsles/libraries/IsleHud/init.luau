--!strict
-- What a survivor sees over the picture: four bars, the things they carry, what a hand would do now, and the last
-- thing that happened.
--
--   local hud = IsleHud.New(playerGui, player)
--   hud.Offer("E   search the crate")
--   hud.Say("Found 2 Tin")
local RunService = game:GetService("RunService")

local Widgets = require((script.Parent :: any).DemoPanel)

local IsleHud = {}

export type Hud = { Offer: (text: string) -> (), Say: (text: string) -> (), Show: (on: boolean) -> () }

local NEEDS = {
	{ "Health", Color3.fromRGB(214, 84, 72) },
	{ "Food", Color3.fromRGB(214, 160, 82) },
	{ "Water", Color3.fromRGB(92, 158, 214) },
	{ "Warmth", Color3.fromRGB(214, 126, 62) },
} :: { { any } }
local THINGS = { "Axe", "Wood", "Tin", "Berries", "Bottle", "Matches", "Rope", "Cloth" }
-- Seconds a message stays.
local STAYS = 3.5

function IsleHud.New(playerGui: Instance, player: Player): Hud
	local screen = Instance.new("ScreenGui")
	screen.Name = "IsleHud"
	screen.ResetOnSpawn = false
	screen.Parent = playerGui

	local box = Instance.new("Frame")
	box.AnchorPoint = Vector2.new(0, 1)
	box.Position = UDim2.new(0, 12, 1, -12)
	box.Size = UDim2.fromOffset(236, 4 * 16 + 34)
	box.BackgroundColor3 = Widgets.BACK
	box.BackgroundTransparency = 0.35
	box.BorderSizePixel = 0
	box.Parent = screen
	local bars: { [string]: Frame } = {}
	for index, need in NEEDS do
		local y = 6 + (index - 1) * 16
		local name = Widgets.Label(box, need[1], 12, Widgets.MUTED)
		name.Position = UDim2.fromOffset(8, y)
		name.Size = UDim2.fromOffset(56, 14)
		local back = Instance.new("Frame")
		back.Position = UDim2.fromOffset(66, y + 5)
		back.Size = UDim2.new(1, -74, 0, 4)
		back.BackgroundColor3 = Widgets.LINE
		back.BorderSizePixel = 0
		back.Parent = box
		local bar = Instance.new("Frame")
		bar.Name = need[1]
		bar.Size = UDim2.fromScale(1, 1)
		bar.BackgroundColor3 = need[2]
		bar.BorderSizePixel = 0
		bar.Parent = back
		bars[need[1]] = bar
	end
	local carried = Widgets.Label(box, "", 12, Widgets.TEXT)
	carried.Name = "Carried"
	carried.Position = UDim2.fromOffset(8, 4 * 16 + 10)
	carried.Size = UDim2.new(1, -16, 0, 16)

	local function middle(name: string, y: number, colour: Color3): TextLabel
		local label = Widgets.Label(screen, "", 14, colour)
		label.Name = name
		label.AnchorPoint = Vector2.new(0.5, 1)
		label.Position = UDim2.new(0.5, 0, 1, y)
		label.Size = UDim2.fromOffset(420, 22)
		label.TextXAlignment = Enum.TextXAlignment.Center
		label.TextStrokeColor3 = Color3.new(0, 0, 0)
		label.TextStrokeTransparency = 0.45
		return label
	end
	local offer, message = middle("Offer", -86, Widgets.TEXT), middle("Message", -60, Widgets.ACCENT)
	local dot = Instance.new("Frame")
	dot.AnchorPoint = Vector2.new(0.5, 0.5)
	dot.Position = UDim2.fromScale(0.5, 0.5)
	dot.Size = UDim2.fromOffset(3, 3)
	dot.BackgroundColor3 = Widgets.TEXT
	dot.BackgroundTransparency = 0.35
	dot.BorderSizePixel = 0
	dot.Parent = screen

	local left, waited = 0, 1
	RunService.RenderStepped:Connect(function(passed: number)
		if left > 0 then
			left -= passed
			if left <= 0 then
				message.Text = ""
			end
		end
		waited += passed
		if waited < 0.2 then
			return
		end
		waited = 0
		for need, bar in bars do
			local value = player:GetAttribute(need)
			bar.Size = UDim2.fromScale(if type(value) == "number" then value / 100 else 0, 1)
		end
		local list = {}
		for _, thing in THINGS do
			local count = player:GetAttribute(thing)
			if type(count) == "number" and count > 0 then
				table.insert(list, if thing == "Axe" then thing else `{thing} {count}`)
			end
		end
		-- As wide as what is carried, so that a long list is not cut.
		carried.Text = if #list > 0 then table.concat(list, "  ") else "Nothing carried"
		box.Size = UDim2.fromOffset(math.max(236, #carried.Text * 6.6 + 16), 4 * 16 + 34)
	end)
	return {
		Offer = function(text: string)
			offer.Text = text
		end,
		Say = function(text: string)
			message.Text = text
			left = STAYS
		end,
		Show = function(on: boolean)
			screen.Enabled = on
		end,
	}
end

return IsleHud
