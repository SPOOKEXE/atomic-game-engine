--!native
--!strict
-- How each of the band moves at a second of the song. A pose depends on the clock alone, so the song can be stopped and
-- searched. Beats bring heads and knees, strokes the right hands, the words the singer's mouth, and every single drum
-- stroke of the sheet a stick.

local Body = require(script.Parent.Body)
local Kit = require(script.Parent.Kit)
local Dress = require(script.Parent.Dress)
local Places = require(script.Parent.Parent.ConcertShow.Places)
local Sheet = require(script.Parent.Parent.ConcertShow.Sheet)

local Moves = {}

type Body = Body.Body
type Now = Sheet.Now
type Song = Sheet.Song

local V = Vector3.new
local chance = Body.Chance

local function mix(a: number, b: number, t: number): number
	return a + (b - a) * t
end
local function ease(t: number): number
	t = math.clamp(t, 0, 1)
	return t * t * (3 - 2 * t)
end
-- Down fast on the beat and up slowly after it, from 0 to 1.
local function nod(beat: number): number
	local phase = beat - math.floor(beat)
	return if phase < 0.22 then ease(1 - phase / 0.22) * 0.35 + 0.65 * (1 - ease(phase / 0.22)) else ease((phase - 0.45) / 0.55)
end
local function drift(clock: number, pace: number, seed: number): number
	return 0.6 * math.sin(clock * pace + seed) + 0.4 * math.sin(clock * pace * 1.618 + seed * 2.7)
end

-- How wild each kind of section is: heads, and how much they walk.
local WILD: { [string]: number } = { Intro = 0, Riff = 1, Verse = 0.35, Build = 0.3, Chorus = 0.55, Solo = 0.5, Break = 0.05, Finale = 0.75, Outro = 0.4 }

-- Where one stands at a second: a place of their own for every four bars, and the way there in the first bar.
local function spot(who: number, home: Vector3, wander: number, song: Song, clock: number): Vector3
	local block = (clock - song.First) / (song.Bar * 4)
	local index = math.floor(block)
	local function place(k: number): Vector3
		if k <= 0 then
			return home
		end
		return home + V((chance(who, k, 1) - 0.5) * 2 * wander, 0, (chance(who, k, 2) - 0.6) * wander * 0.35)
	end
	return place(index - 1):Lerp(place(index), ease((block - index) * 3.2))
end

-- The feet stand on the deck and step on beats, each on every other, to where the body goes.
type Stance = { Root: CFrame, FeetL: Vector3, FeetR: Vector3, HeelL: number, HeelR: number }
local function stand(who: number, home: Vector3, turn: number, wander: number, wide: number, song: Song, clock: number): Stance
	local at = spot(who, home, wander, song, clock)
	local facing = CFrame.Angles(0, math.rad(turn), 0)
	local beat = (clock - song.First) / song.Beat
	local function foot(side: number, first: number): (Vector3, number)
		local step = (beat - first) / 2
		local index = math.floor(step)
		local part = math.clamp((step - index) * 2, 0, 1)
		local function planted(k: number): Vector3
			local when = song.First + (k * 2 + first + 1) * song.Beat
			return spot(who, home, wander, song, when) + facing:VectorToWorldSpace(V(side * wide, 0, if side > 0 then 0.10 else -0.06))
		end
		local from, to = planted(index - 1), planted(index)
		local far = (to - from).Magnitude
		local lift = math.min(far * 0.35, 0.14) * math.sin(part * math.pi)
		return from:Lerp(to, ease(part)) + V(0, lift, 0), math.min(far, 0.5) * math.sin(part * math.pi)
	end
	local root = CFrame.new(at) * facing
	local l, heelL = foot(1, 0)
	local r, heelR = foot(-1, 1)
	return { Root = root, FeetL = root:PointToObjectSpace(l), FeetR = root:PointToObjectSpace(r), HeelL = heelL, HeelR = heelR }
end

-- What the head did a little earlier, for hair that comes after it.
local function hang(who: string, body: Body, before: Vector3, tall: number)
	local tip = body:At("head"):PointToWorldSpace(V(0, -0.35, -0.12))
	local swing = (before - tip) * 0.55
	if swing.Magnitude > 0.32 then
		swing = swing.Unit * 0.32
	end
	Dress.Swing(who, swing, tall)
end

-- The back and the head of somebody who throws their hair. `amount` is how much.
local function bang(body: Body, clock: number, beat: number, amount: number, seed: number)
	local down = nod(beat) * amount
	body:Turn("spine_01", CFrame.Angles(0.04 + 0.10 * down, 0.05 * drift(clock, 0.7, seed), 0.03 * drift(clock, 0.9, seed)))
	body:Turn("spine_02", CFrame.Angles(0.02 + 0.13 * down, 0.03 * drift(clock, 0.6, seed + 1), 0))
	body:Turn("spine_03", CFrame.Angles(0.02 + 0.15 * down, 0, 0))
	body:Turn("neck_01", CFrame.Angles(-0.04 + 0.34 * down, 0.14 * drift(clock, 0.5, seed + 2) * (1 - amount), 0))
	body:Turn("head", CFrame.Angles(-0.05 + 0.42 * down, 0.20 * drift(clock, 0.43, seed + 3) * (1 - amount), 0.05 * drift(clock, 0.8, seed)))
end

export type Player = { Body: Body, Guitar: Kit.Thing, Strap: Kit.Thing, Who: string, Seed: number }

-- Where the guitar hangs in the space of the back's lowest joint, for a body as tall as it is.
local function hung(body: Body, who: string): CFrame
	local waist = body.Frames[Body.Slot.spine_01]
	local lift = if who == "tor" then -0.08 else 0
	return waist * CFrame.new(-0.03, 0.02 + lift, if who == "vera" then 0.165 else 0.185) * CFrame.Angles(0, math.rad(-9), math.rad(if who == "tor" then 24 else 19)) * CFrame.Angles(math.rad(-7), 0, 0)
end
Moves.Hung = hung

function Moves.Guitarist(player: Player, song: Song, now: Now)
	local body, who, seed = player.Body, player.Who, player.Seed
	local clock, beat = now.Clock, now.Beat
	local place = Places.Band[who]
	local kind = now.Section.Kind
	local mine = kind == "Solo" and ((who == "axel" and now.In < now.Section.Bars / 2) or (who == "vera" and now.In >= now.Section.Bars / 2))
	local amount = if mine then 0.10 else WILD[kind]
	-- Heads go with the half beat time in the parts that stamp.
	local count = if kind == "Riff" or kind == "Finale" then beat else beat / 2
	local home = place.At
	if mine then
		-- The one who plays the solo comes to the edge.
		home += V(if who == "axel" then 1.6 else -1.6, 0, 1.0) * ease(math.min(now.In % (now.Section.Bars / 2), now.Section.Bars / 2 - now.In % (now.Section.Bars / 2)) * 1.4)
	end
	local stance = stand(seed, home, place.Turn, if kind == "Break" then 0.2 else 0.9, 0.27, song, clock)
	body.Place = stance.Root
	local dip = nod(count) * amount
	local lean = if mine then -0.18 else 0
	body.Hips = V(0.03 * drift(clock, 0.8, seed), -0.075 - 0.05 * dip - 0.02 * now.Kick, -0.02)
	body.Turns[2] = CFrame.Angles(lean * 0.4, 0.05 * drift(clock, 0.6, seed), 0)
	bang(body, clock, count, amount, seed)
	if mine then
		-- Face to the sky, back bent.
		body:Turn("spine_02", CFrame.Angles(-0.13, 0, 0))
		body:Turn("spine_03", CFrame.Angles(-0.12, 0, 0))
		body:Turn("head", CFrame.Angles(-0.20 + 0.10 * drift(clock, 1.3, seed), 0.25, 0.10))
	elseif kind == "Verse" or kind == "Break" then
		-- They look at their hands now and then.
		local down = ease(drift(clock, 0.4, seed) * 2)
		body:Turn("head", CFrame.Angles(0.28 * down + 0.2 * dip, 0.35 * down, 0))
	end

	-- What the left hand holds: a fret for every bar, and quick runs in a solo.
	local reach = Kit.Neck[who]
	local fret: number
	if mine or (kind == "Riff" and who ~= "tor") then
		local step = math.floor(beat * 2)
		fret = mix(0.42, 0.72, chance(seed, step // 4, 4)) + 0.05 * (chance(seed, step, 5) - 0.5)
	else
		fret = mix(0.55, 0.88, chance(seed, math.floor(now.Bar / 1), 6))
	end
	body:Curl("l", 0.62 + 0.22 * math.sin(beat * math.pi * 2 + seed) * (if mine then 1 else 0.3))
	body:Curl("r", 1.05, 0.95)
	body:Solve()
	local guitar = hung(body, who)
	Kit.Place(player.Guitar, body.Place * guitar)
	Kit.Place(player.Strap, body.Place * body.Frames[Body.Slot.spine_03])

	-- The left hand comes from below and closes over the strings.
	local grip = guitar:PointToWorldSpace(V(reach * fret, -0.062, 0.0))
	local along, up, out = guitar.XVector, guitar.YVector, guitar.ZVector
	body:Reach("ArmL", grip - (out * 0.045) - along * 0.02, V(0.55, -0.8, -0.35), Body.Basis((out * 0.75 + up * 0.62 - along * 0.18).Unit, (up * 0.7 - out * 0.7).Unit))
	-- The right hand strikes: down on one stroke, up on the next, still when nothing sounds.
	local stroke = Sheet.Last(song.Strokes, clock)
	local since = if stroke > 0 then clock - song.Strokes[stroke] else 9
	local side = if stroke % 2 == 0 then 1 else -1
	local swing = side * (1 - 2 * ease(since / 0.10)) * math.exp(-since * 1.5)
	local pick = guitar:PointToWorldSpace(V(-0.015, 0.05 + 0.034 * swing, 0.075))
	if kind == "Break" and who ~= "vera" then
		-- Nothing to play here: the hand rests on the body, or claps over the head.
		pick = guitar:PointToWorldSpace(V(-0.10, 0.10, 0.07))
	end
	body:Reach("ArmR", pick - along * 0.075 + up * 0.05, V(-0.8, -0.35, -0.5), Body.Basis((along * 0.80 - up * 0.58 - out * 0.12).Unit, (-out * 0.95 - up * 0.2).Unit))
	body:Foot("l", stance.FeetL, 0.30, stance.HeelL)
	body:Foot("r", stance.FeetR, 0.35, stance.HeelR)
	body:Show()
end

-- The singer walks along the edge, sings into what the right hand holds, and does with the left what the words want.
type Gesture = { Target: Vector3, Fingers: Vector3, Palm: Vector3, Curl: number }
local GESTURES: { [string]: Gesture } = {
	Fist = { Target = V(0.42, 2.10, 0.20), Fingers = V(-0.1, 1, 0.1), Palm = V(-0.6, 0, 0.8), Curl = 1.45 },
	Open = { Target = V(0.78, 1.62, 0.34), Fingers = V(0.75, 0.45, 0.45), Palm = V(-0.1, 0.8, 0.6), Curl = 0.15 },
	Point = { Target = V(0.30, 1.62, 0.66), Fingers = V(0.15, 0.15, 1), Palm = V(0, -1, 0.2), Curl = 1.3 },
	Low = { Target = V(0.52, 1.12, 0.38), Fingers = V(0.2, -0.25, 0.9), Palm = V(-0.6, 0.6, 0.3), Curl = 0.5 },
	Heart = { Target = V(0.02, 1.38, 0.24), Fingers = V(-0.95, 0.2, 0.1), Palm = V(0.1, 0, -1), Curl = 0.3 },
	High = { Target = V(0.62, 2.0, 0.30), Fingers = V(0.35, 0.95, 0.1), Palm = V(-0.3, 0.1, 0.95), Curl = 0.12 },
}
local WORDS: { [string]: { string } } = {
	Intro = { "Low" },
	Riff = { "Fist", "High", "Fist", "Point" },
	Verse = { "Low", "Point", "Low", "Open", "Heart", "Low" },
	Build = { "Fist", "Point", "Fist", "High" },
	Chorus = { "Fist", "Open", "High", "Fist", "Point" },
	Solo = { "Low", "Point", "High", "Low" },
	Break = { "Heart", "Low", "Open", "High" },
	Finale = { "Fist", "High", "Open", "Fist" },
	Outro = { "High", "Fist", "High" },
}

-- The shapes of the mouth for the sounds of the sheet, as the weights of the face: open, round and wide.
local MOUTH: { [string]: { number } } = {
	["-"] = { 0.12, 0, 0.05 },
	["ə"] = { 0.55, 0.1, 0.1 }, ["ɐ"] = { 0.8, 0, 0.2 }, ["ʌ"] = { 0.85, 0, 0.15 }, ["ɑ"] = { 1, 0, 0.1 }, ["æ"] = { 0.95, 0, 0.5 },
	["ɪ"] = { 0.35, 0, 0.7 }, ["i"] = { 0.28, 0, 1 }, ["ᵻ"] = { 0.35, 0, 0.6 }, ["ɛ"] = { 0.65, 0, 0.55 }, ["ɜ"] = { 0.5, 0.45, 0 }, ["ᵊ"] = { 0.25, 0, 0.1 },
	["ɔ"] = { 0.9, 0.55, 0 }, ["O"] = { 0.7, 0.85, 0 }, ["W"] = { 0.8, 0.6, 0 }, ["u"] = { 0.3, 1, 0 }, ["ʊ"] = { 0.4, 0.8, 0 }, ["Q"] = { 0.7, 0.8, 0 },
	["A"] = { 0.6, 0, 0.7 }, ["I"] = { 0.95, 0, 0.45 }, ["Y"] = { 0.7, 0.7, 0.1 },
}
local LEAD = { Lead = true, All = true }

function Moves.Singer(body: Body, microphone: Kit.Thing, song: Song, now: Now)
	local clock, beat, kind = now.Clock, now.Beat, now.Section.Kind
	local place = Places.Band.singer
	local line, sound = Sheet.Sings(song, clock, LEAD)
	-- Without a sheet of words the loudness of the voice moves the mouth.
	local voiced = #song.Lines == 0 and now.Voice > 0.35 and (kind == "Verse" or kind == "Chorus" or kind == "Finale" or kind == "Build")
	local sings = line ~= nil or voiced
	local stance = stand(1, place.At, 0, if kind == "Verse" or kind == "Break" then 1.6 elseif kind == "Intro" then 0 else 3.0, 0.24, song, clock)
	body.Place = stance.Root
	local amount = if sings then 0.10 else WILD[kind] * 0.55
	local count = if kind == "Riff" or kind == "Finale" then beat else beat / 2
	body.Hips = V(0.04 * drift(clock, 0.9, 2), -0.05 - 0.04 * nod(beat) * (0.3 + amount) - 0.01 * now.Kick, 0)
	body.Turns[2] = CFrame.Angles(0, 0.12 * drift(clock, 0.5, 4), 0)
	bang(body, clock, count, amount, 3)
	if sings then
		-- Into the long notes with the whole back.
		local push = 0.5 + 0.5 * now.Voice
		body:Turn("spine_03", CFrame.Angles(0.02 - 0.10 * push, 0.10 * drift(clock, 0.7, 5), 0))
		body:Turn("head", CFrame.Angles(-0.12 * push + 0.05, 0.22 * drift(clock, 0.6, 6), 0.05 * drift(clock, 0.9, 7)))
	elseif kind == "Intro" then
		-- The head is bowed until it begins.
		local bowed = ease(now.Left / 0.8)
		body:Turn("neck_01", CFrame.Angles(0.28 * bowed, 0, 0))
		body:Turn("head", CFrame.Angles(0.30 * bowed, 0, 0))
	end

	-- A gesture for two bars, and the next grows out of it.
	local list = WORDS[kind]
	local block = now.In / 2
	local index = math.floor(block)
	local one = GESTURES[list[(index - 1) % #list + 1]]
	local two = GESTURES[list[index % #list + 1]]
	if index == 0 then
		one = GESTURES.Low
	end
	local t = ease((block - index) * 4.5)
	local pump = (if two == GESTURES.Fist or two == GESTURES.High then 0.10 else 0.03) * nod(beat) * -1
	body:Curl("l", mix(one.Curl, two.Curl, t), if two == GESTURES.Point then 0.1 else nil)
	body:Curl("r", 1.18)
	body:Solve()
	local tall = body.Rest[Body.Slot.head].Y / 1.7328
	local left = one.Target:Lerp(two.Target, t) * tall + V(0.02 * drift(clock, 1.3, 8), pump + 0.02 * drift(clock, 1.1, 9), 0)
	body:Reach("ArmL", left, V(0.7, -0.6, -0.3), Body.Basis(one.Fingers:Lerp(two.Fingers, t), one.Palm:Lerp(two.Palm, t)))

	-- The microphone is before the mouth while there are words, and comes down between.
	local soon = Sheet.Sings(song, clock + 0.35, LEAD) ~= nil or Sheet.Sings(song, clock - 0.25, LEAD) ~= nil or sings
	local head = body.Frames[Body.Slot.head]
	local mouth = head:PointToWorldSpace(V(0, 0.008, 0.125))
	local rest = head:PointToWorldSpace(V(-0.10, -0.32, 0.24))
	local at = if soon then mouth else mouth:Lerp(rest, 0.85)
	local handle = head:VectorToWorldSpace(V(-0.42, -0.62, 0.66)).Unit
	-- The handle runs along the -Y of the microphone, away from the mouth.
	local x = handle:Cross(Vector3.zAxis).Unit
	local held = CFrame.fromMatrix(at, x, -handle, x:Cross(-handle))
	Kit.Place(microphone, body.Place * held)
	local palm = at + handle * 0.115
	body:Reach("ArmR", palm + V(-0.075, -0.035, -0.02), V(-0.75, -0.6, 0.05), Body.Basis((V(0.35, 0.35, 0.85)).Unit, (V(0.85, 0.1, -0.35)).Unit))
	body:Foot("l", stance.FeetL, 0.25, stance.HeelL)
	body:Foot("r", stance.FeetR, 0.35, stance.HeelR)

	-- The face.
	local face = body.Pieces.Face
	if face then
		local open: number, round: number, wide: number = 0, 0, 0
		if line then
			-- From the sound before to this one, in a twentieth of a second.
			local step = Sheet.Last(line.At, clock + 0.04)
			local a: { number } = MOUTH[if step > 1 then line.List[step - 1] else "-"] or MOUTH["ə"]
			local b: { number } = MOUTH[sound] or MOUTH["ə"]
			local part = if step > 0 then ease((clock + 0.04 - line.At[step]) / 0.06) else 0
			local loud = 0.75 + 0.45 * now.Voice
			open, round, wide = mix(a[1], b[1], part) * loud, mix(a[2], b[2], part), mix(a[3], b[3], part)
		elseif voiced then
			open = 0.35 + 0.65 * now.Voice
		end
		local blink = math.max(0, 1 - math.abs((clock * 0.31 + 0.2 * math.sin(clock * 0.7)) % 1 - 0.5) * 60)
		face:SetMorphWeight("open", math.clamp(open, 0, 1))
		face:SetMorphWeight("round", math.clamp(round, 0, 1))
		face:SetMorphWeight("wide", math.clamp((wide :: number) * 0.7, 0, 1))
		face:SetMorphWeight("blink", blink)
		face:SetMorphWeight("frown", if sings then 0.35 + 0.45 * now.Voice else 0.35)
		face:SetMorphWeight("raise", if sings and open > 0.8 then 0.35 else 0.05)
	end
	body:Show()
end

-- The strokes of each hand of the drummer, in the order they come.
type Stroke = { At: number, Drum: string }
export type Hands = { L: { Stroke }, R: { Stroke }, LT: { number }, RT: { number } }

function Moves.Share(song: Song): Hands
	local hands: Hands = { L = {}, R = {}, LT = {}, RT = {} }
	local drums = song.Drums
	local function give(list: { Stroke }, at: number, drum: string)
		table.insert(list, { At = at, Drum = drum })
	end
	for _, at in drums.Snare or {} do
		give(hands.L, at, "Snare")
	end
	for index, at in drums.Tom or {} do
		give(if index % 2 == 0 then hands.L else hands.R, at, if index % 4 < 2 then "Tom" else "Tom2")
	end
	for _, at in drums.Floor or {} do
		give(hands.R, at, "Floor")
	end
	for index, at in drums.Crash or {} do
		give(hands.R, at, "Crash2")
		if index % 2 == 0 then
			give(hands.L, at, "Crash")
		end
	end
	for _, at in drums.Ride or {} do
		give(hands.R, at, "Ride")
	end
	for _, at in drums.Hat or {} do
		give(hands.R, at, "Hat")
	end
	-- A sheet that was made by ear has no hat, and the right hand must not hang still: it keeps the beat.
	if drums.Hat == nil and drums.Ride == nil then
		for beat = 0, math.floor((song.Seconds - song.First) / song.Beat * 2) do
			local at = song.First + beat * song.Beat / 2
			give(hands.R, at, if Sheet.SectionAt(song, at).Kind == "Verse" then "Hat" else "Ride")
		end
	end
	for _, side in { "L", "R" } do
		local list: { Stroke } = (hands :: any)[side]
		-- Where two fall together, the one that was given first keeps the hand.
		local order: { [Stroke]: number } = {}
		for index, stroke in list do
			order[stroke] = index
		end
		table.sort(list, function(a: Stroke, b: Stroke): boolean
			return a.At < b.At or (a.At == b.At and order[a] < order[b])
		end)
		local kept: { Stroke } = {}
		for _, stroke in list do
			local last = kept[#kept]
			if last == nil or stroke.At - last.At > 0.055 then
				table.insert(kept, stroke)
			end
		end
		(hands :: any)[side] = kept
		local times: { number } = {}
		for index, stroke in kept do
			times[index] = stroke.At
		end
		(hands :: any)[side .. "T"] = times
	end
	return hands
end

-- Where the tip of a stick is: on the skin at every stroke, and in an arc between two.
local function tip(list: { Stroke }, times: { number }, clock: number, rest: Vector3): (Vector3, number)
	local index = Sheet.Last(times, clock)
	local before, after = list[index], list[index + 1]
	local from = if before then Kit.Drums[before.Drum] else rest
	local to = if after then Kit.Drums[after.Drum] else rest
	local since = if before then clock - before.At else 9
	local gap = if before and after then after.At - before.At elseif after then math.max(1, after.At - clock) else 1
	local wait = if after then after.At - clock else 9
	if gap > 1.2 then
		-- A long pause: the stick goes to rest and comes back in time.
		local away = math.min(since, wait) / 0.45
		local base = if since < wait then from else to
		return base:Lerp(rest, ease(away)) + V(0, 0.16 * math.sin(math.clamp(away, 0, 1) * math.pi), 0), math.min(away, 1)
	end
	local part = math.clamp(since / gap, 0, 1)
	local high = math.min(0.09 + gap * 0.55, 0.34)
	-- Up at once, and down hard at the end.
	local arc = math.sin(math.clamp(part ^ 0.75, 0, 1) * math.pi)
	return from:Lerp(to, ease(part * 1.15)) + V(0, high * arc, 0), arc
end

function Moves.Drummer(body: Body, sticks: { Kit.Thing }, hands: Hands, song: Song, now: Now)
	local clock, beat, kind = now.Clock, now.Beat, now.Section.Kind
	body.Place = CFrame.new(Places.Drums)
	local amount = WILD[kind]
	local hip = body.Rest[Body.Slot.pelvis]
	body.Hips = V(0, Kit.Seat + 0.10 - hip.Y, -0.04)
	bang(body, clock, if kind == "Riff" or kind == "Finale" then beat else beat / 2, amount * 0.55, 5)
	body:Turn("spine_01", CFrame.Angles(0.10, 0.05 * drift(clock, 1.1, 3), 0))
	body:Curl("l", 1.15, 0.9)
	body:Curl("r", 1.15, 0.9)
	body:Solve()
	for index, side in { "l", "r" } do
		local left = side == "l"
		local sign = if left then 1 else -1
		local list: { Stroke } = if left then hands.L else hands.R
		local target, arc = tip(list, if left then hands.LT else hands.RT, clock, V(sign * 0.24, 0.78, 0.40))
		-- The hand is behind and above the tip, more so the nearer the drum is.
		local shoulder = body.Frames[Body.Slot[`upperarm_{side}`]].Position
		local way = V(target.X - shoulder.X, 0, target.Z - shoulder.Z)
		way = if way.Magnitude > 0.05 then way.Unit else Vector3.zAxis
		local stick = (way * 0.92 + V(0, -0.30 + 0.75 * arc, 0)).Unit
		local hand = target - stick * 0.31
		body:Reach(if left then "ArmL" else "ArmR", hand - stick * 0.06 + V(0, 0.02, 0), V(sign * 0.85, -0.45, -0.35), Body.Basis((stick + V(0, -0.25, 0)).Unit, V(-sign * 0.25, -1, 0.1).Unit))
		-- The stick goes through the closed fingers.
		local real = body.Frames[Body.Slot[`hand_{side}`]].Position + stick * 0.06 + V(0, -0.02, 0)
		local x = (target - real).Unit
		local z = x:Cross(Vector3.yAxis).Unit
		Kit.Place(sticks[index], body.Place * CFrame.fromMatrix(real, x, z:Cross(x), z))
	end
	-- Both feet on pedals; each second stroke of the bass drum is the left one's.
	local kicks = song.Drums.Kick or {}
	local kick = Sheet.Last(kicks, clock)
	local since = if kick > 0 then clock - kicks[kick] else 9
	local press = math.exp(-since / 0.06)
	body:Foot("l", V(0.27, 0.04, 0.56), 0.2, -0.24 + (if kick % 2 == 0 then 0.24 * press else 0))
	body:Foot("r", V(-0.27, 0.04, 0.56), 0.2, -0.24 + (if kick % 2 == 1 then 0.24 * press else 0))
	body:Show()
	for _, name in { "Hat", "Ride", "Crash", "Crash2" } do
		local list = song.Drums[if name == "Crash2" then "Crash" else name]
		local last = if list then Sheet.Last(list, clock) else 0
		Kit.Swing(body.Place, name, if list and last > 0 then clock - list[last] else 9)
	end
end

local CHOIR = { All = true, Crowd = true }

-- The hooded choir stands still, sways with the bars and lifts its arms when it sings.
function Moves.Monk(body: Body, index: number, home: CFrame, song: Song, now: Now, lifted: number)
	local clock = now.Clock
	local sings = Sheet.Sings(song, clock, CHOIR) ~= nil or (#song.Lines == 0 and now.Section.Kind == "Chorus")
	body.Place = home
	local sway = 0.035 * math.sin(now.Beat * math.pi / 4 + index * 0.2)
	body.Hips = Vector3.zero
	body:Turn("spine_01", CFrame.Angles(0, 0, sway))
	body:Turn("spine_03", CFrame.Angles(if sings then -0.05 else 0.05, 0, sway * 0.5))
	body:Turn("head", CFrame.Angles(if sings then -0.10 else 0.26, 0.04 * drift(clock, 0.4, index), 0))
	body:Curl("l", 0.25)
	body:Curl("r", 0.25)
	body:Solve()
	for _, side in { "l", "r" } do
		local sign = if side == "l" then 1 else -1
		-- Hands folded before the belt, or open to the sky.
		local folded, open = V(sign * 0.045, 1.08, 0.24), V(sign * 0.50, 1.52 + 0.03 * math.sin(clock + index), 0.34)
		local target = folded:Lerp(open, lifted)
		body:Reach(if side == "l" then "ArmL" else "ArmR", target, V(sign * 0.6, -0.8, -0.1), Body.Basis(V(sign * mix(-0.75, 0.35, lifted), mix(-0.1, 0.75, lifted), 0.5), V(sign * -0.2, mix(0.1, 0.8, lifted), mix(-0.9, 0.3, lifted))))
	end
	body:Show()
end

Moves.Hang = hang

return Moves
