--!strict
-- The datasheet: every firework that can go into a show, under a number that never changes, as
-- shows name them by it.
--
-- `Cost` is a rough guess in US dollars for one piece, from how large it is and how much work
-- is in it. No dealer's list is behind it. The datasheet of the editor lets each show put its
-- own price there.

local Assortment = require(script.Parent.Assortment)
local Presets = require(script.Parent.Presets)
local Shell = require(script.Parent.Shell)
local SHELLS = Presets.Shells

export type Entry = {
	Id: string,
	Name: string,
	Kind: string,
	Inches: number, -- the mortar it is fired from
	Cost: number,
	Tint: Color3, -- its colour in lists and on the timeline
	Preset: Presets.Preset,
	Lift: number, -- seconds from the fuse to the first burst
	Burn: number, -- seconds from there until its last star is out
	High: number, -- metres
	Wide: number,
}

local Catalogue = {}
Catalogue.Kinds = { "Shell", "Multi", "Comet", "Mine", "Ground" }

local entries: { Entry } = {}
local byId: { [string]: Entry } = {}
Catalogue.Entries = entries

-- How high a shell of so many inches climbs, in metres. Large ones open over small ones, and the
-- sky is filled in storeys.
local CLIMBS: { [number]: number } = { [3] = 42, [4] = 54, [5] = 66, [6] = 76, [8] = 84 }
local function Lifted(preset: Presets.Preset, inches: number): Presets.Preset
	local high = CLIMBS[inches]
	local launch = preset.Launch
	local now = Shell.Size(preset)
	-- It takes longer too, as the square root of how high it goes.
	local more = math.sqrt(high / now)
	return Presets.With(preset, { Launch = Presets.With(launch, { Speed = launch.Speed * more, Time = launch.Time * more }) })
end

local function Add(id: number, kind: string, inches: number, cost: number, tint: { number }, plain: Presets.Preset)
	local shell = plain.Mine == nil and #plain.Pops > 0 and CLIMBS[inches] ~= nil
	local preset = if shell then Lifted(plain, inches) else plain
	local high, wide = Shell.Size(preset)
	local lift, burn = Shell.Times(preset)
	local entry: Entry = {
		Id = `FW-{id}`,
		Name = preset.Name,
		Kind = kind,
		Inches = inches,
		Cost = cost,
		Tint = Color3.fromRGB(tint[1], tint[2], tint[3]),
		Preset = preset,
		Lift = lift,
		Burn = burn,
		High = high,
		Wide = wide,
	}
	assert(byId[entry.Id] == nil, `{entry.Id} is given twice`)
	byId[entry.Id] = entry
	table.insert(entries, entry)
end

local GOLD, SILVER, RED, BLUE, GREEN = { 236, 164, 62 }, { 206, 214, 228 }, { 232, 58, 48 }, { 70, 122, 246 }, { 74, 204, 92 }
local VIOLET, YELLOW, SEA, ROSE = { 158, 92, 240 }, { 236, 210, 62 }, { 46, 204, 176 }, { 238, 82, 142 }

-- The first fourteen are those the demo began with, in their old order.
Add(101, "Shell", 4, 18, GOLD, SHELLS[1])
Add(102, "Shell", 4, 22, BLUE, SHELLS[2])
Add(103, "Shell", 5, 34, GOLD, SHELLS[3])
Add(104, "Shell", 6, 58, VIOLET, SHELLS[4])
Add(105, "Shell", 4, 26, SEA, SHELLS[5])
Add(106, "Comet", 2, 7, GOLD, SHELLS[6])
Add(107, "Shell", 6, 85, GOLD, SHELLS[7])
Add(108, "Shell", 5, 38, { 238, 102, 40 }, SHELLS[8])
Add(109, "Shell", 6, 62, GOLD, SHELLS[9])
Add(110, "Shell", 5, 42, BLUE, SHELLS[10])
Add(111, "Shell", 5, 40, GOLD, SHELLS[11])
Add(112, "Shell", 6, 48, SILVER, SHELLS[12])
Add(113, "Multi", 6, 95, RED, SHELLS[13])
Add(114, "Mine", 3, 16, SEA, SHELLS[14])

Add(201, "Shell", 3, 11, RED, Assortment.RedPeony)
Add(202, "Shell", 4, 17, BLUE, Assortment.BluePeony)
Add(203, "Shell", 3, 11, GREEN, Assortment.GreenPeony)
Add(204, "Shell", 4, 17, VIOLET, Assortment.VioletPeony)
Add(205, "Shell", 3, 11, YELLOW, Assortment.LemonPeony)
Add(206, "Shell", 5, 32, BLUE, Assortment.BluePistil)
Add(207, "Shell", 5, 32, ROSE, Assortment.RosePistil)
Add(208, "Shell", 4, 20, RED, Assortment.RedSilver)
Add(209, "Shell", 4, 20, GREEN, Assortment.GreenGold)
Add(210, "Shell", 5, 30, RED, Assortment.Dahlia)
Add(211, "Shell", 5, 33, YELLOW, Assortment.Rainbow)
Add(212, "Shell", 3, 14, RED, Assortment.RedRing)
Add(213, "Shell", 5, 44, BLUE, Assortment.Atom)
Add(214, "Shell", 3, 9, SILVER, Assortment.Salute)
Add(215, "Shell", 4, 27, YELLOW, Assortment.CracklePeony)
Add(216, "Shell", 8, 140, GOLD, Assortment.Kamuro)
Add(217, "Shell", 4, 28, SILVER, Assortment.SilverPalm)
Add(218, "Multi", 5, 64, VIOLET, Assortment.DoubleBreak)

Add(301, "Comet", 2, 6, RED, Assortment.RedComet)
Add(302, "Comet", 2, 6, GREEN, Assortment.GreenComet)
Add(303, "Comet", 2, 7, BLUE, Assortment.BlueComet)
Add(304, "Comet", 2, 6, SILVER, Assortment.SilverComet)

Add(401, "Mine", 3, 13, RED, Assortment.RedMine)
Add(402, "Mine", 3, 14, BLUE, Assortment.BlueMine)
Add(403, "Mine", 3, 14, SILVER, Assortment.SilverMine)
Add(404, "Mine", 3, 18, YELLOW, Assortment.CrackleMine)

Add(501, "Ground", 1, 8, SILVER, Assortment.SilverFountain)
Add(502, "Ground", 1, 9, GOLD, Assortment.GoldFountain)
Add(601, "Multi", 1, 12, SEA, Assortment.Candle)
Add(602, "Multi", 2, 55, YELLOW, Assortment.Cake)

function Catalogue.Get(id: string): Entry?
	return byId[id]
end

return Catalogue
