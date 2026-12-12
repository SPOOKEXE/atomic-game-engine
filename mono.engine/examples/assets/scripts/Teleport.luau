--!strict
-- `TeleportService` between two places: one player alone, a party together, a
-- party to a server of its own, and a client that has to ask.
--
-- One script in both places; it reads `game.PlaceId` to know which it is. Run
-- it on servers with several clients:
--
--     scripts/demos/run-teleport.sh 3
--
-- or in Studio: tick the two "Teleport" rows under Preferences > Default
-- worlds, start a new game, Play with more than one client.
--
-- The lobby has three pads:
--
--   Solo     sends whoever steps on it, at once.          TeleportAsync
--   Party    counts down, then sends everybody on it.     TeleportPartyAsync
--   Private  the same, to a new server only they reach.   TeleportOptions
--
-- The client half (`client/DemoCameras/Teleport.client.luau`) has a button that
-- asks this server for a teleport. `TeleportRequested` below is the policy that
-- answers it. The arena lists who arrived, with whom and from where, and its
-- one pad sends everybody on it back together.

local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local TeleportService = game:GetService("TeleportService")

local ARENA = "TeleportArena"
local LOBBY = "TeleportLobby"
local IS_ARENA = game.PlaceId == ARENA

-- Seconds a party pad waits for more people, counted from the first.
local PARTY_SECONDS = 5
-- A request sooner than this after the same player's last one is refused.
local REQUEST_SECONDS = 2

local WHITE = Color3.fromRGB(255, 255, 255)
local FLOOR = if IS_ARENA then Color3.fromRGB(70, 34, 30) else Color3.fromRGB(30, 44, 66)

local function block(name: string, size: Vector3, at: CFrame, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = at
	part.Color = colour
	part.Anchored = true
	part.Parent = workspace
	return part
end

-- A standing board with white words on the side the spawn faces.
local function board(name: string, at: Vector3, size: Vector3, words: string): TextLabel
	local sign = block(name, size, CFrame.new(at), Color3.fromRGB(0, 0, 0))
	-- The words stand just off the board, so the two surfaces never flicker.
	local front = block(`{name}Front`, size, CFrame.new(at + Vector3.new(0, 0, 0.2)), Color3.fromRGB(0, 0, 0))
	front.Transparency = 1
	front.CanCollide = false
	local surface = Instance.new("SurfaceGui")
	surface.Adornee = front
	surface.Face = Enum.NormalId.Back
	surface.SizingMode = Enum.SurfaceSizingMode.PixelsPerStud
	surface.PixelsPerStud = 16
	surface.Parent = front
	local label = Instance.new("TextLabel")
	label.Name = "Words"
	label.Size = UDim2.new(1, 0, 1, 0)
	label.BackgroundTransparency = 1
	label.TextColor3 = WHITE
	label.TextSize = 36
	label.Text = words
	label.Parent = surface
	return label
end

block("Floor", Vector3.new(120, 2, 120), CFrame.new(0, -1, 0), FLOOR)
local spawnPad = Instance.new("SpawnLocation")
spawnPad.Name = "Entrance"
spawnPad.Size = Vector3.new(14, 0.4, 14)
spawnPad.CFrame = CFrame.new(0, 0.2, 24)
spawnPad.Color = Color3.fromRGB(90, 90, 100)
spawnPad.Anchored = true
spawnPad.Parent = workspace

type Pad = {
	Part: Part,
	Sign: TextLabel,
	Title: string,
	-- Seconds to gather a party, or 0 to send each player as they step on.
	Gather: number,
	-- When the party leaves, while somebody is waiting.
	LeavesAt: number?,
	-- Until when its sign says the last group was refused.
	RefusedUntil: number?,
	Send: ({ Instance }) -> (),
}
local pads: { Pad } = {}

local function pad(title: string, x: number, colour: Color3, gather: number, send: ({ Instance }) -> ())
	local part = block(`{title}Pad`, Vector3.new(14, 0.4, 14), CFrame.new(x, 0.2, -12), colour)
	local sign = board(`{title}Sign`, Vector3.new(x, 7, -22), Vector3.new(14, 5, 0.4), title)
	table.insert(pads, { Part = part, Sign = sign, Title = title, Gather = gather, Send = send })
end

-- Where the arena's pad goes: the place these players came from.
local function homeOf(player: Instance): string
	local source = (player :: Player):GetJoinData().SourcePlaceId
	return if source then source else LOBBY
end

if IS_ARENA then
	pad("Back", 0, Color3.fromRGB(40, 110, 220), PARTY_SECONDS, function(party)
		TeleportService:TeleportPartyAsync(homeOf(party[1]), party, { From = "the arena" })
	end)
else
	pad("Solo", -22, Color3.fromRGB(40, 110, 220), 0, function(party)
		local options = Instance.new("TeleportOptions")
		options:SetTeleportData({ From = "the solo pad" })
		TeleportService:TeleportAsync(ARENA, party, options)
	end)
	pad("Party", 0, Color3.fromRGB(40, 160, 90), PARTY_SECONDS, function(party)
		TeleportService:TeleportPartyAsync(ARENA, party, { From = "the party pad" })
	end)
	pad("Private", 22, Color3.fromRGB(150, 70, 200), PARTY_SECONDS, function(party)
		local options = Instance.new("TeleportOptions")
		options.ShouldReserveServer = true
		options:SetTeleportData({ From = "the private pad" })
		local result = TeleportService:TeleportAsync(ARENA, party, options)
		print(`teleport demo: reserved server {result.PrivateServerId}`)
	end)
end

-- --- the authority ------------------------------------------------------------

if not RunService:IsServer() then
	return
end

-- Who is on the way out, so a pad does not send them again while they leave.
local leaving: { [Instance]: boolean } = {}

-- A refusal leaves the group where it was, and the pad shut for a moment.
local function send(from: Pad, party: { Instance })
	local sent, why = pcall(from.Send, party)
	if sent then
		for _, player in party do
			leaving[player] = true
		end
		return
	end
	warn(`teleport demo: {from.Title}: {why}`)
	from.Sign.Text = `{from.Title}\nrefused`
	from.RefusedUntil = time() + 2
end

local function standingOn(part: Part): { Instance }
	local found: { Instance } = {}
	for _, player in Players:GetPlayers() do
		local character = (player :: Player).Character
		local root = if character then character:FindFirstChild("HumanoidRootPart") :: BasePart? else nil
		if root and not leaving[player] then
			local gap = root.Position - part.Position
			if math.abs(gap.X) < part.Size.X / 2 and math.abs(gap.Z) < part.Size.Z / 2 and gap.Y < 12 then
				table.insert(found, player)
			end
		end
	end
	return found
end

local function update(row: Pad)
	if row.RefusedUntil and time() < row.RefusedUntil then
		return
	end
	local party = standingOn(row.Part)
	if row.Gather == 0 then
		for _, player in party do
			send(row, { player })
		end
		return
	end
	if #party == 0 then
		row.LeavesAt = nil
		row.Sign.Text = row.Title
		return
	end
	local leavesAt = row.LeavesAt or time() + row.Gather
	row.LeavesAt = leavesAt
	local left = math.ceil(leavesAt - time())
	if left > 0 then
		row.Sign.Text = `{row.Title}\n{#party} leaving in {left}`
		return
	end
	row.LeavesAt = nil
	send(row, party)
end

RunService.Heartbeat:Connect(function()
	for _, row in pads do
		update(row)
	end
end)

TeleportService.TeleportInitFailed:Connect(function(player, result, message, place)
	print(`teleport demo: {player.Name} could not go to {place}: {result.Name}: {message}`)
	leaving[player] = nil
end)
Players.PlayerRemoving:Connect(function(player)
	leaving[player] = nil
end)

-- **The policy.** A client may ask for anything, so the answer names what it
-- may have: the arena, for itself, and not too often. Everything else is
-- refused with a reason the client can show.
local lastRequest: { [Instance]: number } = {}
TeleportService.TeleportRequested = function(request): { Decision: Enum.TeleportRequestDecision, Message: string? }
	local now = time()
	local last = lastRequest[request.Player]
	lastRequest[request.Player] = now
	if last and now - last < REQUEST_SECONDS then
		return { Decision = Enum.TeleportRequestDecision.Denied, Message = "too soon after the last request" }
	end
	if IS_ARENA or request.Place ~= ARENA then
		return { Decision = Enum.TeleportRequestDecision.Denied, Message = `no way from here to {request.Place}` }
	end
	return { Decision = Enum.TeleportRequestDecision.Processed }
end
Players.PlayerRemoving:Connect(function(player)
	lastRequest[player] = nil
end)

-- --- who is here ---------------------------------------------------------------

local private = game.PrivateServerId ~= ""
local title = if IS_ARENA then (if private then "Private arena" else "Arena") else "Lobby"
local roster = board("Roster", Vector3.new(0, 16, -40), Vector3.new(44, 14, 0.4), title)

local function refresh()
	local lines = { if private then `{title} {string.sub(game.PrivateServerId, 1, 8)}` else title }
	for _, player in Players:GetPlayers() do
		local join = (player :: Player):GetJoinData()
		local line = player.Name
		if join.Members then
			local data = join.TeleportData
			local from = if type(data) == "table" and data.From then data.From else join.SourcePlaceId
			line ..= if #join.Members > 1 then ` with {#join.Members - 1} more` else " alone"
			line ..= ` from {from}`
		end
		table.insert(lines, line)
	end
	roster.Text = table.concat(lines, "\n")
end

Players.PlayerAdded:Connect(function(player)
	refresh()
	local members = (player :: Player):GetJoinData().Members
	print(`teleport demo: {player.Name} is in {game.JobId}{if members then `, party of {#members}` else ""}`)
end)
Players.PlayerRemoving:Connect(function()
	task.defer(refresh)
end)
refresh()
