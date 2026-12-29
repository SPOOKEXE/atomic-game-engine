--!strict
-- The player's half of Tornado.luau: which buttons and sliders the panel has. The camera follows your
-- character, as in any game.
local StormView = require((script :: any).StormView)

-- Metres from the player to the nearest tornado, and its number.
local function nearest(state: Instance): (number?, number)
	local camera = workspace.CurrentCamera :: Camera?
	local best: number?, which: number = nil, 1
	if camera == nil then
		return nil, 1
	end
	local here = camera.CFrame.Position
	for index = 1, 3 do
		local foot = state:GetAttribute(`Foot{index}`)
		if typeof(foot) == "Vector3" then
			local far = Vector3.new(foot.X - here.X, 0, foot.Z - here.Z).Magnitude
			if best == nil or far < best then
				best, which = far, index
			end
		end
	end
	return best, which
end

StormView.Start({
	Title = "Tornado",
	Figures = {
		{
			Label = "Distance",
			Read = function(state: Instance): string
				local far = nearest(state)
				return if far == nil then "none" else string.format("%4.0f m", far)
			end,
		},
		{
			Label = "Its wind",
			Read = function(state: Instance): string
				local far, which = nearest(state)
				local force = if far == nil then 0 else StormView.Number(state, `Force{which}`)
				return string.format("%3.0f m/s  %3.0f km/h", force, force * 3.6)
			end,
		},
		{ Label = "Wind here", Read = StormView.Wind.Read },
		{
			Label = "Torn off",
			Read = function(state: Instance): string
				return string.format("%4.0f pieces", StormView.Number(state, "Torn"))
			end,
		},
		{
			Label = "Lifted",
			Read = function(state: Instance): string
				return string.format("%d houses  %d trees", StormView.Number(state, "Lifted"), StormView.Number(state, "Pulled"))
			end,
		},
	},
	Sections = {
		{ Name = "Strength", Open = true, Rows = {
			{ Kind = "grid", Key = "Size", Columns = 3, Choices = { "EF0", "EF1", "EF2", "EF3", "EF4", "EF5", "Monster" } },
		} },
		{ Name = "Shape", Open = true, Rows = {
			{ Kind = "grid", Key = "Shape", Columns = 3, Choices = { "Cone", "Stovepipe", "Wedge", "Rope", "Snake", "Many whirls" } },
		} },
		{ Name = "Tornado", Open = true, Rows = {
			{ Kind = "grid", Key = "Do", Choices = { "New tornado", "Three at once", "Come to me", "Lift off" } },
			{ Kind = "slider", Key = "Pace", Label = "Travels at", Low = 0, High = 3, Write = function(value: number): string
				return string.format("%.1f x", value)
			end },
			{ Kind = "switch", Key = "Wander", Label = "Wanders" },
		} },
		{ Name = "Sky", Open = true, Rows = {
			{ Kind = "grid", Key = "Sky", Choices = { "Supercell", "Squall line", "Shelf cloud", "Dust storm" } },
			{ Kind = "slider", Key = "Hour", Label = "Time of day", Low = 0, High = 23.9, Write = function(value: number): string
				return string.format("%02d:%02d", math.floor(value), math.floor(value % 1 * 60))
			end },
			{ Kind = "slider", Key = "SetRain", Label = "Rain", Low = 0, High = 150, Write = function(value: number): string
				return string.format("%.0f mm/h", value)
			end },
			{ Kind = "slider", Key = "SetStrikes", Label = "Lightning", Low = 0, High = 40, Write = function(value: number): string
				return string.format("%.0f a minute", value)
			end },
		} },
		{ Name = "You", Open = true, Rows = {
			{ Kind = "switch", Key = "Blown", Label = "Wind moves you" },
			{ Kind = "switch", Key = "Pause", Label = "Hold still" },
		} },
	},
})
