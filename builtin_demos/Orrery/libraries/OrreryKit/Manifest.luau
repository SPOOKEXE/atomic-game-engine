--!strict
-- Made by builtin_demos/Orrery/source/manifest.py from the glb files. Do not edit.

export type Piece = { Mesh: string, Look: string, Middle: Vector3, Size: Vector3 }

local Manifest: { [string]: { Piece } } = {
	["beam1"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/beam1__Marble.amesh", Look = "Marble", Middle = Vector3.new(0, 7.45, 21.938), Size = Vector3.new(7.9185, 0.8999, 1.7251) },
	},
	["beam2"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/beam2__Marble.amesh", Look = "Marble", Middle = Vector3.new(-0.84619, 7.45, 21.938), Size = Vector3.new(6.2261, 0.8999, 1.7251) },
	},
	["dome"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/dome__Shield.amesh", Look = "Shield", Middle = Vector3.new(0, 0.5, 0), Size = Vector3.new(2, 1, 2) },
	},
	["drum4"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/drum4__Marble.amesh", Look = "Marble", Middle = Vector3.new(-0.09729, 0, 0), Size = Vector3.new(2.2053, 1.5601, 1.5601) },
	},
	["drum5"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/drum5__Marble.amesh", Look = "Marble", Middle = Vector3.new(-0.09314, 0, 0), Size = Vector3.new(2.2136, 1.5601, 1.5601) },
	},
	["floor"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/floor__Dial.amesh", Look = "Dial", Middle = Vector3.new(0, 0, 0), Size = Vector3.new(52, 0.0001, 52) },
	},
	["glass1"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/glass1__Glass.amesh", Look = "Glass", Middle = Vector3.new(0.0025635, 0.38293, 0.057251), Size = Vector3.new(0.59448, 0.84839, 0.58667) },
	},
	["glass2"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/glass2__Glass.amesh", Look = "Glass", Middle = Vector3.new(0.010864, 0.40845, 0.020752), Size = Vector3.new(0.59985, 0.89697, 0.72412) },
	},
	["glass3"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/glass3__Glass.amesh", Look = "Glass", Middle = Vector3.new(-0.062744, 0.38037, -0.0083008), Size = Vector3.new(0.69629, 0.8374, 0.63135) },
	},
	["hoop1"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/hoop1__Brass.amesh", Look = "Brass", Middle = Vector3.new(0, 0, 0), Size = Vector3.new(13.02, 0.75, 13.02) },
	},
	["hoop2"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/hoop2__Brass.amesh", Look = "Brass", Middle = Vector3.new(0, 0, 0), Size = Vector3.new(11.432, 0.33984, 11.432) },
	},
	["hoop3"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/hoop3__Brass.amesh", Look = "Brass", Middle = Vector3.new(0, 0, 0), Size = Vector3.new(9.1802, 0.5498, 9.1802) },
	},
	["hoop4"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/hoop4__Brass.amesh", Look = "Brass", Middle = Vector3.new(0, 0, 0), Size = Vector3.new(6.8794, 0.2002, 6.8794) },
	},
	["horn"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/horn__Flame.amesh", Look = "Flame", Middle = Vector3.new(0, 0.5, 0), Size = Vector3.new(5.2002, 1, 5.2002) },
	},
	["orb"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/orb__Marble.amesh", Look = "Marble", Middle = Vector3.new(0, 0, 0), Size = Vector3.new(2, 2, 2) },
	},
	["peaks"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/peaks__Peaks.amesh", Look = "Peaks", Middle = Vector3.new(0, 43.076, 0), Size = Vector3.new(5200, 724.96, 5200) },
	},
	["pillar"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/pillar__Marble.amesh", Look = "Marble", Middle = Vector3.new(0, 3.5, 0), Size = Vector3.new(1.5601, 7, 1.5601) },
	},
	["pole"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/pole__Brass.amesh", Look = "Brass", Middle = Vector3.new(0.00012207, 7.651, 0), Size = Vector3.new(13.242, 8.7019, 13.242) },
	},
	["rib1"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/rib1__Bronze.amesh", Look = "Bronze", Middle = Vector3.new(0, 15.527, 11.613), Size = Vector3.new(0.68018, 15.275, 21.861) },
	},
	["rib2"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/rib2__Bronze.amesh", Look = "Bronze", Middle = Vector3.new(0.14233, 13.885, 17.396), Size = Vector3.new(0.96484, 11.99, 10.295) },
	},
	["rib3"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/rib3__Bronze.amesh", Look = "Bronze", Middle = Vector3.new(0, 11.688, 20.459), Size = Vector3.new(0.68018, 7.594, 4.1702) },
	},
	["rock1"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/rock1__Rock.amesh", Look = "Rock", Middle = Vector3.new(-0.034058, 0.10571, 0.010742), Size = Vector3.new(1.7996, 1.6855, 1.9575) },
	},
	["rock2"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/rock2__Rock.amesh", Look = "Rock", Middle = Vector3.new(-0.036377, 0.016968, -0.089355), Size = Vector3.new(2.4204, 1.3054, 1.5361) },
	},
	["rock3"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/rock3__Rock.amesh", Look = "Rock", Middle = Vector3.new(0.0059814, 0.065796, -0.060913), Size = Vector3.new(1.4846, 2.4065, 1.4827) },
	},
	["shard1"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/shard1__Rock.amesh", Look = "Rock", Middle = Vector3.new(-0.17432, 0.035156, 0.0271), Size = Vector3.new(1.9644, 1.1533, 1.5176) },
	},
	["shard2"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/shard2__Rock.amesh", Look = "Rock", Middle = Vector3.new(0.018433, 0.050781, -0.036133), Size = Vector3.new(1.5168, 1.9971, 1.0317) },
	},
	["spike"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/spike__Glass.amesh", Look = "Glass", Middle = Vector3.new(0.01001, 0.43896, -0.072144), Size = Vector3.new(0.62012, 1.1221, 0.45581) },
	},
	["staff"] = {
		{ Mesh = "demoassets/Orrery/mesh/mage/staff__Silver.amesh", Look = "Silver", Middle = Vector3.new(0.0040894, -0.26672, 0.0030212), Size = Vector3.new(0.082886, 1.5465, 0.069397) },
		{ Mesh = "demoassets/Orrery/mesh/mage/staff__Stone.amesh", Look = "Stone", Middle = Vector3.new(0.010864, 0.68954, 0.0007019), Size = Vector3.new(0.082153, 0.15887, 0.079773) },
		{ Mesh = "demoassets/Orrery/mesh/mage/staff__Wood.amesh", Look = "Wood", Middle = Vector3.new(0.00012207, -0.077057, -0.00091553), Size = Vector3.new(0.229, 1.8867, 0.2262) },
	},
	["stand"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/stand__Marble.amesh", Look = "Marble", Middle = Vector3.new(0, 1.65, 0), Size = Vector3.new(8.7998, 3.3, 8.7998) },
	},
	["steps"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/steps__Marble.amesh", Look = "Marble", Middle = Vector3.new(0, -1.1, 0), Size = Vector3.new(58.4, 2.2, 58.4) },
	},
	["stump1"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/stump1__Marble.amesh", Look = "Marble", Middle = Vector3.new(0, 1.1971, 0), Size = Vector3.new(1.5601, 2.3943, 1.5601) },
	},
	["stump2"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/stump2__Marble.amesh", Look = "Marble", Middle = Vector3.new(0, 2.0846, 0), Size = Vector3.new(1.5601, 4.1692, 1.5601) },
	},
	["stump3"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/stump3__Marble.amesh", Look = "Marble", Middle = Vector3.new(0, 2.9258, 0), Size = Vector3.new(1.5601, 5.8516, 1.5601) },
	},
	["summit"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/summit__Rock.amesh", Look = "Rock", Middle = Vector3.new(0, -39.138, 0), Size = Vector3.new(216.46, 75.291, 216.46) },
	},
	["tube"] = {
		{ Mesh = "demoassets/Orrery/mesh/set/tube__Flame.amesh", Look = "Flame", Middle = Vector3.new(0, 0.5, 0), Size = Vector3.new(2, 1, 2) },
	},
}

return Manifest
