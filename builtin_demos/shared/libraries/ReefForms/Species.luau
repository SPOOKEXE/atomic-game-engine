--!strict
-- The kinds of fish: the outline of each and how it is painted.
--
-- Everything is a share of the fish's whole length: 0 is the mouth and 1 the end of the tail, heights are from the
-- line through mouth and tail, up or down. A list of pairs is a curve, a place along the fish and what is there.

local Species = {}

type Curve = { { number } }

-- A fin that stands on the back or hangs from the belly, between two places along the fish. `High` goes along the
-- fin from 0 to 1, and `Sweep` is how far back its edge lies behind its foot, at the front and at the end.
export type Fin = { From: number, To: number, High: Curve, Sweep: { number } }

export type Kind = {
	Name: string,
	-- Its number in the shader.
	Index: number,
	Top: Curve,
	Bottom: Curve,
	Wide: Curve,
	-- Where the tail fin begins.
	Root: number,
	Back: Fin,
	Belly: Fin,
	-- Half the height of the tail fin, how deep it is cut in and how long its tips are drawn out.
	Tail: { Half: number, Fork: number, Tip: number },
	-- The fin on each side: where it sits, its length, its breadth, and how it is turned down.
	Side: { At: number, High: number, Long: number, Broad: number, Droop: number },
	-- The pair under the belly.
	Under: { At: number, Long: number },
	-- Place along, height and radius of the eye, and where the gill cover ends.
	Eye: { number },
	Gill: number,
}

local kinds: { [string]: Kind } = {}
local count = 0
-- Adds a kind that has everything it does not name from another one. Gives its number in the shader. Whoever adds kinds of
-- their own does it before the first school is dressed.
local function Add(kind: any, from: string?): number
	local whole: any = if from then table.clone(kinds[from]) else {}
	for key, value in kind do
		whole[key] = value
	end
	whole.Index = count
	count += 1
	kinds[whole.Name] = whole
	return whole.Index
end
Species.Add = Add

Add({
	Name = "Anthias",
	Top = { { 0, 0.004 }, { 0.04, 0.036 }, { 0.14, 0.088 }, { 0.28, 0.13 }, { 0.42, 0.135 }, { 0.58, 0.108 }, { 0.7, 0.062 }, { 0.78, 0.045 } },
	Bottom = { { 0, 0.004 }, { 0.04, 0.036 }, { 0.14, 0.082 }, { 0.28, 0.122 }, { 0.42, 0.128 }, { 0.58, 0.096 }, { 0.7, 0.054 }, { 0.78, 0.042 } },
	Wide = { { 0, 0.004 }, { 0.05, 0.026 }, { 0.18, 0.055 }, { 0.32, 0.06 }, { 0.55, 0.042 }, { 0.78, 0.012 } },
	Root = 0.77,
	Back = { From = 0.24, To = 0.74, High = { { 0, 0.03 }, { 0.1, 0.12 }, { 0.16, 0.14 }, { 0.26, 0.085 }, { 0.6, 0.082 }, { 0.85, 0.095 }, { 1, 0.03 } }, Sweep = { 0.06, 0.07 } },
	Belly = { From = 0.52, To = 0.73, High = { { 0, 0.03 }, { 0.35, 0.1 }, { 0.7, 0.085 }, { 1, 0.03 } }, Sweep = { 0.07, 0.07 } },
	Tail = { Half = 0.17, Fork = 0.155, Tip = 2.2 },
	Side = { At = 0.27, High = -0.025, Long = 0.17, Broad = 0.05, Droop = 0.5 },
	Under = { At = 0.3, Long = 0.17 },
	Eye = { 0.115, 0.03, 0.03 },
	Gill = 0.23,
})
Add({
	Name = "Chromis",
	Top = { { 0, 0.004 }, { 0.04, 0.045 }, { 0.14, 0.12 }, { 0.28, 0.175 }, { 0.42, 0.178 }, { 0.58, 0.13 }, { 0.7, 0.065 }, { 0.77, 0.05 } },
	Bottom = { { 0, 0.004 }, { 0.04, 0.045 }, { 0.14, 0.11 }, { 0.28, 0.165 }, { 0.42, 0.172 }, { 0.58, 0.12 }, { 0.7, 0.06 }, { 0.77, 0.048 } },
	Wide = { { 0, 0.004 }, { 0.05, 0.03 }, { 0.18, 0.06 }, { 0.32, 0.066 }, { 0.55, 0.045 }, { 0.77, 0.012 } },
	Root = 0.76,
	Back = { From = 0.28, To = 0.72, High = { { 0, 0.02 }, { 0.2, 0.06 }, { 0.6, 0.065 }, { 0.82, 0.1 }, { 1, 0.03 } }, Sweep = { 0.05, 0.08 } },
	Belly = { From = 0.5, To = 0.71, High = { { 0, 0.02 }, { 0.3, 0.07 }, { 0.7, 0.1 }, { 1, 0.03 } }, Sweep = { 0.06, 0.08 } },
	Tail = { Half = 0.16, Fork = 0.13, Tip = 1.7 },
	Side = { At = 0.27, High = -0.02, Long = 0.15, Broad = 0.06, Droop = 0.4 },
	Under = { At = 0.32, Long = 0.13 },
	Eye = { 0.105, 0.035, 0.037 },
	Gill = 0.23,
})
Add({
	Name = "Fusilier",
	Top = { { 0, 0.004 }, { 0.05, 0.034 }, { 0.16, 0.074 }, { 0.32, 0.1 }, { 0.46, 0.098 }, { 0.62, 0.068 }, { 0.74, 0.032 }, { 0.8, 0.026 } },
	Bottom = { { 0, 0.004 }, { 0.05, 0.034 }, { 0.16, 0.076 }, { 0.32, 0.104 }, { 0.46, 0.1 }, { 0.62, 0.066 }, { 0.74, 0.03 }, { 0.8, 0.025 } },
	Wide = { { 0, 0.004 }, { 0.05, 0.025 }, { 0.18, 0.052 }, { 0.35, 0.062 }, { 0.58, 0.044 }, { 0.8, 0.013 } },
	Root = 0.79,
	Back = { From = 0.3, To = 0.72, High = { { 0, 0.02 }, { 0.12, 0.055 }, { 0.4, 0.05 }, { 1, 0.022 } }, Sweep = { 0.05, 0.05 } },
	Belly = { From = 0.54, To = 0.72, High = { { 0, 0.02 }, { 0.2, 0.05 }, { 1, 0.02 } }, Sweep = { 0.05, 0.05 } },
	Tail = { Half = 0.15, Fork = 0.15, Tip = 1.25 },
	Side = { At = 0.25, High = -0.02, Long = 0.17, Broad = 0.035, Droop = 0.35 },
	Under = { At = 0.3, Long = 0.1 },
	Eye = { 0.095, 0.012, 0.024 },
	Gill = 0.21,
})
Add({
	Name = "Sergeant",
	Top = { { 0, 0.004 }, { 0.05, 0.065 }, { 0.15, 0.15 }, { 0.3, 0.215 }, { 0.44, 0.215 }, { 0.6, 0.15 }, { 0.71, 0.075 }, { 0.78, 0.06 } },
	Bottom = { { 0, 0.004 }, { 0.05, 0.055 }, { 0.15, 0.125 }, { 0.3, 0.19 }, { 0.44, 0.2 }, { 0.6, 0.14 }, { 0.71, 0.068 }, { 0.78, 0.055 } },
	Wide = { { 0, 0.004 }, { 0.05, 0.035 }, { 0.2, 0.068 }, { 0.35, 0.072 }, { 0.58, 0.05 }, { 0.78, 0.014 } },
	Root = 0.77,
	Back = { From = 0.28, To = 0.73, High = { { 0, 0.02 }, { 0.2, 0.06 }, { 0.6, 0.06 }, { 0.82, 0.11 }, { 1, 0.03 } }, Sweep = { 0.05, 0.08 } },
	Belly = { From = 0.52, To = 0.72, High = { { 0, 0.03 }, { 0.6, 0.11 }, { 1, 0.03 } }, Sweep = { 0.06, 0.08 } },
	Tail = { Half = 0.155, Fork = 0.09, Tip = 1.5 },
	Side = { At = 0.28, High = -0.01, Long = 0.17, Broad = 0.07, Droop = 0.4 },
	Under = { At = 0.32, Long = 0.16 },
	Eye = { 0.115, 0.045, 0.032 },
	Gill = 0.24,
})
-- A disc with a small pointed snout. The golden one of the Red Sea, that lives in pairs.
Add({
	Name = "Butterfly",
	Top = { { 0, 0.008 }, { 0.05, 0.026 }, { 0.1, 0.075 }, { 0.18, 0.175 }, { 0.32, 0.285 }, { 0.48, 0.31 }, { 0.64, 0.25 }, { 0.76, 0.12 }, { 0.84, 0.052 } },
	Bottom = { { 0, 0.008 }, { 0.05, 0.03 }, { 0.1, 0.06 }, { 0.18, 0.13 }, { 0.32, 0.225 }, { 0.48, 0.265 }, { 0.64, 0.22 }, { 0.76, 0.105 }, { 0.84, 0.05 } },
	Wide = { { 0, 0.006 }, { 0.05, 0.016 }, { 0.15, 0.045 }, { 0.32, 0.062 }, { 0.55, 0.046 }, { 0.84, 0.012 } },
	Root = 0.83,
	Back = { From = 0.26, To = 0.81, High = { { 0, 0.02 }, { 0.12, 0.07 }, { 0.5, 0.075 }, { 0.8, 0.13 }, { 0.94, 0.12 }, { 1, 0.04 } }, Sweep = { 0.06, 0.07 } },
	Belly = { From = 0.5, To = 0.81, High = { { 0, 0.02 }, { 0.3, 0.075 }, { 0.75, 0.13 }, { 1, 0.04 } }, Sweep = { 0.06, 0.06 } },
	Tail = { Half = 0.125, Fork = 0.01, Tip = 2 },
	Side = { At = 0.29, High = -0.03, Long = 0.16, Broad = 0.075, Droop = 0.45 },
	Under = { At = 0.34, Long = 0.17 },
	Eye = { 0.145, 0.055, 0.028 },
	Gill = 0.25,
})
-- White with chevrons, and yellow behind.
Add({
	Name = "Threadfin",
	Back = { From = 0.26, To = 0.81, High = { { 0, 0.02 }, { 0.12, 0.07 }, { 0.5, 0.075 }, { 0.78, 0.14 }, { 0.92, 0.12 }, { 1, 0.04 } }, Sweep = { 0.06, 0.11 } },
}, "Butterfly")
-- The bannerfish: one spine of the back drawn out into a long white flag.
Add({
	Name = "Banner",
	Back = { From = 0.27, To = 0.81, High = { { 0, 0.04 }, { 0.07, 0.17 }, { 0.12, 0.5 }, { 0.17, 0.6 }, { 0.22, 0.32 }, { 0.3, 0.11 }, { 0.6, 0.1 }, { 0.85, 0.11 }, { 1, 0.03 } }, Sweep = { 0.12, 0.07 } },
}, "Butterfly")
Add({
	Name = "Tang",
	Top = { { 0, 0.006 }, { 0.04, 0.05 }, { 0.12, 0.13 }, { 0.26, 0.19 }, { 0.42, 0.205 }, { 0.6, 0.16 }, { 0.74, 0.06 }, { 0.82, 0.034 } },
	Bottom = { { 0, 0.006 }, { 0.04, 0.046 }, { 0.12, 0.115 }, { 0.26, 0.18 }, { 0.42, 0.2 }, { 0.6, 0.155 }, { 0.74, 0.058 }, { 0.82, 0.033 } },
	Wide = { { 0, 0.005 }, { 0.05, 0.026 }, { 0.18, 0.055 }, { 0.35, 0.062 }, { 0.58, 0.044 }, { 0.82, 0.012 } },
	Root = 0.81,
	Back = { From = 0.2, To = 0.78, High = { { 0, 0.02 }, { 0.12, 0.06 }, { 0.5, 0.075 }, { 0.88, 0.085 }, { 1, 0.02 } }, Sweep = { 0.05, 0.06 } },
	Belly = { From = 0.4, To = 0.78, High = { { 0, 0.02 }, { 0.15, 0.055 }, { 0.5, 0.07 }, { 0.88, 0.075 }, { 1, 0.02 } }, Sweep = { 0.05, 0.06 } },
	Tail = { Half = 0.15, Fork = 0.07, Tip = 1.6 },
	Side = { At = 0.24, High = 0, Long = 0.17, Broad = 0.075, Droop = 0.4 },
	Under = { At = 0.29, Long = 0.11 },
	Eye = { 0.12, 0.07, 0.024 },
	Gill = 0.21,
})
Add({ Name = "Powder" }, "Tang")
Add({
	Name = "Parrot",
	Top = { { 0, 0.02 }, { 0.03, 0.055 }, { 0.1, 0.105 }, { 0.22, 0.145 }, { 0.38, 0.152 }, { 0.56, 0.125 }, { 0.7, 0.08 }, { 0.79, 0.066 } },
	Bottom = { { 0, 0.02 }, { 0.03, 0.05 }, { 0.1, 0.095 }, { 0.22, 0.14 }, { 0.38, 0.152 }, { 0.56, 0.12 }, { 0.7, 0.076 }, { 0.79, 0.064 } },
	Wide = { { 0, 0.014 }, { 0.04, 0.036 }, { 0.14, 0.066 }, { 0.32, 0.076 }, { 0.58, 0.056 }, { 0.79, 0.018 } },
	Root = 0.78,
	Back = { From = 0.24, To = 0.74, High = { { 0, 0.02 }, { 0.1, 0.055 }, { 0.6, 0.062 }, { 0.92, 0.06 }, { 1, 0.02 } }, Sweep = { 0.03, 0.05 } },
	Belly = { From = 0.48, To = 0.74, High = { { 0, 0.02 }, { 0.2, 0.05 }, { 0.9, 0.055 }, { 1, 0.02 } }, Sweep = { 0.03, 0.05 } },
	Tail = { Half = 0.125, Fork = 0.055, Tip = 2.6 },
	Side = { At = 0.25, High = -0.01, Long = 0.17, Broad = 0.09, Droop = 0.3 },
	Under = { At = 0.28, Long = 0.13 },
	Eye = { 0.135, 0.055, 0.018 },
	Gill = 0.23,
})
-- The Napoleon wrasse: deep, thick lips and a hump over the eyes.
Add({
	Name = "Napoleon",
	Top = { { 0, 0.02 }, { 0.03, 0.055 }, { 0.09, 0.115 }, { 0.15, 0.192 }, { 0.21, 0.222 }, { 0.32, 0.212 }, { 0.48, 0.19 }, { 0.64, 0.135 }, { 0.75, 0.09 }, { 0.82, 0.08 } },
	Bottom = { { 0, 0.024 }, { 0.03, 0.05 }, { 0.1, 0.105 }, { 0.22, 0.16 }, { 0.38, 0.185 }, { 0.54, 0.165 }, { 0.68, 0.1 }, { 0.82, 0.076 } },
	Wide = { { 0, 0.02 }, { 0.04, 0.045 }, { 0.14, 0.078 }, { 0.3, 0.092 }, { 0.56, 0.068 }, { 0.82, 0.02 } },
	Root = 0.81,
	Back = { From = 0.3, To = 0.77, High = { { 0, 0.02 }, { 0.12, 0.05 }, { 0.55, 0.06 }, { 0.85, 0.12 }, { 1, 0.03 } }, Sweep = { 0.03, 0.12 } },
	Belly = { From = 0.5, To = 0.77, High = { { 0, 0.02 }, { 0.2, 0.05 }, { 0.8, 0.12 }, { 1, 0.03 } }, Sweep = { 0.03, 0.12 } },
	Tail = { Half = 0.12, Fork = -0.03, Tip = 2 },
	Side = { At = 0.27, High = -0.03, Long = 0.16, Broad = 0.095, Droop = 0.35 },
	Under = { At = 0.29, Long = 0.15 },
	Eye = { 0.142, 0.075, 0.0155 },
	Gill = 0.25,
})
Add({
	Name = "Grouper",
	Top = { { 0, 0.01 }, { 0.05, 0.05 }, { 0.16, 0.105 }, { 0.3, 0.15 }, { 0.44, 0.15 }, { 0.6, 0.115 }, { 0.73, 0.075 }, { 0.8, 0.066 } },
	Bottom = { { 0, 0.03 }, { 0.05, 0.065 }, { 0.16, 0.11 }, { 0.3, 0.145 }, { 0.44, 0.145 }, { 0.6, 0.108 }, { 0.73, 0.07 }, { 0.8, 0.063 } },
	Wide = { { 0, 0.018 }, { 0.05, 0.042 }, { 0.17, 0.076 }, { 0.32, 0.084 }, { 0.56, 0.058 }, { 0.8, 0.018 } },
	Root = 0.79,
	Back = { From = 0.29, To = 0.76, High = { { 0, 0.02 }, { 0.12, 0.06 }, { 0.5, 0.06 }, { 0.8, 0.105 }, { 1, 0.04 } }, Sweep = { 0.03, 0.08 } },
	Belly = { From = 0.56, To = 0.75, High = { { 0, 0.03 }, { 0.55, 0.11 }, { 1, 0.04 } }, Sweep = { 0.05, 0.07 } },
	Tail = { Half = 0.125, Fork = -0.045, Tip = 2 },
	Side = { At = 0.29, High = -0.045, Long = 0.17, Broad = 0.11, Droop = 0.5 },
	Under = { At = 0.3, Long = 0.14 },
	Eye = { 0.135, 0.062, 0.021 },
	Gill = 0.28,
})
-- The bigeye trevally: a thin root with a wide fork behind it.
Add({
	Name = "Jack",
	Top = { { 0, 0.006 }, { 0.05, 0.052 }, { 0.14, 0.108 }, { 0.28, 0.145 }, { 0.42, 0.142 }, { 0.58, 0.092 }, { 0.72, 0.026 }, { 0.8, 0.017 } },
	Bottom = { { 0, 0.006 }, { 0.05, 0.05 }, { 0.14, 0.095 }, { 0.28, 0.13 }, { 0.42, 0.132 }, { 0.58, 0.088 }, { 0.72, 0.025 }, { 0.8, 0.016 } },
	Wide = { { 0, 0.005 }, { 0.05, 0.03 }, { 0.18, 0.055 }, { 0.34, 0.06 }, { 0.56, 0.04 }, { 0.8, 0.012 } },
	Root = 0.79,
	Back = { From = 0.42, To = 0.72, High = { { 0, 0.03 }, { 0.1, 0.095 }, { 0.25, 0.06 }, { 0.5, 0.03 }, { 1, 0.018 } }, Sweep = { 0.07, 0.03 } },
	Belly = { From = 0.45, To = 0.72, High = { { 0, 0.03 }, { 0.1, 0.08 }, { 0.25, 0.05 }, { 0.5, 0.028 }, { 1, 0.018 } }, Sweep = { 0.07, 0.03 } },
	Tail = { Half = 0.19, Fork = 0.17, Tip = 1.15 },
	Side = { At = 0.26, High = -0.02, Long = 0.24, Broad = 0.04, Droop = 0.35 },
	Under = { At = 0.28, Long = 0.08 },
	Eye = { 0.105, 0.03, 0.032 },
	Gill = 0.23,
})
-- The glassy sweeper: a deep chest, a long low fin under a body that runs out thin, and great eyes.
Add({
	Name = "Sweeper",
	Top = { { 0, 0.01 }, { 0.05, 0.06 }, { 0.16, 0.112 }, { 0.3, 0.125 }, { 0.46, 0.105 }, { 0.62, 0.068 }, { 0.78, 0.035 } },
	Bottom = { { 0, 0.012 }, { 0.05, 0.06 }, { 0.16, 0.14 }, { 0.3, 0.185 }, { 0.42, 0.155 }, { 0.58, 0.08 }, { 0.78, 0.032 } },
	Wide = { { 0, 0.006 }, { 0.05, 0.03 }, { 0.17, 0.055 }, { 0.3, 0.056 }, { 0.54, 0.034 }, { 0.78, 0.01 } },
	Root = 0.77,
	Back = { From = 0.3, To = 0.46, High = { { 0, 0.05 }, { 0.25, 0.14 }, { 1, 0.03 } }, Sweep = { 0.05, 0.04 } },
	Belly = { From = 0.4, To = 0.76, High = { { 0, 0.03 }, { 0.12, 0.075 }, { 1, 0.025 } }, Sweep = { 0.05, 0.03 } },
	Tail = { Half = 0.13, Fork = 0.09, Tip = 1.5 },
	Side = { At = 0.27, High = -0.02, Long = 0.19, Broad = 0.05, Droop = 0.2 },
	Under = { At = 0.27, Long = 0.09 },
	Eye = { 0.12, 0.03, 0.05 },
	Gill = 0.25,
})
Add({
	Name = "Clown",
	Top = { { 0, 0.008 }, { 0.04, 0.05 }, { 0.12, 0.108 }, { 0.25, 0.155 }, { 0.4, 0.165 }, { 0.56, 0.138 }, { 0.7, 0.092 }, { 0.78, 0.076 } },
	Bottom = { { 0, 0.01 }, { 0.04, 0.05 }, { 0.12, 0.105 }, { 0.25, 0.155 }, { 0.4, 0.168 }, { 0.56, 0.138 }, { 0.7, 0.09 }, { 0.78, 0.074 } },
	Wide = { { 0, 0.006 }, { 0.04, 0.034 }, { 0.14, 0.07 }, { 0.3, 0.082 }, { 0.55, 0.06 }, { 0.78, 0.018 } },
	Root = 0.77,
	Back = { From = 0.25, To = 0.745, High = { { 0, 0.02 }, { 0.12, 0.066 }, { 0.36, 0.07 }, { 0.54, 0.046 }, { 0.78, 0.115 }, { 0.92, 0.1 }, { 1, 0.04 } }, Sweep = { 0.02, 0.07 } },
	Belly = { From = 0.53, To = 0.74, High = { { 0, 0.03 }, { 0.5, 0.105 }, { 0.85, 0.09 }, { 1, 0.04 } }, Sweep = { 0.05, 0.07 } },
	Tail = { Half = 0.125, Fork = -0.07, Tip = 2 },
	Side = { At = 0.275, High = -0.03, Long = 0.165, Broad = 0.13, Droop = 0.35 },
	Under = { At = 0.29, Long = 0.15 },
	Eye = { 0.125, 0.045, 0.027 },
	Gill = 0.25,
})

-- The snapper with four blue lines, and the silverside, a splinter of light.
Add({
	Name = "Snapper",
	Top = { { 0, 0.01 }, { 0.05, 0.048 }, { 0.15, 0.108 }, { 0.28, 0.148 }, { 0.42, 0.142 }, { 0.58, 0.1 }, { 0.71, 0.052 }, { 0.79, 0.044 } },
	Bottom = { { 0, 0.016 }, { 0.05, 0.042 }, { 0.15, 0.09 }, { 0.28, 0.128 }, { 0.42, 0.13 }, { 0.58, 0.096 }, { 0.71, 0.05 }, { 0.79, 0.043 } },
	Wide = { { 0, 0.008 }, { 0.05, 0.03 }, { 0.17, 0.06 }, { 0.32, 0.066 }, { 0.56, 0.046 }, { 0.79, 0.014 } },
	Root = 0.78,
	Under = { At = 0.3, Long = 0.13 },
	Eye = { 0.12, 0.04, 0.027 },
	Gill = 0.25,
}, "Fusilier")
Add({
	Name = "Silverside",
	Top = { { 0, 0.004 }, { 0.05, 0.028 }, { 0.16, 0.056 }, { 0.34, 0.07 }, { 0.5, 0.066 }, { 0.65, 0.044 }, { 0.76, 0.024 }, { 0.81, 0.022 } },
	Bottom = { { 0, 0.004 }, { 0.05, 0.03 }, { 0.16, 0.064 }, { 0.34, 0.082 }, { 0.5, 0.074 }, { 0.65, 0.046 }, { 0.76, 0.024 }, { 0.81, 0.022 } },
	Eye = { 0.085, 0.01, 0.028 },
}, "Fusilier")

Species.Kinds = kinds

-- The numbers of the kinds as names, and where the eyes and gills are, for the shader.
function Species.Constants(): string
	local list: { Kind } = {}
	for _, kind in kinds do
		table.insert(list, kind)
	end
	table.sort(list, function(a: Kind, b: Kind): boolean
		return a.Index < b.Index
	end)
	local words, marks = {}, {}
	for _, kind in list do
		table.insert(words, `#define {string.upper(kind.Name)} {kind.Index}`)
		table.insert(marks, string.format("vec4(%.4f, %.4f, %.4f, %.4f)", kind.Eye[1], kind.Eye[2], kind.Eye[3], kind.Gill))
	end
	return `{table.concat(words, "\n")}\nconst vec4 MARKS[{#list}] = vec4[{#list}]({table.concat(marks, ", ")});\n`
end

return Species
