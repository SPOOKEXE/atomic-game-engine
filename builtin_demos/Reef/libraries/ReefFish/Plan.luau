--!strict
-- Which fish live where. `Homes` are there in every shot that comes near them, since a head of coral keeps its fish. `Travels` belong to
-- one shot each and are laid across its picture.

local Lay = require(script.Parent.Lay)

local Plan = {}

local v = Vector3.new

local homes: { Lay.Cloud } = {
	-- Snappers that rest in a bunch beside the lane, where the sharks come by.
	{ Name = "Lane snappers", Kind = "Snapper", Detail = "Near", Count = 260, Size = { 0.2, 0.27 }, At = v(-4.4, -10.7, -13), Half = v(3, 1.1, 2.6), Near = { 0.3, 3 }, Dart = 0.16, Every = 2.6, Facing = 2.6, Loose = 0.3 },
	{ Name = "Garden snappers", Kind = "Snapper", Detail = "Near", Count = 120, Size = { 0.2, 0.27 }, At = v(6.6, -10, 11.4), Half = v(1.8, 1, 2.6), Near = { 0.3, 2.4 }, Dart = 0.16, Every = 2.6, Facing = 0.3, Loose = 0.3 },
	-- The big head of the Garden shot: anthias in hundreds, those in front finer.
	{ Name = "Garden anthias", Kind = "Anthias", Detail = "Near", Count = 420, Size = { 0.085, 0.14 }, At = v(10.5, -7.2, 8), Half = v(5, 2.6, 5), Near = { 0.25, 1.9 }, Dart = 0.35, Every = 2.4, Facing = -0.7 },
	{ Name = "Upper anthias", Kind = "Anthias", Detail = "Far", Count = 320, Size = { 0.085, 0.13 }, At = v(14, -5.6, 11.5), Half = v(4.5, 2.6, 4), Near = { 0.3, 2.2 }, Dart = 0.4, Every = 2.6, Facing = -0.7 },
	{ Name = "Garden chromis", Kind = "Chromis", Detail = "Near", Count = 160, Size = { 0.06, 0.095 }, At = v(8, -8.4, 6), Half = v(3, 1.6, 3), Near = { 0.2, 0.9 }, Dart = 0.25, Every = 2, Facing = -0.9 },
	{ Name = "Garden sergeants", Kind = "Sergeant", Detail = "Near", Count = 14, Size = { 0.14, 0.18 }, At = v(8, -6.4, 3.6), Half = v(4, 2, 3.8), Near = { 0.8, 3.4 }, Dart = 0.6, Every = 3.4, Facing = -0.4 },
	-- Heads on both sides of the lane.
	{ Name = "Left chromis", Kind = "Chromis", Detail = "Far", Count = 260, Size = { 0.07, 0.1 }, At = v(-10, -7.4, 4.5), Half = v(4.5, 2.4, 4.6), Near = { 0.25, 1.5 }, Dart = 0.3, Every = 2.2, Facing = 0.6 },
	{ Name = "Left anthias", Kind = "Anthias", Detail = "Far", Count = 200, Size = { 0.085, 0.13 }, At = v(-9, -9.5, 26), Half = v(5, 2.4, 5), Near = { 0.25, 1.8 }, Dart = 0.35, Every = 2.4, Facing = 0.2 },
	{ Name = "Small head chromis", Kind = "Chromis", Detail = "Far", Count = 130, Size = { 0.065, 0.1 }, At = v(1.6, -11, 22.5), Half = v(2.2, 1.6, 2.2), Near = { 0.2, 1.1 }, Dart = 0.25, Every = 2, Facing = 0.2 },
	{ Name = "Lane chromis", Kind = "Chromis", Detail = "Far", Count = 110, Size = { 0.065, 0.1 }, At = v(-4.6, -10.8, 15), Half = v(2.5, 1.8, 2.5), Near = { 0.2, 1.4 }, Dart = 0.25, Every = 2.1, Facing = 0.2 },
	{ Name = "Lane anthias", Kind = "Anthias", Detail = "Near", Count = 90, Size = { 0.08, 0.12 }, At = v(-2.6, -11.3, -3.2), Half = v(2, 1.3, 2), Near = { 0.2, 1 }, Dart = 0.25, Every = 2.2, Facing = 0 },
	{ Name = "Right anthias", Kind = "Anthias", Detail = "Far", Count = 260, Size = { 0.085, 0.13 }, At = v(9, -8, -9), Half = v(4.4, 2.6, 4.8), Near = { 0.25, 1.8 }, Dart = 0.35, Every = 2.5, Facing = 0.5 },
	{ Name = "Tower anthias", Kind = "Anthias", Detail = "Far", Count = 320, Size = { 0.09, 0.14 }, At = v(15.5, -4.8, -14), Half = v(5, 3, 5), Near = { 0.3, 2.2 }, Dart = 0.4, Every = 2.6, Facing = 0.5 },
	{ Name = "Low chromis", Kind = "Chromis", Detail = "Far", Count = 150, Size = { 0.07, 0.1 }, At = v(-8, -9.6, -15), Half = v(3.4, 2, 4), Near = { 0.25, 1.3 }, Dart = 0.3, Every = 2.2, Facing = 0.1 },
	{ Name = "Drop anthias", Kind = "Anthias", Detail = "Far", Count = 300, Size = { 0.09, 0.14 }, At = v(28.5, -3.8, -2), Half = v(5, 2.4, 5), Near = { 0.3, 2.2 }, Dart = 0.45, Every = 2.6, Facing = 1.2 },
	-- The arch: sweepers in its shade and anthias over it.
	{ Name = "Sweepers", Kind = "Sweeper", Detail = "Far", Count = 2400, Size = { 0.075, 0.12 }, At = v(-2.2, -8.6, -31), Half = v(3.8, 1.8, 2.8), Near = { 0.2, 2.6 }, Dart = 0.14, Every = 1.4, Facing = 0.35, Loose = 0.28 },
	{ Name = "Close sweepers", Kind = "Sweeper", Detail = "Near", Count = 420, Size = { 0.075, 0.115 }, At = v(-2.9, -8.9, -28.6), Half = v(2, 1.2, 1.8), Near = { 0.3, 3.4 }, Dart = 0.14, Every = 1.4, Facing = 0.35, Loose = 0.28 },
	{ Name = "Arch anthias", Kind = "Anthias", Detail = "Far", Count = 300, Size = { 0.085, 0.13 }, At = v(-2.4, -4.6, -30.5), Half = v(8, 2.6, 3.6), Near = { 0.25, 1.7 }, Dart = 0.35, Every = 2.4, Facing = 0.1 },
	-- Along the lip of the wall.
	{ Name = "Wall anthias", Kind = "Anthias", Detail = "Near", Count = 420, Size = { 0.085, 0.14 }, At = v(-24.4, -4, 4), Half = v(2.6, 2.6, 9), Near = { 0.25, 1.7 }, Dart = 0.35, Every = 2.4, Facing = 0.3 },
	{ Name = "Wall chromis", Kind = "Chromis", Detail = "Far", Count = 300, Size = { 0.07, 0.1 }, At = v(-25, -3.4, -10), Half = v(3, 2, 8), Near = { 0.25, 1.3 }, Dart = 0.3, Every = 2.2, Facing = 0.3 },
	{ Name = "Shelf sergeants", Kind = "Sergeant", Detail = "Far", Count = 40, Size = { 0.14, 0.18 }, At = v(-26, -2.2, 2), Half = v(4, 1.2, 9), Near = { 0.4, 2.4 }, Dart = 0.6, Every = 3.4, Facing = 0.6 },
}
Plan.Homes = homes

export type Travel = Lay.Stream & { Shot: string }

local travels: { Travel } = {
	-- Down: fusiliers from right to left across the way down, and more of them far below.
	{ Shot = "Down", Name = "Fusiliers", Kind = "Fusilier", Detail = "Near", Count = 380, Size = { 0.24, 0.31 }, Way = { v(15, -3.4, 33), v(6, -5, 27.5), v(-3, -7.2, 25), v(-14, -8, 13) }, Pace = 1.7, Long = 17, Wide = 1.9, High = 1.25, Begin = 9, Weave = 0.22 },
	{ Shot = "Down", Name = "Far fusiliers", Kind = "Fusilier", Detail = "Far", Count = 260, Size = { 0.24, 0.3 }, Way = { v(-16, -4.5, 16), v(-5, -5.5, 8), v(4, -5.8, 0), v(8, -5.6, -14) }, Pace = 1.4, Long = 14, Wide = 1.8, High = 1.1, Begin = 11, Weave = 0.25 },
	{ Shot = "Down", Name = "Bannerfish", Kind = "Banner", Detail = "Near", Count = 13, Size = { 0.17, 0.21 }, Way = { v(-5, -7.6, 25), v(-3.4, -8.2, 20), v(-0.6, -9, 16), v(3.4, -9.4, 13) }, Pace = 0.42, Long = 2.4, Wide = 0.7, High = 0.5, Begin = 5, Row = 0.6, Weave = 0.12 },
	{ Shot = "Down", Name = "Close sergeants", Kind = "Sergeant", Detail = "Hero", Count = 7, Size = { 0.14, 0.17 }, Way = { v(4.6, -2.9, 41), v(3, -3.4, 38), v(0.8, -4, 36), v(-2.4, -4.6, 33) }, Pace = 0.5, Long = 2, Wide = 0.5, High = 0.35, Begin = 2, Weave = 0.12, Row = 0.4 },
	{ Shot = "Down", Name = "Passing jacks", Kind = "Jack", Detail = "Near", Count = 46, Size = { 0.42, 0.55 }, Way = { v(-11, -4.6, 27), v(-5, -5, 29.4), v(1, -5.6, 28), v(7, -6.4, 21) }, Pace = 1, Long = 6, Wide = 1.1, High = 0.6, Begin = 7, Weave = 0.2 },
	{ Shot = "Down", Name = "Silversides", Kind = "Silverside", Detail = "Speck", Count = 1300, Size = { 0.08, 0.11 }, Way = { v(10, -2.2, 30), v(4, -2.6, 33), v(-2, -3, 33.4), v(-9, -3, 30) }, Pace = 0.7, Long = 10, Wide = 1.4, High = 0.55, Begin = 9, Weave = 0.12 },
	-- Garden: tangs over the corals, pairs of butterflyfish, and parrotfish.
	{ Shot = "Garden", Name = "Powder tangs", Kind = "Powder", Detail = "Near", Count = 26, Size = { 0.18, 0.23 }, Way = { v(12, -7.4, -3), v(9.4, -7.6, 2), v(8.6, -7.5, 7), v(8, -7.6, 13) }, Pace = 0.75, Long = 5, Wide = 0.9, High = 0.45, Begin = 4, Weave = 0.12, Row = 0.5 },
	{ Shot = "Garden", Name = "Golden pair", Kind = "Butterfly", Detail = "Hero", Count = 2, Size = { 0.19, 0.21 }, Way = { v(7.2, -8.4, 13.5), v(7.7, -7.7, 11), v(8.4, -7.2, 8.4), v(8.4, -7.2, 5) }, Pace = 0.42, Long = 0.5, Wide = 0.2, High = 0.12, Begin = 1.4, Weave = 0.06, Row = 0.7 },
	{ Shot = "Garden", Name = "Threadfin pair", Kind = "Threadfin", Detail = "Hero", Count = 2, Size = { 0.17, 0.19 }, Way = { v(9.5, -7.4, 1), v(8.4, -7.4, 3.4), v(7.8, -7.8, 5), v(7, -8.4, 7) }, Pace = 0.3, Long = 0.45, Wide = 0.2, High = 0.1, Begin = 0.6, Weave = 0.06, Row = 0.7 },
	{ Shot = "Garden", Name = "Parrotfish", Kind = "Parrot", Detail = "Hero", Count = 3, Size = { 0.36, 0.46 }, Way = { v(10, -6.8, 16), v(9.8, -6.9, 11), v(9, -7.3, 6), v(7, -8, 0) }, Pace = 0.7, Long = 2.4, Wide = 0.7, High = 0.3, Begin = 2, Weave = 0.1, Row = 0.9 },
	-- Anemone: a little of the reef goes by behind.
	{ Shot = "Anemone", Name = "Passing pair", Kind = "Butterfly", Detail = "Near", Count = 2, Size = { 0.17, 0.19 }, Way = { v(9, -10.5, -2.4), v(7.6, -10.4, -2.6), v(6.2, -10.4, -2.8), v(3.6, -10.6, -3.4) }, Pace = 0.36, Long = 0.4, Wide = 0.15, High = 0.1, Begin = 0.7, Weave = 0.05, Row = 0.7 },
	{ Shot = "Anemone", Name = "Passing tangs", Kind = "Tang", Detail = "Near", Count = 14, Size = { 0.17, 0.22 }, Way = { v(3, -10.6, -7), v(5, -10.7, -4.4), v(8, -10.6, -2.6), v(12, -10.2, -1.6) }, Pace = 0.6, Long = 3, Wide = 0.7, High = 0.4, Begin = 4, Weave = 0.12, Row = 0.5 },
	-- Shark: fish of the lane that make way.
	{ Shot = "Shark", Name = "Lane fusiliers", Kind = "Fusilier", Detail = "Near", Count = 240, Size = { 0.24, 0.3 }, Way = { v(8, -6, -26), v(1, -7.6, -19), v(-3.4, -8.2, -12), v(-5, -7, 0) }, Pace = 1.5, Long = 12, Wide = 1.5, High = 0.9, Begin = 5, Weave = 0.25 },
	{ Shot = "Shark", Name = "Lane tangs", Kind = "Tang", Detail = "Near", Count = 18, Size = { 0.18, 0.23 }, Way = { v(5, -10.6, -14), v(2.8, -10.8, -11), v(1.8, -11, -8), v(1.5, -10.8, -4) }, Pace = 0.55, Long = 3, Wide = 0.7, High = 0.4, Begin = 2.6, Weave = 0.12, Row = 0.5 },
	{ Shot = "Shark", Name = "Lane parrot", Kind = "Parrot", Detail = "Hero", Count = 2, Size = { 0.38, 0.44 }, Way = { v(-7, -10.4, -12), v(-5, -10.8, -10), v(-3.6, -11.2, -8.4), v(-3, -11.2, -5) }, Pace = 0.45, Long = 1, Wide = 0.35, High = 0.2, Begin = 2, Weave = 0.08, Row = 0.9 },
	-- Arch: a pair of bannerfish goes ahead of the eye.
	{ Shot = "Arch", Name = "Arch banners", Kind = "Banner", Detail = "Hero", Count = 5, Size = { 0.18, 0.22 }, Way = { v(-3.2, -9.9, -21), v(-2.4, -9.4, -26), v(-1.6, -8.9, -32), v(1, -8.4, -40) }, Pace = 0.95, Long = 1.4, Wide = 0.5, High = 0.35, Begin = 1, Weave = 0.08, Row = 0.6 },
	{ Shot = "Arch", Name = "Far tangs", Kind = "Tang", Detail = "Near", Count = 40, Size = { 0.18, 0.24 }, Way = { v(-8, -8, -46), v(-2, -8.6, -44), v(4, -8.6, -43), v(12, -7, -40) }, Pace = 0.8, Long = 5, Wide = 1.2, High = 0.6, Begin = 6, Weave = 0.15, Row = 0.5 },
	-- Turtle: a great wrasse along the wall, and tangs that graze on the shelf.
	{ Shot = "Turtle", Name = "Napoleon", Kind = "Napoleon", Detail = "Hero", Count = 1, Size = { 1.35, 1.35 }, Way = { v(-20.5, -4.6, -13), v(-22, -3.6, -8), v(-23, -2.8, -4), v(-24, -2.3, 1) }, Pace = 0.55, Long = 0.5, Wide = 0, High = 0, Begin = 4.6, Weave = 0.1, Row = 0.85 },
	{ Shot = "Turtle", Name = "Shelf tangs", Kind = "Powder", Detail = "Near", Count = 60, Size = { 0.18, 0.23 }, Way = { v(-27, -2.2, -12), v(-25, -2.3, -5), v(-24.6, -2.3, 1), v(-26, -2.1, 9) }, Pace = 0.7, Long = 7, Wide = 1.1, High = 0.5, Begin = 7, Weave = 0.15, Row = 0.5 },
	{ Shot = "Turtle", Name = "Wall fusiliers", Kind = "Fusilier", Detail = "Near", Count = 220, Size = { 0.24, 0.3 }, Way = { v(-19, -7.5, -24), v(-20.4, -6.6, -14), v(-20.6, -7, -4), v(-20.6, -8, 8) }, Pace = 1.4, Long = 10, Wide = 1, High = 0.9, Begin = 5, Weave = 0.2 },
	-- Blue: a few of the reef's fish out over the drop.
	{ Shot = "Blue", Name = "Drop fusiliers", Kind = "Fusilier", Detail = "Near", Count = 260, Size = { 0.24, 0.31 }, Way = { v(34, -4, -14), v(41, -5.6, -8), v(45, -6.4, 0), v(46, -6, 12) }, Pace = 1.5, Long = 13, Wide = 1.6, High = 0.8, Begin = 8, Weave = 0.25 },
	{ Shot = "Blue", Name = "Joining jacks", Kind = "Jack", Detail = "Near", Count = 330, Size = { 0.46, 0.62 }, Way = { v(45, -13.6, 15), v(44.4, -12.4, 7), v(46.8, -10.7, 0), v(50.5, -9.4, -4) }, Pace = 1.2, Long = 15, Wide = 1.5, High = 1, Begin = 6, Weave = 0.25 },
	{ Shot = "Blue", Name = "Close jacks", Kind = "Jack", Detail = "Hero", Count = 9, Size = { 0.48, 0.6 }, Way = { v(44, -11, -12), v(41.6, -10.4, -5), v(39.4, -10, 1), v(36.4, -9.6, 9) }, Pace = 1.1, Long = 5, Wide = 0.8, High = 0.5, Begin = 3, Weave = 0.12 },
	-- Manta: fusiliers between the ray and the sun, and tangs over the reef below.
	{ Shot = "Manta", Name = "High fusiliers", Kind = "Fusilier", Detail = "Far", Count = 320, Size = { 0.24, 0.3 }, Way = { v(12, -4.6, 9), v(4.5, -4.4, 14), v(-3, -4.4, 16.5), v(-12, -5, 15) }, Pace = 1.5, Long = 15, Wide = 1.8, High = 0.8, Begin = 7, Weave = 0.25 },
	{ Shot = "Manta", Name = "Silver sky", Kind = "Silverside", Detail = "Speck", Count = 1400, Size = { 0.09, 0.12 }, Way = { v(-8, -5.6, 12), v(-4.5, -5.6, 16), v(0, -5.5, 18), v(6, -5, 17) }, Pace = 0.6, Long = 9, Wide = 1.4, High = 0.5, Begin = 5, Weave = 0.12 },
	{ Shot = "Manta", Name = "Reef tangs", Kind = "Tang", Detail = "Near", Count = 44, Size = { 0.18, 0.24 }, Way = { v(9, -7.4, 14), v(5, -9.6, 12), v(1, -10.6, 9), v(-3, -10.4, 3) }, Pace = 0.75, Long = 5, Wide = 1, High = 0.5, Begin = 1, Weave = 0.15, Row = 0.5 },
	{ Shot = "Manta", Name = "Last banners", Kind = "Banner", Detail = "Near", Count = 9, Size = { 0.18, 0.22 }, Way = { v(-6, -8.6, 15), v(-3, -8.7, 13), v(0.4, -8.9, 11.4), v(5, -8.6, 9) }, Pace = 0.45, Long = 1.8, Wide = 0.6, High = 0.4, Begin = 1, Weave = 0.1, Row = 0.6 },
	-- Arch: behind it the lane opens, and a school crosses it close to the lens.
	{ Shot = "Arch", Name = "Open fusiliers", Kind = "Fusilier", Detail = "Near", Count = 240, Size = { 0.24, 0.31 }, Way = { v(17, -6.6, -31), v(8, -7.2, -37), v(1, -7.8, -41), v(-8, -7.2, -43) }, Pace = 1.5, Long = 11, Wide = 1.2, High = 0.9, Begin = 8.5, Weave = 0.25 },
}
Plan.Travels = travels

-- The bigeye jacks out in the blue.
local ball: Lay.Mill = {
	Name = "Jacks", Kind = "Jack", Detail = "Far", Count = 2900, Size = { 0.48, 0.64 }, At = v(52, -8.5, -6),
	Ring = 3.7, Thick = 2.1, High = 4.7, Flare = 0.22, Pace = 1.35,
}
Plan.Ball = ball

-- Fish alone at a place: kind, shot or nil for all of them, place, length, how far it goes, seconds between, facing.
export type Lone = { Kind: string, At: Vector3, Size: number, Dart: number, Every: number, Facing: number }
local lone: { Lone } = {
	{ Kind = "Grouper", At = v(7.6, -9, 9.6), Size = 0.38, Dart = 0.12, Every = 6, Facing = -1.2 },
	{ Kind = "Grouper", At = v(-4.4, -10.6, -28.6), Size = 0.4, Dart = 0.12, Every = 6, Facing = 0.6 },
	{ Kind = "Grouper", At = v(-23, -5.2, 6.5), Size = 0.4, Dart = 0.12, Every = 7, Facing = 0.4 },
}
Plan.Lone = lone

return Plan
