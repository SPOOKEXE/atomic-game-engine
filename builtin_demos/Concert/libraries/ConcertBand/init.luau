--!native
--!strict
-- The band: a singer, two guitars, a bass, the drummer on the tank and a hooded choir. `Body` is a skeleton with skin
-- and clothes, `Kit` what they play on, `Moves` how they move, and all of it follows the song sheet.

local Body = require(script.Body)
local Dress = require(script.Dress)
local Kit = require(script.Kit)
local Moves = require(script.Moves)
local Lights = require(script.Parent.ConcertLights)
local Places = require(script.Parent.ConcertShow.Places)
local Sheet = require(script.Parent.ConcertShow.Sheet)
local Types = require(script.Parent.ConcertShow.Types)
local Walk = require(script.Parent.ConcertShow.Walk)

local Band = {}

local song: Sheet.Song
local singer: Body.Body, drummer: Body.Body
local players: { Moves.Player } = {}
local choir: { { Body: Body.Body, Home: CFrame } } = {}
local microphone: Kit.Thing
local sticks: { Kit.Thing } = {}
local hands: Moves.Hands

local V = Vector3.new

-- A band over the left shoulder, from the neck side of the guitar round the back to its other end, in the space of the
-- breast.
local function strap(who: string, body: Body.Body, parent: Instance): Kit.Thing
	body:Solve()
	local breast = body.Frames[Body.Slot.spine_03]
	local guitar = Moves.Hung(body, who)
	local top = body.Frames[Body.Slot.clavicle_l].Position
	local shoulder = top + V(0.075, 0.085, -0.03)
	local front = guitar:PointToWorldSpace(V(0.16, 0.05, -0.01))
	local back = guitar:PointToWorldSpace(V(-0.33, 0.12, -0.02))
	local points = {
		front,
		front:Lerp(shoulder, 0.45) + V(0.0, 0, 0.055),
		shoulder + V(0.0, -0.10, 0.125),
		shoulder + V(0, 0.0, 0.06),
		shoulder + V(0, 0.012, 0),
		shoulder + V(-0.02, -0.03, -0.075),
		shoulder + V(-0.10, -0.20, -0.125),
		V(-0.10, top.Y - 0.38, top.Z - 0.155),
		V(-0.19, back.Y + 0.06, -0.06),
		back,
	}
	local outs = { V(0, 0.2, 1), V(0, 0.2, 1), V(0, 0.4, 1), V(0, 1, 0.5), V(0, 1, -0.2), V(0, 0.7, -1), V(0, 0.2, -1), V(-0.2, 0, -1), V(-1, 0, -0.5), V(-1, 0, 0.4) }
	local own = {}
	for index, point in points do
		own[index] = breast:PointToObjectSpace(point)
	end
	return Kit.Strap(who, own, outs, parent)
end

function Band.Build(stage: Types.Stage)
	song = stage.Song
	Dress.Make()
	Kit.Make()
	local root = Instance.new("Folder")
	root.Name = "Band"
	root.Parent = stage.Root
	singer = Body.new("singer", Dress.For("singer"), root)
	stage.Pause()
	microphone = Kit.Microphone(root)
	for index, who in { "axel", "vera", "tor" } do
		local body = Body.new(who, Dress.For(who), root)
		table.insert(players, { Body = body, Guitar = Kit.Guitar(who, root), Strap = strap(who, body, root), Who = who, Seed = 10 + index * 7 })
		stage.Pause()
	end
	drummer = Body.new("dago", Dress.For("dago"), root)
	Kit.MakeDrums(CFrame.new(Places.Drums), root)
	sticks = { Kit.Stick("StickL", root), Kit.Stick("StickR", root) }
	hands = Moves.Share(song)
	stage.Pause()
	for index = 1, 8 do
		local who = if index % 2 == 0 then "nun" else "monk"
		local side = if index <= 4 then -1 else 1
		local x = side * (4.6 + ((index - 1) % 4) * 1.5)
		local body = Body.new(who, Dress.For(who), root)
		table.insert(choir, { Body = body, Home = CFrame.new(x, Places.Deck + Places.Choir, -10.75) * CFrame.Angles(0, math.rad(x * -1.2), 0) })
		stage.Pause()
	end
end

-- Where the tip of somebody's hair would hang if it followed the head a moment later.
local before: { [string]: { At: Vector3, Clock: number } } = {}
local function follow(who: string, body: Body.Body, clock: number)
	local tip = body:At("head"):PointToWorldSpace(V(0, -0.35, -0.12))
	local last = before[who]
	if last == nil or math.abs(clock - last.Clock) > 0.2 then
		last = { At = tip, Clock = clock }
		before[who] = last
	end
	last.At = last.At:Lerp(tip, 1 - math.exp(-(clock - last.Clock) * 9))
	last.Clock = clock
	Moves.Hang(who, body, last.At, body.Rest[Body.Slot.head].Y + 0.16)
end

function Band.Step(clock: number, _: CFrame, now: Sheet.Now)
	Moves.Singer(singer, microphone, song, now)
	for _, player in players do
		Moves.Guitarist(player, song, now)
		follow(player.Who, player.Body, clock)
	end
	Moves.Drummer(drummer, sticks, hands, song, now)
	follow("dago", drummer, clock)
	follow("singer", singer, clock)
	local kind = now.Section.Kind
	local lifted = if kind == "Chorus" or kind == "Finale" then 1 elseif kind == "Outro" then 1 else 0
	-- They lift their arms over the first bar, and lower them over the last.
	local ease = math.clamp(math.min(now.In * 1.5, now.Left * 1.5), 0, 1)
	for index, monk in choir do
		Moves.Monk(monk.Body, index, monk.Home, song, now, lifted * ease * ease * (3 - 2 * ease))
	end
	local soloist, lit = Walk.Soloist(now), singer
	for _, player in players do
		if player.Who == soloist then
			lit = player.Body
		end
	end
	Lights.Follow(lit:At("spine_03").Position)
end

return Band
