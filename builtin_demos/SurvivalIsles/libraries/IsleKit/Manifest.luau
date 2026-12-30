--!strict
-- Made by source/kit/make.py from the glb files. Do not edit.

export type Piece = { Mesh: string, Material: string, Middle: Vector3, Size: Vector3, Triangles: number }

local Manifest: { [string]: { Piece } } = {
	["beam/plate"] = {
		{ Mesh = "beam/plate__Wood", Material = "Wood", Middle = Vector3.new(0, 0, 0), Size = Vector3.new(2, 0.16296, 0.12207), Triangles = 28 },
	},
	["beam/pole"] = {
		{ Mesh = "beam/pole__Endgrain", Material = "Endgrain", Middle = Vector3.new(0.013, 0.5, -0.00048828), Size = Vector3.new(1.0072, 1, 1.0143), Triangles = 14 },
		{ Mesh = "beam/pole__Wood", Material = "Wood", Middle = Vector3.new(0.013, 0.5, -0.00048828), Size = Vector3.new(1.0072, 1, 1.0143), Triangles = 18 },
	},
	["beam/post"] = {
		{ Mesh = "beam/post__Wood", Material = "Wood", Middle = Vector3.new(0, 1.1, 0), Size = Vector3.new(0.88892, 2.2, 0.12207), Triangles = 100 },
	},
	["beam/post_end"] = {
		{ Mesh = "beam/post_end__Paint", Material = "Paint", Middle = Vector3.new(0.19165, 1.1, 0), Size = Vector3.new(0.50562, 2.2, 0.12122), Triangles = 72 },
	},
	["beam/post_painted"] = {
		{ Mesh = "beam/post_painted__Paint", Material = "Paint", Middle = Vector3.new(0, 1.1, 0), Size = Vector3.new(0.88892, 2.2, 0.12219), Triangles = 100 },
	},
	["beam/tie_4"] = {
		{ Mesh = "beam/tie_4__Wood", Material = "Wood", Middle = Vector3.new(0, 0.80582, 0), Size = Vector3.new(4, 1.7484, 0.13928), Triangles = 144 },
	},
	["beam/tie_6"] = {
		{ Mesh = "beam/tie_6__Wood", Material = "Wood", Middle = Vector3.new(0, 1.2543, 0), Size = Vector3.new(6, 2.6515, 0.14246), Triangles = 144 },
	},
	["beam/tie_8"] = {
		{ Mesh = "beam/tie_8__Wood", Material = "Wood", Middle = Vector3.new(0, 1.7042, 0), Size = Vector3.new(8, 3.5515, 0.14148), Triangles = 144 },
	},
	["beam/timber"] = {
		{ Mesh = "beam/timber__Wood", Material = "Wood", Middle = Vector3.new(0, 0.5, 0), Size = Vector3.new(1, 1, 1), Triangles = 28 },
	},
	["bridge/abutment"] = {
		{ Mesh = "bridge/abutment__Rubble", Material = "Rubble", Middle = Vector3.new(0, -1.65, -0.79999), Size = Vector3.new(4.2, 2.5, 1.6), Triangles = 10 },
		{ Mesh = "bridge/abutment__Stone", Material = "Stone", Middle = Vector3.new(0, -1.5576, -0.73929), Size = Vector3.new(4.5, 2.6731, 1.7075), Triangles = 3790 },
	},
	["bridge/abutment_low"] = {
		{ Mesh = "bridge/abutment_low__Rubble", Material = "Rubble", Middle = Vector3.new(0, -1.65, -0.79999), Size = Vector3.new(4.2, 2.5, 1.6), Triangles = 10 },
		{ Mesh = "bridge/abutment_low__Stone", Material = "Stone", Middle = Vector3.new(-0.0045471, -1.6505, -0.74042), Size = Vector3.new(4.4243, 2.489, 1.7048), Triangles = 4104 },
	},
	["bridge/bent"] = {
		{ Mesh = "bridge/bent__Endgrain", Material = "Endgrain", Middle = Vector3.new(0.0016174, -2.6212, 0.00076294), Size = Vector3.new(3.7814, 3.9985, 0.30475), Triangles = 56 },
		{ Mesh = "bridge/bent__Wood", Material = "Wood", Middle = Vector3.new(0, -2.5062, 0), Size = Vector3.new(3.8, 4.2286, 0.42004), Triangles = 228 },
	},
	["bridge/deck_a"] = {
		{ Mesh = "bridge/deck_a__Wood", Material = "Wood", Middle = Vector3.new(0.00012207, -0.17752, 0), Size = Vector3.new(3.3594, 0.42499, 3), Triangles = 628 },
	},
	["bridge/deck_broken"] = {
		{ Mesh = "bridge/deck_broken__Wood", Material = "Wood", Middle = Vector3.new(-0.00076294, -0.17752, 0), Size = Vector3.new(3.3458, 0.42499, 3), Triangles = 532 },
	},
	["bridge/rail"] = {
		{ Mesh = "bridge/rail__Wood", Material = "Wood", Middle = Vector3.new(1.9009, 0.38257, -0.032349), Size = Vector3.new(0.5719, 1.5652, 3.0647), Triangles = 200 },
	},
	["bridge/truss"] = {
		{ Mesh = "bridge/truss__Rust", Material = "Rust", Middle = Vector3.new(1.85, 0.875, -1.5), Size = Vector3.new(0.23004, 2.71, 0.33997), Triangles = 56 },
		{ Mesh = "bridge/truss__Wood", Material = "Wood", Middle = Vector3.new(1.85, 0.85999, -0.042511), Size = Vector3.new(0.20001, 2.72, 3.085), Triangles = 140 },
	},
	["bridge/truss_end"] = {
		{ Mesh = "bridge/truss_end__Wood", Material = "Wood", Middle = Vector3.new(1.85, 0.84741, -0.061768), Size = Vector3.new(0.20001, 2.6948, 3.1235), Triangles = 112 },
	},
	["camp/bedroll"] = {
		{ Mesh = "camp/bedroll__Cloth", Material = "Cloth", Middle = Vector3.new(0, 0.12766, -0.045166), Size = Vector3.new(0.68005, 0.26471, 1.7097), Triangles = 232 },
	},
	["camp/fire"] = {
		{ Mesh = "camp/fire__Bark", Material = "Bark", Middle = Vector3.new(0.0016785, 0.14163, 0.0025024), Size = Vector3.new(0.74066, 0.26813, 0.74011), Triangles = 84 },
		{ Mesh = "camp/fire__Cloth", Material = "Cloth", Middle = Vector3.new(-0.0062866, 0.0032654, -0.0016479), Size = Vector3.new(1.0059, 0.13678, 0.93152), Triangles = 112 },
		{ Mesh = "camp/fire__Endgrain", Material = "Endgrain", Middle = Vector3.new(0.0016785, 0.14163, 0.0025024), Size = Vector3.new(0.74066, 0.26813, 0.74011), Triangles = 60 },
		{ Mesh = "camp/fire__Stone", Material = "Stone", Middle = Vector3.new(-0.011261, 0.063873, -0.0074158), Size = Vector3.new(1.3148, 0.21307, 1.2853), Triangles = 792 },
	},
	["camp/hides"] = {
		{ Mesh = "camp/hides__Bark", Material = "Bark", Middle = Vector3.new(-9.1553e-05, 0.79993, -0.12222), Size = Vector3.new(1.8013, 2.2076, 0.31085), Triangles = 112 },
		{ Mesh = "camp/hides__Cloth", Material = "Cloth", Middle = Vector3.new(0, 1.01, -0.1228), Size = Vector3.new(1, 1.22, 0.16663), Triangles = 28 },
		{ Mesh = "camp/hides__Endgrain", Material = "Endgrain", Middle = Vector3.new(-9.1553e-05, 0.79993, -0.12222), Size = Vector3.new(1.8013, 2.2076, 0.31085), Triangles = 40 },
		{ Mesh = "camp/hides__Rope", Material = "Rope", Middle = Vector3.new(-9.1553e-05, 0.99072, -0.10931), Size = Vector3.new(1.554, 1.4836, 0.18237), Triangles = 48 },
	},
	["camp/spit"] = {
		{ Mesh = "camp/spit__Bark", Material = "Bark", Middle = Vector3.new(-3.0518e-05, 0.46289, 6.1035e-05), Size = Vector3.new(1.9003, 1.3258, 0.18335), Triangles = 88 },
		{ Mesh = "camp/spit__Endgrain", Material = "Endgrain", Middle = Vector3.new(-3.0518e-05, 0.46289, 6.1035e-05), Size = Vector3.new(1.9003, 1.3258, 0.18335), Triangles = 48 },
		{ Mesh = "camp/spit__Rust", Material = "Rust", Middle = Vector3.new(0, 0.72, 0), Size = Vector3.new(0.32178, 0.60004, 0.32996), Triangles = 220 },
	},
	["camp/tarp"] = {
		{ Mesh = "camp/tarp__Bark", Material = "Bark", Middle = Vector3.new(-0.00012207, 0.90073, -0.058685), Size = Vector3.new(3.2017, 2.4048, 2.5884), Triangles = 140 },
		{ Mesh = "camp/tarp__Cloth", Material = "Cloth", Middle = Vector3.new(0, 1.5369, -0.0018005), Size = Vector3.new(3, 1.0936, 2.7), Triangles = 320 },
		{ Mesh = "camp/tarp__Endgrain", Material = "Endgrain", Middle = Vector3.new(-0.00012207, 0.89957, -0.050171), Size = Vector3.new(3.2017, 2.4025, 2.5714), Triangles = 50 },
		{ Mesh = "camp/tarp__Rope", Material = "Rope", Middle = Vector3.new(9.1553e-05, 1.025, 1.8), Size = Vector3.new(4.3632, 2.0571, 1.2122), Triangles = 24 },
	},
	["camp/tent"] = {
		{ Mesh = "camp/tent__Cloth", Material = "Cloth", Middle = Vector3.new(0.00012207, 0.80511, 0.074921), Size = Vector3.new(2.1333, 1.5985, 2.5887), Triangles = 1152 },
		{ Mesh = "camp/tent__Endgrain", Material = "Endgrain", Middle = Vector3.new(0.00027466, 0.73355, 0), Size = Vector3.new(3.3839, 1.7729, 2.8), Triangles = 66 },
		{ Mesh = "camp/tent__Rope", Material = "Rope", Middle = Vector3.new(0.00012207, 0.20999, -0.00021362), Size = Vector3.new(3.3052, 0.4306, 2.6514), Triangles = 72 },
		{ Mesh = "camp/tent__Wood", Material = "Wood", Middle = Vector3.new(0.00027466, 0.73355, 0), Size = Vector3.new(3.3839, 1.7729, 2.8), Triangles = 102 },
	},
	["chimney/foot"] = {
		{ Mesh = "chimney/foot__Mortar", Material = "Mortar", Middle = Vector3.new(0, 0.75, 0), Size = Vector3.new(1.4, 3.7, 0.80005), Triangles = 20 },
		{ Mesh = "chimney/foot__Stone", Material = "Stone", Middle = Vector3.new(-0.0013428, 0.74997, -0.0036926), Size = Vector3.new(1.5476, 3.6895, 0.94452), Triangles = 3696 },
	},
	["chimney/head"] = {
		{ Mesh = "chimney/head__Mortar", Material = "Mortar", Middle = Vector3.new(0, 0.35001, 0), Size = Vector3.new(0.69995, 0.70001, 0.69995), Triangles = 8 },
		{ Mesh = "chimney/head__Rust", Material = "Rust", Middle = Vector3.new(0, 1, 0), Size = Vector3.new(0.30005, 0.35999, 0.30005), Triangles = 120 },
		{ Mesh = "chimney/head__Stone", Material = "Stone", Middle = Vector3.new(0, 0.42535, 0), Size = Vector3.new(0.93994, 0.83923, 0.94006), Triangles = 518 },
	},
	["chimney/hearth"] = {
		{ Mesh = "chimney/hearth__Bark", Material = "Bark", Middle = Vector3.new(-0.029663, 0.1463, 0.30502), Size = Vector3.new(0.53784, 0.13696, 0.29535), Triangles = 56 },
		{ Mesh = "chimney/hearth__Endgrain", Material = "Endgrain", Middle = Vector3.new(-0.029663, 0.1463, 0.30502), Size = Vector3.new(0.53784, 0.13696, 0.29535), Triangles = 40 },
		{ Mesh = "chimney/hearth__Rust", Material = "Rust", Middle = Vector3.new(0, 0.5, 0.049988), Size = Vector3.new(0.92004, 1, 0.001), Triangles = 2 },
		{ Mesh = "chimney/hearth__Stone", Material = "Stone", Middle = Vector3.new(0, 0.59546, 0.47574), Size = Vector3.new(1.6, 1.2316, 1.0416), Triangles = 112 },
		{ Mesh = "chimney/hearth__Wood", Material = "Wood", Middle = Vector3.new(0, 1.26, 0.32001), Size = Vector3.new(1.8, 0.089966, 0.78003), Triangles = 28 },
	},
	["chimney/pipe"] = {
		{ Mesh = "chimney/pipe__Rust", Material = "Rust", Middle = Vector3.new(0, 0.67001, 0), Size = Vector3.new(0.33997, 1.34, 0.33997), Triangles = 108 },
	},
	["chimney/shaft"] = {
		{ Mesh = "chimney/shaft__Mortar", Material = "Mortar", Middle = Vector3.new(0, 1.3, 0), Size = Vector3.new(0.76001, 2.6, 0.76001), Triangles = 8 },
		{ Mesh = "chimney/shaft__Stone", Material = "Stone", Middle = Vector3.new(9.1553e-05, 1.3, -0.00094604), Size = Vector3.new(0.91144, 2.5899, 0.9046), Triangles = 2090 },
	},
	["corner/lap"] = {
		{ Mesh = "corner/lap__Paint", Material = "Paint", Middle = Vector3.new(-0.031006, 1.235, -0.031006), Size = Vector3.new(0.17798, 2.73, 0.17798), Triangles = 40 },
		{ Mesh = "corner/lap__Wood", Material = "Wood", Middle = Vector3.new(-0.059998, 1.3, -0.059998), Size = Vector3.new(0.12, 2.6, 0.12), Triangles = 28 },
	},
	["corner/log"] = {
		{ Mesh = "corner/log__Endgrain", Material = "Endgrain", Middle = Vector3.new(0.0049438, 1.3023, 0.00088501), Size = Vector3.new(0.52344, 2.6147, 0.51862), Triangles = 88 },
		{ Mesh = "corner/log__Wood", Material = "Wood", Middle = Vector3.new(-0.016663, 1.3018, -0.019897), Size = Vector3.new(0.56665, 2.6205, 0.56018), Triangles = 220 },
	},
	["corner/plank"] = {
		{ Mesh = "corner/plank__Paint", Material = "Paint", Middle = Vector3.new(-0.031006, 1.235, -0.031006), Size = Vector3.new(0.17798, 2.73, 0.17798), Triangles = 40 },
		{ Mesh = "corner/plank__Wood", Material = "Wood", Middle = Vector3.new(-0.059998, 1.3, -0.059998), Size = Vector3.new(0.12, 2.6, 0.12), Triangles = 28 },
	},
	["corner/stone"] = {
		{ Mesh = "corner/stone__Stone", Material = "Stone", Middle = Vector3.new(-0.18814, 1.2993, -0.18802), Size = Vector3.new(0.52374, 2.5912, 0.52399), Triangles = 224 },
	},
	["door/barn"] = {
		{ Mesh = "door/barn__Paint", Material = "Paint", Middle = Vector3.new(0.49008, 1.215, 0.026001), Size = Vector3.new(0.97516, 2.37, 0.052002), Triangles = 340 },
		{ Mesh = "door/barn__Rust", Material = "Rust", Middle = Vector3.new(0.34201, 1.215, 0.053009), Size = Vector3.new(0.716, 2.19, 0.020203), Triangles = 80 },
	},
	["door/frame"] = {
		{ Mesh = "door/frame__Paint", Material = "Paint", Middle = Vector3.new(0, 1.1, -0.0050049), Size = Vector3.new(1.34, 2.24, 0.22998), Triangles = 172 },
		{ Mesh = "door/frame__Wood", Material = "Wood", Middle = Vector3.new(0, 0.011993, -0.029999), Size = Vector3.new(1.1, 0.034973, 0.22003), Triangles = 28 },
	},
	["door/frame_deep"] = {
		{ Mesh = "door/frame_deep__Paint", Material = "Paint", Middle = Vector3.new(0, 1.0262, -0.255), Size = Vector3.new(1.005, 2.0525, 0.13), Triangles = 84 },
		{ Mesh = "door/frame_deep__Wood", Material = "Wood", Middle = Vector3.new(0, 0.011993, -0.23001), Size = Vector3.new(1.1, 0.034973, 0.22003), Triangles = 28 },
	},
	["door/panel"] = {
		{ Mesh = "door/panel__Paint", Material = "Paint", Middle = Vector3.new(0.45001, 1, 0), Size = Vector3.new(0.89001, 1.96, 0.045044), Triangles = 392 },
		{ Mesh = "door/panel__Rust", Material = "Rust", Middle = Vector3.new(0.82999, 0.98001, 0), Size = Vector3.new(0.054993, 0.054993, 0.14001), Triangles = 200 },
	},
	["door/plank"] = {
		{ Mesh = "door/plank__Paint", Material = "Paint", Middle = Vector3.new(0.45087, 1, -0.012024), Size = Vector3.new(0.88757, 1.96, 0.052002), Triangles = 260 },
		{ Mesh = "door/plank__Rust", Material = "Rust", Middle = Vector3.new(0.40591, 1.02, 0.030426), Size = Vector3.new(0.84296, 1.52, 0.054626), Triangles = 124 },
	},
	["door/plank_broken"] = {
		{ Mesh = "door/plank_broken__Paint", Material = "Paint", Middle = Vector3.new(0.45053, 1, -0.012024), Size = Vector3.new(0.88739, 1.96, 0.052002), Triangles = 240 },
		{ Mesh = "door/plank_broken__Rust", Material = "Rust", Middle = Vector3.new(0.40567, 1.02, 0.030701), Size = Vector3.new(0.8432, 1.52, 0.054077), Triangles = 124 },
	},
	["fence/dyke_a"] = {
		{ Mesh = "fence/dyke_a__Rubble", Material = "Rubble", Middle = Vector3.new(0, 0.41074, 0), Size = Vector3.new(2, 1.4185, 0.71973), Triangles = 48 },
		{ Mesh = "fence/dyke_a__Stone", Material = "Stone", Middle = Vector3.new(-0.0015564, 0.52646, -0.0005188), Size = Vector3.new(1.9926, 1.6392, 0.87421), Triangles = 2276 },
	},
	["fence/dyke_b"] = {
		{ Mesh = "fence/dyke_b__Rubble", Material = "Rubble", Middle = Vector3.new(0, 0.41074, 0), Size = Vector3.new(2, 1.4185, 0.71973), Triangles = 48 },
		{ Mesh = "fence/dyke_b__Stone", Material = "Stone", Middle = Vector3.new(-0.0065918, 0.53387, 0.01181), Size = Vector3.new(2.0117, 1.6547, 0.85687), Triangles = 2518 },
	},
	["fence/dyke_broken"] = {
		{ Mesh = "fence/dyke_broken__Rubble", Material = "Rubble", Middle = Vector3.new(0, 0.40979, 0), Size = Vector3.new(2, 1.4166, 0.71973), Triangles = 48 },
		{ Mesh = "fence/dyke_broken__Stone", Material = "Stone", Middle = Vector3.new(-0.0012207, 0.52191, -0.045868), Size = Vector3.new(2.0015, 1.6304, 2.0557), Triangles = 2184 },
	},
	["fence/dyke_corner"] = {
		{ Mesh = "fence/dyke_corner__Stone", Material = "Stone", Middle = Vector3.new(0.0016174, 0.59402, -0.00048828), Size = Vector3.new(0.75995, 1.7875, 0.76636), Triangles = 502 },
	},
	["fence/dyke_end"] = {
		{ Mesh = "fence/dyke_end__Rubble", Material = "Rubble", Middle = Vector3.new(-0.049988, 0.41074, 0), Size = Vector3.new(1.9, 1.4185, 0.71973), Triangles = 48 },
		{ Mesh = "fence/dyke_end__Stone", Material = "Stone", Middle = Vector3.new(-0.022491, 0.52539, 0.0029297), Size = Vector3.new(1.962, 1.6416, 0.88208), Triangles = 2114 },
	},
	["fence/gate"] = {
		{ Mesh = "fence/gate__Rust", Material = "Rust", Middle = Vector3.new(0.23499, 0.65002, 0.056), Size = Vector3.new(0.53003, 0.73999, 0.0060425), Triangles = 40 },
		{ Mesh = "fence/gate__Wood", Material = "Wood", Middle = Vector3.new(0.95001, 0.63287, 0), Size = Vector3.new(1.88, 1.0258, 0.104), Triangles = 176 },
	},
	["fence/picket"] = {
		{ Mesh = "fence/picket__Paint", Material = "Paint", Middle = Vector3.new(-0.024994, 0.22501, 0.0014954), Size = Vector3.new(2.05, 1.65, 0.10297), Triangles = 354 },
	},
	["fence/post"] = {
		{ Mesh = "fence/post__Wood", Material = "Wood", Middle = Vector3.new(0.0092468, 0.25, 0), Size = Vector3.new(0.15924, 1.9015, 0.12976), Triangles = 60 },
	},
	["fence/rail_a"] = {
		{ Mesh = "fence/rail_a__Wood", Material = "Wood", Middle = Vector3.new(0, 0.25, -0.01001), Size = Vector3.new(2.2017, 1.9028, 0.15576), Triangles = 240 },
	},
	["fence/rail_b"] = {
		{ Mesh = "fence/rail_b__Wood", Material = "Wood", Middle = Vector3.new(-0.016815, 0.25, 0.039581), Size = Vector3.new(2.2338, 1.9012, 0.21747), Triangles = 240 },
	},
	["fence/rail_broken"] = {
		{ Mesh = "fence/rail_broken__Wood", Material = "Wood", Middle = Vector3.new(-0.01593, 0.25003, 0.042908), Size = Vector3.new(2.2329, 1.9023, 0.21533), Triangles = 180 },
	},
	["fence/wire"] = {
		{ Mesh = "fence/wire__Endgrain", Material = "Endgrain", Middle = Vector3.new(-1.0085, 0.2746, 0.0050049), Size = Vector3.new(0.11462, 1.7549, 0.11621), Triangles = 10 },
		{ Mesh = "fence/wire__Rust", Material = "Rust", Middle = Vector3.new(0, 0.64514, 0.050018), Size = Vector3.new(2.0001, 0.61865, 0.0089722), Triangles = 48 },
		{ Mesh = "fence/wire__Wood", Material = "Wood", Middle = Vector3.new(-1.0045, 0.2746, 0.02005), Size = Vector3.new(0.1225, 1.7549, 0.1463), Triangles = 28 },
	},
	["floor/deck_a"] = {
		{ Mesh = "floor/deck_a__Wood", Material = "Wood", Middle = Vector3.new(0.00036621, -0.1221, 0), Size = Vector3.new(2.0535, 0.2558, 2), Triangles = 256 },
	},
	["floor/deck_b"] = {
		{ Mesh = "floor/deck_b__Wood", Material = "Wood", Middle = Vector3.new(0.00015259, -0.12317, 0), Size = Vector3.new(2.056, 0.25366, 2), Triangles = 256 },
	},
	["floor/deck_broken"] = {
		{ Mesh = "floor/deck_broken__Wood", Material = "Wood", Middle = Vector3.new(-0.0022278, -0.12238, 0), Size = Vector3.new(2.055, 0.25525, 2), Triangles = 232 },
	},
	["floor/loft"] = {
		{ Mesh = "floor/loft__Wood", Material = "Wood", Middle = Vector3.new(0, -0.084991, 0), Size = Vector3.new(2, 0.16998, 2), Triangles = 332 },
	},
	["floor/room_a"] = {
		{ Mesh = "floor/room_a__Wood", Material = "Wood", Middle = Vector3.new(0, -0.084991, 0), Size = Vector3.new(2, 0.16998, 2), Triangles = 332 },
	},
	["floor/room_broken"] = {
		{ Mesh = "floor/room_broken__Wood", Material = "Wood", Middle = Vector3.new(0, -0.084991, 0), Size = Vector3.new(2, 0.16998, 2), Triangles = 520 },
	},
	["foot/corner"] = {
		{ Mesh = "foot/corner__Stone", Material = "Stone", Middle = Vector3.new(-0.13, -0.5759, -0.13), Size = Vector3.new(0.53467, 1.0471, 0.51685), Triangles = 84 },
	},
	["foot/ladder"] = {
		{ Mesh = "foot/ladder__Endgrain", Material = "Endgrain", Middle = Vector3.new(0.0012207, 1.4243, -0.33844), Size = Vector3.new(0.46216, 2.9629, 0.73816), Triangles = 20 },
		{ Mesh = "foot/ladder__Wood", Material = "Wood", Middle = Vector3.new(0, 1.4243, -0.33844), Size = Vector3.new(0.5, 2.9629, 0.73816), Triangles = 256 },
	},
	["foot/pile"] = {
		{ Mesh = "foot/pile__Endgrain", Material = "Endgrain", Middle = Vector3.new(0.0019226, -0.83014, -0.0039978), Size = Vector3.new(0.22406, 1.3495, 0.24042), Triangles = 14 },
		{ Mesh = "foot/pile__Stone", Material = "Stone", Middle = Vector3.new(0.0067444, -0.63229, 0.015656), Size = Vector3.new(0.59369, 0.3111, 0.52948), Triangles = 54 },
		{ Mesh = "foot/pile__Wood", Material = "Wood", Middle = Vector3.new(0.018433, -0.83014, -0.0053711), Size = Vector3.new(0.25708, 1.3495, 0.24316), Triangles = 36 },
	},
	["foot/stair"] = {
		{ Mesh = "foot/stair__Wood", Material = "Wood", Middle = Vector3.new(-0.027496, 1.7093, -1.15), Size = Vector3.new(0.935, 3.5814, 2.5764), Triangles = 364 },
	},
	["foot/step_stone"] = {
		{ Mesh = "foot/step_stone__Stone", Material = "Stone", Middle = Vector3.new(0.025757, -0.27951, 0.50128), Size = Vector3.new(1.6134, 0.52435, 1.0283), Triangles = 84 },
	},
	["foot/steps"] = {
		{ Mesh = "foot/steps__Wood", Material = "Wood", Middle = Vector3.new(0, -0.42001, 0.45001), Size = Vector3.new(1.241, 0.81635, 1.0442), Triangles = 160 },
	},
	["foot/steps_five"] = {
		{ Mesh = "foot/steps_five__Wood", Material = "Wood", Middle = Vector3.new(0, -0.57999, 0.72998), Size = Vector3.new(1.2411, 1.14, 1.5986), Triangles = 240 },
	},
	["foot/stone"] = {
		{ Mesh = "foot/stone__Rubble", Material = "Rubble", Middle = Vector3.new(0, -0.57498, -0.17502), Size = Vector3.new(2, 1.05, 0.45001), Triangles = 4 },
		{ Mesh = "foot/stone__Stone", Material = "Stone", Middle = Vector3.new(-9.1553e-05, -0.57477, 0.062958), Size = Vector3.new(1.9839, 1.0369, 0.085876), Triangles = 380 },
	},
	["foot/stone_half"] = {
		{ Mesh = "foot/stone_half__Rubble", Material = "Rubble", Middle = Vector3.new(0, -0.57498, -0.17502), Size = Vector3.new(1, 1.05, 0.45001), Triangles = 4 },
		{ Mesh = "foot/stone_half__Stone", Material = "Stone", Middle = Vector3.new(3.0518e-05, -0.57278, 0.065399), Size = Vector3.new(0.98627, 1.0333, 0.090759), Triangles = 418 },
	},
	["gable/coping_4"] = {
		{ Mesh = "gable/coping_4__Stone", Material = "Stone", Middle = Vector3.new(-0.041779, 0.80869, -0.25266), Size = Vector3.new(4.2105, 1.7635, 0.54559), Triangles = 792 },
	},
	["gable/lap_4"] = {
		{ Mesh = "gable/lap_4__Paint", Material = "Paint", Middle = Vector3.new(0, 0.82874, 0.029785), Size = Vector3.new(4.1398, 1.9695, 0.061157), Triangles = 380 },
		{ Mesh = "gable/lap_4__Wood", Material = "Wood", Middle = Vector3.new(0, 0.84, -0.049988), Size = Vector3.new(4.0803, 1.8892, 0.099976), Triangles = 168 },
	},
	["gable/lap_6"] = {
		{ Mesh = "gable/lap_6__Paint", Material = "Paint", Middle = Vector3.new(0, 1.2791, 0.029785), Size = Vector3.new(6.14, 2.8699, 0.061157), Triangles = 560 },
		{ Mesh = "gable/lap_6__Wood", Material = "Wood", Middle = Vector3.new(0, 1.29, -0.049988), Size = Vector3.new(6.0803, 2.7892, 0.099976), Triangles = 224 },
	},
	["gable/lap_6_window"] = {
		{ Mesh = "gable/lap_6_window__Paint", Material = "Paint", Middle = Vector3.new(0, 1.2783, 0.029785), Size = Vector3.new(6.14, 2.8684, 0.061157), Triangles = 720 },
		{ Mesh = "gable/lap_6_window__Wood", Material = "Wood", Middle = Vector3.new(0, 1.29, -0.049988), Size = Vector3.new(6.0803, 2.7892, 0.099976), Triangles = 196 },
	},
	["gable/lap_8"] = {
		{ Mesh = "gable/lap_8__Paint", Material = "Paint", Middle = Vector3.new(0, 1.7275, 0.029785), Size = Vector3.new(8.14, 3.7667, 0.061157), Triangles = 720 },
		{ Mesh = "gable/lap_8__Wood", Material = "Wood", Middle = Vector3.new(0, 1.74, -0.049988), Size = Vector3.new(8.0803, 3.6892, 0.099976), Triangles = 280 },
	},
	["gable/lap_8_window"] = {
		{ Mesh = "gable/lap_8_window__Paint", Material = "Paint", Middle = Vector3.new(0, 1.7287, 0.029785), Size = Vector3.new(8.14, 3.7692, 0.061157), Triangles = 840 },
		{ Mesh = "gable/lap_8_window__Wood", Material = "Wood", Middle = Vector3.new(0, 1.74, -0.049988), Size = Vector3.new(8.0803, 3.6892, 0.099976), Triangles = 252 },
	},
	["gable/plank_4"] = {
		{ Mesh = "gable/plank_4__Paint", Material = "Paint", Middle = Vector3.new(0, 0.79999, 0.028687), Size = Vector3.new(4.1398, 1.912, 0.063354), Triangles = 636 },
		{ Mesh = "gable/plank_4__Wood", Material = "Wood", Middle = Vector3.new(0, 0.84, -0.049988), Size = Vector3.new(4.0803, 1.8892, 0.099976), Triangles = 168 },
	},
	["gable/plank_6"] = {
		{ Mesh = "gable/plank_6__Paint", Material = "Paint", Middle = Vector3.new(0, 1.25, 0.028534), Size = Vector3.new(6.14, 2.8118, 0.06366), Triangles = 972 },
		{ Mesh = "gable/plank_6__Wood", Material = "Wood", Middle = Vector3.new(0, 1.29, -0.049988), Size = Vector3.new(6.0803, 2.7892, 0.099976), Triangles = 224 },
	},
	["gable/plank_6_window"] = {
		{ Mesh = "gable/plank_6_window__Paint", Material = "Paint", Middle = Vector3.new(0, 1.271, 0.028503), Size = Vector3.new(6.14, 2.8538, 0.063721), Triangles = 1068 },
		{ Mesh = "gable/plank_6_window__Wood", Material = "Wood", Middle = Vector3.new(0, 1.29, -0.049988), Size = Vector3.new(6.0803, 2.7892, 0.099976), Triangles = 196 },
	},
	["gable/plank_8"] = {
		{ Mesh = "gable/plank_8__Paint", Material = "Paint", Middle = Vector3.new(0, 1.7146, 0.028534), Size = Vector3.new(8.14, 3.741, 0.06366), Triangles = 1212 },
		{ Mesh = "gable/plank_8__Wood", Material = "Wood", Middle = Vector3.new(0, 1.74, -0.049988), Size = Vector3.new(8.0803, 3.6892, 0.099976), Triangles = 280 },
	},
	["gable/plank_8_window"] = {
		{ Mesh = "gable/plank_8_window__Paint", Material = "Paint", Middle = Vector3.new(0, 1.7222, 0.028381), Size = Vector3.new(8.14, 3.7561, 0.063965), Triangles = 1380 },
		{ Mesh = "gable/plank_8_window__Wood", Material = "Wood", Middle = Vector3.new(0, 1.74, -0.049988), Size = Vector3.new(8.0803, 3.6892, 0.099976), Triangles = 252 },
	},
	["gable/stone_4"] = {
		{ Mesh = "gable/stone_4__Rubble", Material = "Rubble", Middle = Vector3.new(0, 0.89999, -0.25), Size = Vector3.new(4, 1.8, 0.5), Triangles = 6 },
		{ Mesh = "gable/stone_4__Stone", Material = "Stone", Middle = Vector3.new(0.0007019, 0.89908, -0.24619), Size = Vector3.new(3.6867, 1.7881, 0.65619), Triangles = 1746 },
	},
	["gable/stone_4_window"] = {
		{ Mesh = "gable/stone_4_window__Rubble", Material = "Rubble", Middle = Vector3.new(0, 0.89999, -0.25), Size = Vector3.new(4, 1.8, 0.5), Triangles = 24 },
		{ Mesh = "gable/stone_4_window__Stone", Material = "Stone", Middle = Vector3.new(-0.0023804, 0.89957, -0.21988), Size = Vector3.new(3.7219, 1.789, 0.71246), Triangles = 2174 },
		{ Mesh = "gable/stone_4_window__Wood", Material = "Wood", Middle = Vector3.new(0, 1.07, -0.45001), Size = Vector3.new(0.90002, 0.15002, 0.13), Triangles = 28 },
	},
	["gable/stone_6"] = {
		{ Mesh = "gable/stone_6__Rubble", Material = "Rubble", Middle = Vector3.new(0, 1.35, -0.25), Size = Vector3.new(6, 2.7, 0.5), Triangles = 6 },
		{ Mesh = "gable/stone_6__Stone", Material = "Stone", Middle = Vector3.new(-0.0066528, 1.35, -0.25186), Size = Vector3.new(5.7054, 2.6898, 0.66412), Triangles = 4782 },
	},
	["gable/stone_6_window"] = {
		{ Mesh = "gable/stone_6_window__Rubble", Material = "Rubble", Middle = Vector3.new(0, 1.35, -0.25), Size = Vector3.new(6, 2.7, 0.5), Triangles = 24 },
		{ Mesh = "gable/stone_6_window__Stone", Material = "Stone", Middle = Vector3.new(0.0039368, 1.3493, -0.22498), Size = Vector3.new(5.7263, 2.6884, 0.71643), Triangles = 4704 },
		{ Mesh = "gable/stone_6_window__Wood", Material = "Wood", Middle = Vector3.new(0, 1.32, -0.45001), Size = Vector3.new(1.1, 0.15002, 0.13), Triangles = 28 },
	},
	["grave/cross"] = {
		{ Mesh = "grave/cross__Stone", Material = "Stone", Middle = Vector3.new(0.01062, 0.55856, 0), Size = Vector3.new(0.64124, 1.3882, 0.41772), Triangles = 360 },
	},
	["grave/mound"] = {
		{ Mesh = "grave/mound__Stone", Material = "Stone", Middle = Vector3.new(0.01062, 0.051971, 0.019104), Size = Vector3.new(1.1188, 0.20282, 2.2428), Triangles = 768 },
	},
	["grave/plain"] = {
		{ Mesh = "grave/plain__Stone", Material = "Stone", Middle = Vector3.new(0.023529, 0.18716, 0.021881), Size = Vector3.new(0.5882, 1.2288, 0.29535), Triangles = 52 },
	},
	["grave/round"] = {
		{ Mesh = "grave/round__Stone", Material = "Stone", Middle = Vector3.new(-0.010742, 0.23132, -0.01944), Size = Vector3.new(0.60266, 1.2961, 0.2403), Triangles = 84 },
	},
	["grave/wood"] = {
		{ Mesh = "grave/wood__Wood", Material = "Wood", Middle = Vector3.new(0.02005, 0.27502, 0.012482), Size = Vector3.new(0.59369, 1.3541, 0.065002), Triangles = 40 },
	},
	["light/halo"] = {
		{ Mesh = "light/halo__Halo", Material = "Halo", Middle = Vector3.new(0, 0, 0), Size = Vector3.new(1, 1, 1), Triangles = 440 },
	},
	["lining/plank_a"] = {
		{ Mesh = "lining/plank_a__Plank", Material = "Plank", Middle = Vector3.new(0, 1.3, -0.10498), Size = Vector3.new(2, 2.6, 0.001), Triangles = 2 },
		{ Mesh = "lining/plank_a__Wood", Material = "Wood", Middle = Vector3.new(0, 0.070007, -0.11499), Size = Vector3.new(2, 0.14001, 0.02002), Triangles = 18 },
	},
	["lining/plank_door"] = {
		{ Mesh = "lining/plank_door__Plank", Material = "Plank", Middle = Vector3.new(0, 1.3, -0.10498), Size = Vector3.new(2, 2.6, 0.001), Triangles = 6 },
		{ Mesh = "lining/plank_door__Wood", Material = "Wood", Middle = Vector3.new(0, 1.07, -0.0625), Size = Vector3.new(2, 2.14, 0.125), Triangles = 96 },
	},
	["lining/plank_window"] = {
		{ Mesh = "lining/plank_window__Plank", Material = "Plank", Middle = Vector3.new(0, 1.3, -0.10498), Size = Vector3.new(2, 2.6, 0.001), Triangles = 8 },
		{ Mesh = "lining/plank_window__Wood", Material = "Wood", Middle = Vector3.new(0, 1.07, -0.0625), Size = Vector3.new(2, 2.14, 0.125), Triangles = 96 },
	},
	["lining/plaster_a"] = {
		{ Mesh = "lining/plaster_a__Mortar", Material = "Mortar", Middle = Vector3.new(0, 1.3, -0.10498), Size = Vector3.new(2, 2.6, 0.001), Triangles = 2 },
		{ Mesh = "lining/plaster_a__Wood", Material = "Wood", Middle = Vector3.new(0, 0.070007, -0.11499), Size = Vector3.new(2, 0.14001, 0.02002), Triangles = 18 },
	},
	["lining/plaster_door"] = {
		{ Mesh = "lining/plaster_door__Mortar", Material = "Mortar", Middle = Vector3.new(0, 1.3, -0.10498), Size = Vector3.new(2, 2.6, 0.001), Triangles = 6 },
		{ Mesh = "lining/plaster_door__Wood", Material = "Wood", Middle = Vector3.new(0, 1.07, -0.0625), Size = Vector3.new(2, 2.14, 0.125), Triangles = 96 },
	},
	["lining/plaster_window"] = {
		{ Mesh = "lining/plaster_window__Mortar", Material = "Mortar", Middle = Vector3.new(0, 1.3, -0.10498), Size = Vector3.new(2, 2.6, 0.001), Triangles = 8 },
		{ Mesh = "lining/plaster_window__Wood", Material = "Wood", Middle = Vector3.new(0, 1.07, -0.0625), Size = Vector3.new(2, 2.14, 0.125), Triangles = 96 },
	},
	["mast/anchor"] = {
		{ Mesh = "mast/anchor__Mortar", Material = "Mortar", Middle = Vector3.new(0, -0.10001, 0), Size = Vector3.new(0.69995, 0.60004, 0.69995), Triangles = 28 },
		{ Mesh = "mast/anchor__Rust", Material = "Rust", Middle = Vector3.new(0, 0.285, 0), Size = Vector3.new(0.038086, 0.26996, 0.039185), Triangles = 20 },
	},
	["mast/dish"] = {
		{ Mesh = "mast/dish__Rust", Material = "Rust", Middle = Vector3.new(0, 0.061554, 0.22604), Size = Vector3.new(1.6, 1.5676, 1.152), Triangles = 336 },
	},
	["mast/section"] = {
		{ Mesh = "mast/section__Rust", Material = "Rust", Middle = Vector3.new(0.00042725, 1.4988, 0.079041), Size = Vector3.new(0.60266, 3.0173, 0.52979), Triangles = 348 },
	},
	["mast/tank"] = {
		{ Mesh = "mast/tank__Rust", Material = "Rust", Middle = Vector3.new(0, 0.18094, 0.26117), Size = Vector3.new(2.7389, 3.5618, 3.2764), Triangles = 1560 },
		{ Mesh = "mast/tank__Shake", Material = "Shake", Middle = Vector3.new(0, 2.6, 0), Size = Vector3.new(3.1908, 0.89996, 3.24), Triangles = 72 },
		{ Mesh = "mast/tank__Wood", Material = "Wood", Middle = Vector3.new(0, 1.0052, 0), Size = Vector3.new(2.7225, 2.3904, 2.9393), Triangles = 730 },
	},
	["mast/top"] = {
		{ Mesh = "mast/top__Rust", Material = "Rust", Middle = Vector3.new(0, 1.8, 0.34998), Size = Vector3.new(1.5, 3.6, 1.5), Triangles = 166 },
	},
	["mast/wire"] = {
		{ Mesh = "mast/wire__Rust", Material = "Rust", Middle = Vector3.new(0.026276, 0.5, 0.022064), Size = Vector3.new(0.93719, 1, 0.94135), Triangles = 10 },
	},
	["mill/engine"] = {
		{ Mesh = "mill/engine__Rust", Material = "Rust", Middle = Vector3.new(0.12, 0.97003, 0), Size = Vector3.new(1.14, 1.7001, 0.76001), Triangles = 592 },
		{ Mesh = "mill/engine__Wood", Material = "Wood", Middle = Vector3.new(0, 0.10001, 0), Size = Vector3.new(1.3, 0.20001, 0.80005), Triangles = 28 },
	},
	["mill/saw"] = {
		{ Mesh = "mill/saw__Rust", Material = "Rust", Middle = Vector3.new(0.059998, 0.86002, -0.3494), Size = Vector3.new(0.71997, 1.0361, 2.587), Triangles = 388 },
		{ Mesh = "mill/saw__Wood", Material = "Wood", Middle = Vector3.new(0, 0.44501, -0.29999), Size = Vector3.new(0.92004, 0.89001, 3), Triangles = 308 },
	},
	["pier/bent"] = {
		{ Mesh = "pier/bent__Rust", Material = "Rust", Middle = Vector3.new(0.00057983, -0.35999, 0.029999), Size = Vector3.new(2.0369, 0.039917, 0.46002), Triangles = 40 },
		{ Mesh = "pier/bent__Wood", Material = "Wood", Middle = Vector3.new(0, -1.3096, 0.0070801), Size = Vector3.new(2.5, 2.1214, 0.4541), Triangles = 56 },
	},
	["pier/bollard"] = {
		{ Mesh = "pier/bollard__Rust", Material = "Rust", Middle = Vector3.new(0, 0.1925, 0), Size = Vector3.new(0.33142, 0.38501, 0.33997), Triangles = 182 },
	},
	["pier/crane"] = {
		{ Mesh = "pier/crane__Rope", Material = "Rope", Middle = Vector3.new(0, 1.7934, 0.95035), Size = Vector3.new(0.21997, 1.7961, 1.7607), Triangles = 66 },
		{ Mesh = "pier/crane__Rust", Material = "Rust", Middle = Vector3.new(0, 1.18, 0.95599), Size = Vector3.new(0.31995, 0.64001, 1.832), Triangles = 190 },
		{ Mesh = "pier/crane__Wood", Material = "Wood", Middle = Vector3.new(0, 1.45, 0.85001), Size = Vector3.new(0.19995, 2.9, 2.1), Triangles = 84 },
	},
	["pier/ladder"] = {
		{ Mesh = "pier/ladder__Rust", Material = "Rust", Middle = Vector3.new(-0.00024414, -1.1911, -0.099976), Size = Vector3.new(0.48181, 3.6179, 0.44385), Triangles = 352 },
	},
	["pier/pile"] = {
		{ Mesh = "pier/pile__Endgrain", Material = "Endgrain", Middle = Vector3.new(-0.0047302, -1.5493, -9.1553e-05), Size = Vector3.new(0.33966, 4.9022, 0.33771), Triangles = 18 },
		{ Mesh = "pier/pile__Rope", Material = "Rope", Middle = Vector3.new(0, 0.50546, 0), Size = Vector3.new(0.33765, 0.138, 0.35486), Triangles = 406 },
		{ Mesh = "pier/pile__Wood", Material = "Wood", Middle = Vector3.new(-0.0041809, -1.5493, -9.1553e-05), Size = Vector3.new(0.34076, 4.9022, 0.33771), Triangles = 132 },
	},
	["pier/pile_long"] = {
		{ Mesh = "pier/pile_long__Endgrain", Material = "Endgrain", Middle = Vector3.new(-0.0013733, -4.0499, 0.0063171), Size = Vector3.new(0.33014, 9.9025, 0.33258), Triangles = 18 },
		{ Mesh = "pier/pile_long__Rope", Material = "Rope", Middle = Vector3.new(6.1035e-05, 0.50723, -6.1035e-05), Size = Vector3.new(0.33899, 0.13751, 0.3562), Triangles = 406 },
		{ Mesh = "pier/pile_long__Wood", Material = "Wood", Middle = Vector3.new(-0.0036621, -4.0499, 0.0042419), Size = Vector3.new(0.33472, 9.9025, 0.33673), Triangles = 132 },
	},
	["pier/pile_low"] = {
		{ Mesh = "pier/pile_low__Endgrain", Material = "Endgrain", Middle = Vector3.new(-0.0013428, -2.12, -0.0010986), Size = Vector3.new(0.32629, 3.76, 0.33447), Triangles = 16 },
		{ Mesh = "pier/pile_low__Wood", Material = "Wood", Middle = Vector3.new(-0.0013428, -2.12, -0.0010986), Size = Vector3.new(0.32629, 3.76, 0.33447), Triangles = 80 },
	},
	["pier/rail"] = {
		{ Mesh = "pier/rail__Wood", Material = "Wood", Middle = Vector3.new(-0.022583, 0.37726, -0.03421), Size = Vector3.new(2.0452, 1.3555, 0.21442), Triangles = 96 },
	},
	["pier/rail_broken"] = {
		{ Mesh = "pier/rail_broken__Wood", Material = "Wood", Middle = Vector3.new(-0.019135, 0.37698, -0.03363), Size = Vector3.new(2.0504, 1.355, 0.21326), Triangles = 100 },
	},
	["pier/slip"] = {
		{ Mesh = "pier/slip__Endgrain", Material = "Endgrain", Middle = Vector3.new(-0.00015259, -0.15991, 0.00024414), Size = Vector3.new(2.2034, 0.22778, 1.6134), Triangles = 42 },
		{ Mesh = "pier/slip__Rust", Material = "Rust", Middle = Vector3.new(0, 0.070007, 0), Size = Vector3.new(1.3, 0.01001, 2), Triangles = 40 },
		{ Mesh = "pier/slip__Wood", Material = "Wood", Middle = Vector3.new(-0.00015259, -0.10721, 0), Size = Vector3.new(2.2034, 0.34442, 2), Triangles = 164 },
	},
	["prop/altar"] = {
		{ Mesh = "prop/altar__Cloth", Material = "Cloth", Middle = Vector3.new(0, 1.29, 0.049988), Size = Vector3.new(1.032, 0.13, 0.031982), Triangles = 48 },
		{ Mesh = "prop/altar__Rust", Material = "Rust", Middle = Vector3.new(0, 1.12, 0.049988), Size = Vector3.new(1.1332, 0.22998, 0.14001), Triangles = 200 },
		{ Mesh = "prop/altar__Stone", Material = "Stone", Middle = Vector3.new(0, 0.5025, 0), Size = Vector3.new(1.6, 1.005, 0.80005), Triangles = 56 },
		{ Mesh = "prop/altar__Wood", Material = "Wood", Middle = Vector3.new(0, 1.62, -0.10001), Size = Vector3.new(0.59998, 1.25, 0.049988), Triangles = 56 },
	},
	["prop/barrel"] = {
		{ Mesh = "prop/barrel__Rust", Material = "Rust", Middle = Vector3.new(0, 0.45001, 0), Size = Vector3.new(0.63794, 0.84399, 0.63794), Triangles = 480 },
		{ Mesh = "prop/barrel__Wood", Material = "Wood", Middle = Vector3.new(0, 0.45001, 0), Size = Vector3.new(0.66797, 0.90002, 0.66797), Triangles = 336 },
	},
	["prop/bed"] = {
		{ Mesh = "prop/bed__Cloth", Material = "Cloth", Middle = Vector3.new(0.047272, 0.47263, -0.0081177), Size = Vector3.new(0.85175, 0.27521, 1.6683), Triangles = 440 },
		{ Mesh = "prop/bed__Wood", Material = "Wood", Middle = Vector3.new(0, 0.47501, 0), Size = Vector3.new(0.91003, 0.95001, 1.97), Triangles = 248 },
	},
	["prop/bell"] = {
		{ Mesh = "prop/bell__Rust", Material = "Rust", Middle = Vector3.new(0, -0.23499, 0), Size = Vector3.new(0.53174, 0.53003, 0.54004), Triangles = 328 },
	},
	["prop/bench"] = {
		{ Mesh = "prop/bench__Wood", Material = "Wood", Middle = Vector3.new(0, 0.23499, 6.1035e-05), Size = Vector3.new(1.6, 0.46997, 0.30444), Triangles = 80 },
	},
	["prop/bucket"] = {
		{ Mesh = "prop/bucket__Rust", Material = "Rust", Middle = Vector3.new(0, 0.2175, 0), Size = Vector3.new(0.31982, 0.435, 0.31604), Triangles = 208 },
	},
	["prop/chair"] = {
		{ Mesh = "prop/chair__Wood", Material = "Wood", Middle = Vector3.new(0, 0.47501, -0.031036), Size = Vector3.new(0.40002, 0.95294, 0.45782), Triangles = 264 },
	},
	["prop/chest"] = {
		{ Mesh = "prop/chest__Paint", Material = "Paint", Middle = Vector3.new(0, 0.32101, 0), Size = Vector3.new(0.93994, 0.64203, 0.55347), Triangles = 260 },
		{ Mesh = "prop/chest__Rust", Material = "Rust", Middle = Vector3.new(0, 0.32794, 0.0044861), Size = Vector3.new(0.60999, 0.65588, 0.56097), Triangles = 388 },
	},
	["prop/choppingblock"] = {
		{ Mesh = "prop/choppingblock__Bark", Material = "Bark", Middle = Vector3.new(-0.11121, 0.20502, 0.29492), Size = Vector3.new(1.7836, 0.51001, 1.3621), Triangles = 106 },
		{ Mesh = "prop/choppingblock__Endgrain", Material = "Endgrain", Middle = Vector3.new(-0.11121, 0.20502, 0.29492), Size = Vector3.new(1.7836, 0.51001, 1.3621), Triangles = 54 },
		{ Mesh = "prop/choppingblock__Rust", Material = "Rust", Middle = Vector3.new(-0.09201, 0.57877, 0.046265), Size = Vector3.new(0.17133, 0.1817, 0.12708), Triangles = 28 },
		{ Mesh = "prop/choppingblock__Wood", Material = "Wood", Middle = Vector3.new(0.1622, 0.8454, -0.13058), Size = Vector3.new(0.39935, 0.56653, 0.28973), Triangles = 52 },
	},
	["prop/crate"] = {
		{ Mesh = "prop/crate__Wood", Material = "Wood", Middle = Vector3.new(0, 0.285, 0), Size = Vector3.new(0.81995, 0.57001, 0.58997), Triangles = 560 },
	},
	["prop/crate_open"] = {
		{ Mesh = "prop/crate_open__Wood", Material = "Wood", Middle = Vector3.new(0, 0.22501, 0), Size = Vector3.new(0.91602, 0.45001, 0.64001), Triangles = 480 },
	},
	["prop/crate_small"] = {
		{ Mesh = "prop/crate_small__Wood", Material = "Wood", Middle = Vector3.new(0, 0.17001, 0), Size = Vector3.new(0.52002, 0.34003, 0.40002), Triangles = 400 },
	},
	["prop/cupboard"] = {
		{ Mesh = "prop/cupboard__Paint", Material = "Paint", Middle = Vector3.new(0, 0.95251, 0), Size = Vector3.new(1, 1.905, 0.47998), Triangles = 308 },
		{ Mesh = "prop/cupboard__Rust", Material = "Rust", Middle = Vector3.new(0, 1.2, 0.23499), Size = Vector3.new(0.18396, 0.030029, 0.026001), Triangles = 72 },
	},
	["prop/drum"] = {
		{ Mesh = "prop/drum__Rust", Material = "Rust", Middle = Vector3.new(0, 0.44, 0), Size = Vector3.new(0.58997, 0.88, 0.59595), Triangles = 596 },
	},
	["prop/hook"] = {
		{ Mesh = "prop/hook__Rust", Material = "Rust", Middle = Vector3.new(0, -0.054993, 0.12473), Size = Vector3.new(0.034058, 0.22998, 0.24542), Triangles = 116 },
	},
	["prop/lantern"] = {
		{ Mesh = "prop/lantern__Glass", Material = "Glass", Middle = Vector3.new(0, 0.14349, 0), Size = Vector3.new(0.11304, 0.11304, 0.11304), Triangles = 240 },
		{ Mesh = "prop/lantern__Glow", Material = "Glow", Middle = Vector3.new(0, 0.12601, 0), Size = Vector3.new(0.016968, 0.048035, 0.0093994), Triangles = 92 },
		{ Mesh = "prop/lantern__Iron", Material = "Iron", Middle = Vector3.new(0, 0.17899, 0), Size = Vector3.new(0.18591, 0.35797, 0.16199), Triangles = 1728 },
		{ Mesh = "prop/lantern__Rope", Material = "Rope", Middle = Vector3.new(0, 0.098999, 0), Size = Vector3.new(0.014038, 0.01001, 0.0030518), Triangles = 28 },
	},
	["prop/lantern_post"] = {
		{ Mesh = "prop/lantern_post__Glass", Material = "Glass", Middle = Vector3.new(0, 1.8935, 0.51999), Size = Vector3.new(0.11304, 0.11304, 0.11298), Triangles = 240 },
		{ Mesh = "prop/lantern_post__Glow", Material = "Glow", Middle = Vector3.new(0, 1.876, 0.51999), Size = Vector3.new(0.016968, 0.048035, 0.0093384), Triangles = 92 },
		{ Mesh = "prop/lantern_post__Iron", Material = "Iron", Middle = Vector3.new(0, 1.929, 0.52002), Size = Vector3.new(0.18579, 0.35791, 0.16199), Triangles = 1728 },
		{ Mesh = "prop/lantern_post__Rope", Material = "Rope", Middle = Vector3.new(0, 1.849, 0.51999), Size = Vector3.new(0.014038, 0.01001, 0.0029907), Triangles = 28 },
		{ Mesh = "prop/lantern_post__Rust", Material = "Rust", Middle = Vector3.new(0, 2.11, 0.51999), Size = Vector3.new(0.0075684, 0.080017, 0.0075073), Triangles = 12 },
		{ Mesh = "prop/lantern_post__Wood", Material = "Wood", Middle = Vector3.new(0, 0.85001, 0.25), Size = Vector3.new(0.11121, 2.9, 0.69995), Triangles = 100 },
	},
	["prop/logs"] = {
		{ Mesh = "prop/logs__Bark", Material = "Bark", Middle = Vector3.new(0.048004, 0.57117, 0.0354), Size = Vector3.new(1.7427, 1.1588, 4.4178), Triangles = 864 },
		{ Mesh = "prop/logs__Endgrain", Material = "Endgrain", Middle = Vector3.new(0.050354, 0.57117, 0.0354), Size = Vector3.new(1.7318, 1.1588, 4.4178), Triangles = 180 },
	},
	["prop/pew"] = {
		{ Mesh = "prop/pew__Wood", Material = "Wood", Middle = Vector3.new(0.0025024, 0.49194, -0.042542), Size = Vector3.new(2.245, 0.98389, 0.48462), Triangles = 160 },
	},
	["prop/planks"] = {
		{ Mesh = "prop/planks__Wood", Material = "Wood", Middle = Vector3.new(-0.00354, 0.22424, -0.0043335), Size = Vector3.new(1.1071, 0.44849, 3.4867), Triangles = 692 },
	},
	["prop/radio"] = {
		{ Mesh = "prop/radio__Cloth", Material = "Cloth", Middle = Vector3.new(0.43848, 0.76501, 0.20001), Size = Vector3.new(0.44263, 0.0040283, 0.33826), Triangles = 6 },
		{ Mesh = "prop/radio__Rust", Material = "Rust", Middle = Vector3.new(-0.040009, 1.045, -0.033112), Size = Vector3.new(1.44, 0.57001, 0.51373), Triangles = 622 },
		{ Mesh = "prop/radio__Wood", Material = "Wood", Middle = Vector3.new(0, 0.38, -0.00015259), Size = Vector3.new(1.8, 0.76001, 0.75568), Triangles = 120 },
	},
	["prop/sacks"] = {
		{ Mesh = "prop/sacks__Cloth", Material = "Cloth", Middle = Vector3.new(0.010895, 0.22324, 0.017303), Size = Vector3.new(1.0916, 0.43707, 0.44391), Triangles = 360 },
	},
	["prop/shelf"] = {
		{ Mesh = "prop/shelf__Glass", Material = "Glass", Middle = Vector3.new(-0.021271, 1.1273, -0.011261), Size = Vector3.new(0.73187, 1.1005, 0.11456), Triangles = 160 },
		{ Mesh = "prop/shelf__Rust", Material = "Rust", Middle = Vector3.new(-0.042908, 1.1031, -0.01532), Size = Vector3.new(0.39014, 1.0562, 0.15759), Triangles = 150 },
		{ Mesh = "prop/shelf__Wood", Material = "Wood", Middle = Vector3.new(0, 0.89999, 0), Size = Vector3.new(0.95996, 1.8, 0.30005), Triangles = 140 },
	},
	["prop/stove"] = {
		{ Mesh = "prop/stove__Rust", Material = "Rust", Middle = Vector3.new(0.0084229, 1.3072, 0.023956), Size = Vector3.new(0.65686, 2.6255, 0.56793), Triangles = 482 },
	},
	["prop/table"] = {
		{ Mesh = "prop/table__Wood", Material = "Wood", Middle = Vector3.new(0, 0.38, 0.00012207), Size = Vector3.new(1.5, 0.76001, 0.79639), Triangles = 304 },
	},
	["prop/woodpile"] = {
		{ Mesh = "prop/woodpile__Bark", Material = "Bark", Middle = Vector3.new(0.050842, 0.60959, 0.0011292), Size = Vector3.new(2.1008, 1.2549, 0.49054), Triangles = 958 },
		{ Mesh = "prop/woodpile__Endgrain", Material = "Endgrain", Middle = Vector3.new(0.00021362, 0.52499, 0.0007019), Size = Vector3.new(2.2585, 1.65, 0.49139), Triangles = 1118 },
		{ Mesh = "prop/woodpile__Wood", Material = "Wood", Middle = Vector3.new(0.00021362, 0.52499, -0.0041504), Size = Vector3.new(2.2585, 1.65, 0.48169), Triangles = 660 },
	},
	["prop/workbench"] = {
		{ Mesh = "prop/workbench__Rust", Material = "Rust", Middle = Vector3.new(-0.015015, 0.90002, 0.13251), Size = Vector3.new(1.47, 0.23999, 0.77502), Triangles = 382 },
		{ Mesh = "prop/workbench__Wood", Material = "Wood", Middle = Vector3.new(0, 0.60001, -0.0011597), Size = Vector3.new(1.9, 1.2, 0.65771), Triangles = 356 },
	},
	["rock/boulder_1"] = {
		{ Mesh = "rock/boulder_1__Rock", Material = "Rock", Middle = Vector3.new(0.0022583, 0.22244, 0.068298), Size = Vector3.new(0.94031, 0.83038, 1.0355), Triangles = 1160 },
	},
	["rock/boulder_2"] = {
		{ Mesh = "rock/boulder_2__Rock", Material = "Rock", Middle = Vector3.new(0.0090942, 0.34012, 0.023773), Size = Vector3.new(1.8466, 1.1053, 1.2512), Triangles = 1168 },
	},
	["rock/boulder_3"] = {
		{ Mesh = "rock/boulder_3__Rock", Material = "Rock", Middle = Vector3.new(0.053833, 0.474, -0.0074768), Size = Vector3.new(2.4585, 1.8915, 2.2328), Triangles = 1758 },
	},
	["rock/boulder_4"] = {
		{ Mesh = "rock/boulder_4__Rock", Material = "Rock", Middle = Vector3.new(0.067993, 0.53537, -0.1319), Size = Vector3.new(3.2153, 1.7928, 2.432), Triangles = 1477 },
	},
	["rock/boulder_5"] = {
		{ Mesh = "rock/boulder_5__Rock", Material = "Rock", Middle = Vector3.new(-0.091522, 0.6282, -0.17725), Size = Vector3.new(1.9152, 2.0478, 1.5524), Triangles = 1540 },
	},
	["rock/boulder_6"] = {
		{ Mesh = "rock/boulder_6__Rock", Material = "Rock", Middle = Vector3.new(-0.14713, 0.90778, -0.077728), Size = Vector3.new(4.3378, 2.9432, 3.5881), Triangles = 2016 },
	},
	["rock/outcrop_1"] = {
		{ Mesh = "rock/outcrop_1__Rock", Material = "Rock", Middle = Vector3.new(-0.49466, 1.6116, 0.25189), Size = Vector3.new(8.4891, 5.293, 5.7787), Triangles = 4801 },
	},
	["rock/outcrop_2"] = {
		{ Mesh = "rock/outcrop_2__Rock", Material = "Rock", Middle = Vector3.new(0.53308, 2.6222, -0.33029), Size = Vector3.new(14.127, 7.0099, 7.1589), Triangles = 5961 },
	},
	["rock/outcrop_3"] = {
		{ Mesh = "rock/outcrop_3__Rock", Material = "Rock", Middle = Vector3.new(-0.0030212, 3.5843, 0.041107), Size = Vector3.new(8.0779, 9.7813, 6.279), Triangles = 5475 },
	},
	["roof/shake_2_a"] = {
		{ Mesh = "roof/shake_2_a__Shake", Material = "Shake", Middle = Vector3.new(0, 0.77661, -0.81815), Size = Vector3.new(2, 2.0973, 2.372), Triangles = 1526 },
		{ Mesh = "roof/shake_2_a__Wood", Material = "Wood", Middle = Vector3.new(0, 0.72501, -0.90372), Size = Vector3.new(2, 2.1815, 2.3932), Triangles = 276 },
	},
	["roof/shake_2_b"] = {
		{ Mesh = "roof/shake_2_b__Shake", Material = "Shake", Middle = Vector3.new(0, 0.77661, -0.81699), Size = Vector3.new(2, 2.0973, 2.3743), Triangles = 1508 },
		{ Mesh = "roof/shake_2_b__Wood", Material = "Wood", Middle = Vector3.new(0, 0.72501, -0.90372), Size = Vector3.new(2, 2.1815, 2.3932), Triangles = 276 },
	},
	["roof/shake_2_broken"] = {
		{ Mesh = "roof/shake_2_broken__Shake", Material = "Shake", Middle = Vector3.new(0, 0.77661, -0.81906), Size = Vector3.new(2, 2.0973, 2.3702), Triangles = 1260 },
		{ Mesh = "roof/shake_2_broken__Wood", Material = "Wood", Middle = Vector3.new(0, 0.72501, -0.90372), Size = Vector3.new(2, 2.1815, 2.3932), Triangles = 332 },
	},
	["roof/shake_2_left"] = {
		{ Mesh = "roof/shake_2_left__Paint", Material = "Paint", Middle = Vector3.new(-0.28201, 0.72861, -0.87772), Size = Vector3.new(0.028015, 2.2624, 2.4828), Triangles = 20 },
		{ Mesh = "roof/shake_2_left__Shake", Material = "Shake", Middle = Vector3.new(-0.093781, 0.77661, -0.81915), Size = Vector3.new(0.3725, 2.0973, 2.37), Triangles = 242 },
		{ Mesh = "roof/shake_2_left__Wood", Material = "Wood", Middle = Vector3.new(-0.080017, 0.72089, -0.90561), Size = Vector3.new(0.35999, 2.1285, 2.3493), Triangles = 128 },
	},
	["roof/shake_2_right"] = {
		{ Mesh = "roof/shake_2_right__Paint", Material = "Paint", Middle = Vector3.new(0.28201, 0.72949, -0.87811), Size = Vector3.new(0.028015, 2.2634, 2.4828), Triangles = 20 },
		{ Mesh = "roof/shake_2_right__Shake", Material = "Shake", Middle = Vector3.new(0.091675, 0.77661, -0.82547), Size = Vector3.new(0.37671, 2.0973, 2.3574), Triangles = 260 },
		{ Mesh = "roof/shake_2_right__Wood", Material = "Wood", Middle = Vector3.new(0.080017, 0.72089, -0.90561), Size = Vector3.new(0.35999, 2.1285, 2.3493), Triangles = 128 },
	},
	["roof/shake_3_a"] = {
		{ Mesh = "roof/shake_3_a__Shake", Material = "Shake", Middle = Vector3.new(0, 1.2266, -1.3127), Size = Vector3.new(2, 2.9973, 3.3829), Triangles = 2168 },
		{ Mesh = "roof/shake_3_a__Wood", Material = "Wood", Middle = Vector3.new(0, 1.1597, -1.4037), Size = Vector3.new(2, 3.0508, 3.3932), Triangles = 356 },
	},
	["roof/shake_3_b"] = {
		{ Mesh = "roof/shake_3_b__Shake", Material = "Shake", Middle = Vector3.new(0, 1.2266, -1.3175), Size = Vector3.new(2, 2.9973, 3.3733), Triangles = 2174 },
		{ Mesh = "roof/shake_3_b__Wood", Material = "Wood", Middle = Vector3.new(0, 1.1597, -1.4037), Size = Vector3.new(2, 3.0508, 3.3932), Triangles = 356 },
	},
	["roof/shake_3_broken"] = {
		{ Mesh = "roof/shake_3_broken__Shake", Material = "Shake", Middle = Vector3.new(0, 1.2266, -1.3143), Size = Vector3.new(2, 2.9973, 3.3796), Triangles = 1934 },
		{ Mesh = "roof/shake_3_broken__Wood", Material = "Wood", Middle = Vector3.new(0, 1.1597, -1.4037), Size = Vector3.new(2, 3.0508, 3.3932), Triangles = 448 },
	},
	["roof/shake_3_left"] = {
		{ Mesh = "roof/shake_3_left__Paint", Material = "Paint", Middle = Vector3.new(-0.28201, 1.1797, -1.3782), Size = Vector3.new(0.028015, 3.1632, 3.4832), Triangles = 20 },
		{ Mesh = "roof/shake_3_left__Shake", Material = "Shake", Middle = Vector3.new(-0.091583, 1.2266, -1.3184), Size = Vector3.new(0.37689, 2.9973, 3.3715), Triangles = 368 },
		{ Mesh = "roof/shake_3_left__Wood", Material = "Wood", Middle = Vector3.new(-0.080017, 1.1709, -1.4056), Size = Vector3.new(0.35999, 3.0285, 3.3493), Triangles = 168 },
	},
	["roof/shake_3_right"] = {
		{ Mesh = "roof/shake_3_right__Paint", Material = "Paint", Middle = Vector3.new(0.28201, 1.1792, -1.3782), Size = Vector3.new(0.028015, 3.1644, 3.4837), Triangles = 20 },
		{ Mesh = "roof/shake_3_right__Shake", Material = "Shake", Middle = Vector3.new(0.092407, 1.2266, -1.3173), Size = Vector3.new(0.37524, 2.9973, 3.3737), Triangles = 386 },
		{ Mesh = "roof/shake_3_right__Wood", Material = "Wood", Middle = Vector3.new(0.080017, 1.1709, -1.4056), Size = Vector3.new(0.35999, 3.0285, 3.3493), Triangles = 168 },
	},
	["roof/shake_4_a"] = {
		{ Mesh = "roof/shake_4_a__Shake", Material = "Shake", Middle = Vector3.new(0, 1.687, -1.8157), Size = Vector3.new(2, 3.9181, 4.3769), Triangles = 2852 },
		{ Mesh = "roof/shake_4_a__Wood", Material = "Wood", Middle = Vector3.new(0, 1.6281, -1.9037), Size = Vector3.new(2, 3.9877, 4.3932), Triangles = 456 },
	},
	["roof/shake_4_b"] = {
		{ Mesh = "roof/shake_4_b__Shake", Material = "Shake", Middle = Vector3.new(0, 1.6838, -1.8128), Size = Vector3.new(2, 3.9117, 4.3826), Triangles = 2900 },
		{ Mesh = "roof/shake_4_b__Wood", Material = "Wood", Middle = Vector3.new(0, 1.6281, -1.9037), Size = Vector3.new(2, 3.9877, 4.3932), Triangles = 456 },
	},
	["roof/shake_4_broken"] = {
		{ Mesh = "roof/shake_4_broken__Shake", Material = "Shake", Middle = Vector3.new(0, 1.6851, -1.8155), Size = Vector3.new(2, 3.9143, 4.3774), Triangles = 2772 },
		{ Mesh = "roof/shake_4_broken__Wood", Material = "Wood", Middle = Vector3.new(0, 1.6281, -1.9037), Size = Vector3.new(2, 3.9877, 4.3932), Triangles = 584 },
	},
	["roof/shake_4_left"] = {
		{ Mesh = "roof/shake_4_left__Paint", Material = "Paint", Middle = Vector3.new(-0.28201, 1.6295, -1.8777), Size = Vector3.new(0.028015, 4.0641, 4.4824), Triangles = 20 },
		{ Mesh = "roof/shake_4_left__Shake", Material = "Shake", Middle = Vector3.new(-0.092773, 1.6785, -1.821), Size = Vector3.new(0.37451, 3.901, 4.3662), Triangles = 488 },
		{ Mesh = "roof/shake_4_left__Wood", Material = "Wood", Middle = Vector3.new(-0.080017, 1.6209, -1.9056), Size = Vector3.new(0.35999, 3.9285, 4.3493), Triangles = 208 },
	},
	["roof/shake_4_right"] = {
		{ Mesh = "roof/shake_4_right__Paint", Material = "Paint", Middle = Vector3.new(0.28201, 1.6296, -1.8785), Size = Vector3.new(0.028015, 4.0627, 4.483), Triangles = 20 },
		{ Mesh = "roof/shake_4_right__Shake", Material = "Shake", Middle = Vector3.new(0.096313, 1.6864, -1.8222), Size = Vector3.new(0.36743, 3.9169, 4.3638), Triangles = 470 },
		{ Mesh = "roof/shake_4_right__Wood", Material = "Wood", Middle = Vector3.new(0.080017, 1.6209, -1.9056), Size = Vector3.new(0.35999, 3.9285, 4.3493), Triangles = 208 },
	},
	["roof/shake_ridge"] = {
		{ Mesh = "roof/shake_ridge__Wood", Material = "Wood", Middle = Vector3.new(0, -0.070343, 0.00027466), Size = Vector3.new(2, 0.27936, 0.35321), Triangles = 68 },
	},
	["roof/sheet_2_a"] = {
		{ Mesh = "roof/sheet_2_a__Rust", Material = "Rust", Middle = Vector3.new(-0.00079346, 0.78287, -0.77219), Size = Vector3.new(2.0049, 2.0891, 2.4273), Triangles = 1456 },
		{ Mesh = "roof/sheet_2_a__Wood", Material = "Wood", Middle = Vector3.new(0, 0.72501, -0.90372), Size = Vector3.new(2, 2.1815, 2.3932), Triangles = 276 },
	},
	["roof/sheet_2_b"] = {
		{ Mesh = "roof/sheet_2_b__Rust", Material = "Rust", Middle = Vector3.new(-0.00061035, 0.76917, -0.80231), Size = Vector3.new(2.0012, 2.1165, 2.3671), Triangles = 872 },
		{ Mesh = "roof/sheet_2_b__Wood", Material = "Wood", Middle = Vector3.new(0, 0.72501, -0.90372), Size = Vector3.new(2, 2.1815, 2.3932), Triangles = 276 },
	},
	["roof/sheet_2_broken"] = {
		{ Mesh = "roof/sheet_2_broken__Rust", Material = "Rust", Middle = Vector3.new(-0.0016785, 0.77176, -0.80518), Size = Vector3.new(2.0034, 2.1113, 2.3613), Triangles = 580 },
		{ Mesh = "roof/sheet_2_broken__Wood", Material = "Wood", Middle = Vector3.new(0, 0.72501, -0.90372), Size = Vector3.new(2, 2.1815, 2.3932), Triangles = 408 },
	},
	["roof/sheet_2_left"] = {
		{ Mesh = "roof/sheet_2_left__Paint", Material = "Paint", Middle = Vector3.new(-0.28201, 0.72916, -0.87732), Size = Vector3.new(0.028015, 2.263, 2.4819), Triangles = 20 },
		{ Mesh = "roof/sheet_2_left__Rust", Material = "Rust", Middle = Vector3.new(-0.13992, 0.77228, -0.80576), Size = Vector3.new(0.28351, 2.1134, 2.3631), Triangles = 120 },
		{ Mesh = "roof/sheet_2_left__Wood", Material = "Wood", Middle = Vector3.new(-0.080017, 0.72089, -0.90561), Size = Vector3.new(0.35999, 2.1285, 2.3493), Triangles = 128 },
	},
	["roof/sheet_2_right"] = {
		{ Mesh = "roof/sheet_2_right__Paint", Material = "Paint", Middle = Vector3.new(0.28201, 0.72867, -0.87744), Size = Vector3.new(0.028015, 2.2636, 2.4825), Triangles = 20 },
		{ Mesh = "roof/sheet_2_right__Rust", Material = "Rust", Middle = Vector3.new(0.1384, 0.78, -0.81433), Size = Vector3.new(0.28583, 2.098, 2.3459), Triangles = 120 },
		{ Mesh = "roof/sheet_2_right__Wood", Material = "Wood", Middle = Vector3.new(0.080017, 0.72089, -0.90561), Size = Vector3.new(0.35999, 2.1285, 2.3493), Triangles = 128 },
	},
	["roof/sheet_3_a"] = {
		{ Mesh = "roof/sheet_3_a__Rust", Material = "Rust", Middle = Vector3.new(0.0028687, 1.224, -1.3077), Size = Vector3.new(2.0057, 3.0068, 3.3563), Triangles = 872 },
		{ Mesh = "roof/sheet_3_a__Wood", Material = "Wood", Middle = Vector3.new(0, 1.1597, -1.4037), Size = Vector3.new(2, 3.0508, 3.3932), Triangles = 356 },
	},
	["roof/sheet_3_b"] = {
		{ Mesh = "roof/sheet_3_b__Rust", Material = "Rust", Middle = Vector3.new(-0.00067139, 1.2197, -1.3029), Size = Vector3.new(2.0013, 3.0155, 3.366), Triangles = 872 },
		{ Mesh = "roof/sheet_3_b__Wood", Material = "Wood", Middle = Vector3.new(0, 1.1597, -1.4037), Size = Vector3.new(2, 3.0508, 3.3932), Triangles = 356 },
	},
	["roof/sheet_3_broken"] = {
		{ Mesh = "roof/sheet_3_broken__Rust", Material = "Rust", Middle = Vector3.new(-0.0013123, 1.2322, -1.3168), Size = Vector3.new(2.0049, 2.9904, 3.3381), Triangles = 872 },
		{ Mesh = "roof/sheet_3_broken__Wood", Material = "Wood", Middle = Vector3.new(0, 1.1597, -1.4037), Size = Vector3.new(2, 3.0508, 3.3932), Triangles = 452 },
	},
	["roof/sheet_3_left"] = {
		{ Mesh = "roof/sheet_3_left__Paint", Material = "Paint", Middle = Vector3.new(-0.28201, 1.179, -1.3777), Size = Vector3.new(0.028015, 3.1618, 3.4828), Triangles = 20 },
		{ Mesh = "roof/sheet_3_left__Rust", Material = "Rust", Middle = Vector3.new(-0.13748, 1.2399, -1.2836), Size = Vector3.new(0.2851, 2.9783, 3.4074), Triangles = 240 },
		{ Mesh = "roof/sheet_3_left__Wood", Material = "Wood", Middle = Vector3.new(-0.080017, 1.1709, -1.4056), Size = Vector3.new(0.35999, 3.0285, 3.3493), Triangles = 168 },
	},
	["roof/sheet_3_right"] = {
		{ Mesh = "roof/sheet_3_right__Paint", Material = "Paint", Middle = Vector3.new(0.28201, 1.1794, -1.3777), Size = Vector3.new(0.028015, 3.1629, 3.4836), Triangles = 20 },
		{ Mesh = "roof/sheet_3_right__Rust", Material = "Rust", Middle = Vector3.new(0.13907, 1.2323, -1.317), Size = Vector3.new(0.28583, 2.9933, 3.3407), Triangles = 120 },
		{ Mesh = "roof/sheet_3_right__Wood", Material = "Wood", Middle = Vector3.new(0.080017, 1.1709, -1.4056), Size = Vector3.new(0.35999, 3.0285, 3.3493), Triangles = 168 },
	},
	["roof/sheet_4_a"] = {
		{ Mesh = "roof/sheet_4_a__Rust", Material = "Rust", Middle = Vector3.new(0, 1.6811, -1.8156), Size = Vector3.new(2, 3.8925, 4.3405), Triangles = 1168 },
		{ Mesh = "roof/sheet_4_a__Wood", Material = "Wood", Middle = Vector3.new(0, 1.6281, -1.9037), Size = Vector3.new(2, 3.9877, 4.3932), Triangles = 456 },
	},
	["roof/sheet_4_b"] = {
		{ Mesh = "roof/sheet_4_b__Rust", Material = "Rust", Middle = Vector3.new(-0.0012512, 1.6804, -1.7914), Size = Vector3.new(2.0025, 3.894, 4.3889), Triangles = 1160 },
		{ Mesh = "roof/sheet_4_b__Wood", Material = "Wood", Middle = Vector3.new(0, 1.6281, -1.9037), Size = Vector3.new(2, 3.9877, 4.3932), Triangles = 456 },
	},
	["roof/sheet_4_broken"] = {
		{ Mesh = "roof/sheet_4_broken__Rust", Material = "Rust", Middle = Vector3.new(0.32333, 2.5737, -2.8163), Size = Vector3.new(1.3533, 2.1074, 2.3391), Triangles = 292 },
		{ Mesh = "roof/sheet_4_broken__Wood", Material = "Wood", Middle = Vector3.new(0, 1.6281, -1.9037), Size = Vector3.new(2, 3.9877, 4.3932), Triangles = 592 },
	},
	["roof/sheet_4_left"] = {
		{ Mesh = "roof/sheet_4_left__Paint", Material = "Paint", Middle = Vector3.new(-0.28201, 1.6295, -1.8776), Size = Vector3.new(0.028015, 4.0619, 4.4819), Triangles = 20 },
		{ Mesh = "roof/sheet_4_left__Rust", Material = "Rust", Middle = Vector3.new(-0.14072, 1.6712, -1.8046), Size = Vector3.new(0.28448, 3.9155, 4.3654), Triangles = 120 },
		{ Mesh = "roof/sheet_4_left__Wood", Material = "Wood", Middle = Vector3.new(-0.080017, 1.6209, -1.9056), Size = Vector3.new(0.35999, 3.9285, 4.3493), Triangles = 208 },
	},
	["roof/sheet_4_right"] = {
		{ Mesh = "roof/sheet_4_right__Paint", Material = "Paint", Middle = Vector3.new(0.28201, 1.6293, -1.8774), Size = Vector3.new(0.028015, 4.0621, 4.4822), Triangles = 20 },
		{ Mesh = "roof/sheet_4_right__Rust", Material = "Rust", Middle = Vector3.new(0.14075, 1.6704, -1.8037), Size = Vector3.new(0.28149, 3.9171, 4.3671), Triangles = 120 },
		{ Mesh = "roof/sheet_4_right__Wood", Material = "Wood", Middle = Vector3.new(0.080017, 1.6209, -1.9056), Size = Vector3.new(0.35999, 3.9285, 4.3493), Triangles = 208 },
	},
	["roof/sheet_ridge"] = {
		{ Mesh = "roof/sheet_ridge__Rust", Material = "Rust", Middle = Vector3.new(0, -0.024506, 0), Size = Vector3.new(2, 0.20697, 0.42004), Triangles = 36 },
		{ Mesh = "roof/sheet_ridge__Wood", Material = "Wood", Middle = Vector3.new(0, -0.13, 0), Size = Vector3.new(2, 0.16003, 0.050049), Triangles = 28 },
	},
	["shore/anchor"] = {
		{ Mesh = "shore/anchor__Rust", Material = "Rust", Middle = Vector3.new(0, 0.33423, -0.81992), Size = Vector3.new(1.354, 1.094, 1.7446), Triangles = 424 },
	},
	["shore/boat_cover"] = {
		{ Mesh = "shore/boat_cover__Cloth", Material = "Cloth", Middle = Vector3.new(0, 0.59583, -0.15112), Size = Vector3.new(1.5195, 0.38904, 4.2023), Triangles = 720 },
		{ Mesh = "shore/boat_cover__Rope", Material = "Rope", Middle = Vector3.new(-0.00048828, 0.35242, 0.24289), Size = Vector3.new(1.4878, 0.26843, 2.5745), Triangles = 96 },
	},
	["shore/buoy"] = {
		{ Mesh = "shore/buoy__Paint", Material = "Paint", Middle = Vector3.new(0.0022278, 0.30432, -0.00064087), Size = Vector3.new(0.52069, 0.63135, 0.51825), Triangles = 316 },
		{ Mesh = "shore/buoy__Rope", Material = "Rope", Middle = Vector3.new(0, 0.60001, -0.00036621), Size = Vector3.new(0.16565, 0.15753, 0.028442), Triangles = 100 },
	},
	["shore/buoys"] = {
		{ Mesh = "shore/buoys__Paint", Material = "Paint", Middle = Vector3.new(0, 1.195, 0.12997), Size = Vector3.new(0.46265, 0.63, 0.19), Triangles = 400 },
		{ Mesh = "shore/buoys__Rope", Material = "Rope", Middle = Vector3.new(-0.00039673, 1.4752, 0.094849), Size = Vector3.new(0.3288, 0.45331, 0.061035), Triangles = 60 },
		{ Mesh = "shore/buoys__Rust", Material = "Rust", Middle = Vector3.new(-0.00054932, 1.6998, 0.045013), Size = Vector3.new(0.014893, 0.015137, 0.090027), Triangles = 16 },
	},
	["shore/hull"] = {
		{ Mesh = "shore/hull__Paint", Material = "Paint", Middle = Vector3.new(-0.00030518, 0.15561, -0.24976), Size = Vector3.new(1.6598, 1.2474, 5.1677), Triangles = 604 },
		{ Mesh = "shore/hull__Wood", Material = "Wood", Middle = Vector3.new(0, 0.1994, -0.19568), Size = Vector3.new(1.6029, 1.0437, 5.0559), Triangles = 928 },
	},
	["shore/net_hung"] = {
		{ Mesh = "shore/net_hung__Endgrain", Material = "Endgrain", Middle = Vector3.new(-0.00030518, 0.79984, -0.00015259), Size = Vector3.new(3.5026, 2.8036, 0.10785), Triangles = 34 },
		{ Mesh = "shore/net_hung__Net", Material = "Net", Middle = Vector3.new(0, 1.2315, 0.047485), Size = Vector3.new(2.84, 1.6971, 0.32483), Triangles = 168 },
		{ Mesh = "shore/net_hung__Paint", Material = "Paint", Middle = Vector3.new(0, 0.72855, 0.033081), Size = Vector3.new(2.9255, 0.7796, 0.38159), Triangles = 512 },
		{ Mesh = "shore/net_hung__Wood", Material = "Wood", Middle = Vector3.new(-0.00030518, 0.80164, 0.01886), Size = Vector3.new(3.5026, 2.8073, 0.16626), Triangles = 92 },
	},
	["shore/net_pile"] = {
		{ Mesh = "shore/net_pile__Net", Material = "Net", Middle = Vector3.new(-0.014618, 0.27029, -0.0069275), Size = Vector3.new(1.6248, 0.52814, 1.1913), Triangles = 420 },
		{ Mesh = "shore/net_pile__Paint", Material = "Paint", Middle = Vector3.new(0.14041, 0.30429, -0.015594), Size = Vector3.new(1.3655, 0.26825, 1.0638), Triangles = 336 },
		{ Mesh = "shore/net_pile__Rope", Material = "Rope", Middle = Vector3.new(-0.051605, 0.20526, 0.0005188), Size = Vector3.new(2.0213, 0.41748, 1.3852), Triangles = 448 },
	},
	["shore/oars"] = {
		{ Mesh = "shore/oars__Paint", Material = "Paint", Middle = Vector3.new(-0.0098572, 0.30042, 0.38055), Size = Vector3.new(0.35748, 0.5741, 0.14734), Triangles = 40 },
		{ Mesh = "shore/oars__Wood", Material = "Wood", Middle = Vector3.new(-0.0061951, 1.3859, 0.13217), Size = Vector3.new(0.20258, 1.7126, 0.43488), Triangles = 48 },
	},
	["shore/pot"] = {
		{ Mesh = "shore/pot__Net", Material = "Net", Middle = Vector3.new(0, 0.21753, 0), Size = Vector3.new(0.78003, 0.375, 0.55005), Triangles = 38 },
		{ Mesh = "shore/pot__Rope", Material = "Rope", Middle = Vector3.new(0.25104, 0.056396, 0.41495), Size = Vector3.new(0.41455, 0.10242, 0.28619), Triangles = 46 },
		{ Mesh = "shore/pot__Wood", Material = "Wood", Middle = Vector3.new(0, 0.20377, 0), Size = Vector3.new(0.81006, 0.40753, 0.56006), Triangles = 538 },
	},
	["shore/pots"] = {
		{ Mesh = "shore/pots__Net", Material = "Net", Middle = Vector3.new(-0.044189, 0.42252, 0), Size = Vector3.new(1.7449, 0.78497, 0.72241), Triangles = 114 },
		{ Mesh = "shore/pots__Rope", Material = "Rope", Middle = Vector3.new(0.2207, 0.26218, 0.40997), Size = Vector3.new(1.2605, 0.51385, 0.43909), Triangles = 138 },
		{ Mesh = "shore/pots__Wood", Material = "Wood", Middle = Vector3.new(-0.04425, 0.40936, 0), Size = Vector3.new(1.7756, 0.81873, 0.73938), Triangles = 1614 },
	},
	["shore/rack"] = {
		{ Mesh = "shore/rack__Cloth", Material = "Cloth", Middle = Vector3.new(-0.048553, 0.78271, 0.050934), Size = Vector3.new(2.1691, 1.0857, 0.93573), Triangles = 720 },
		{ Mesh = "shore/rack__Endgrain", Material = "Endgrain", Middle = Vector3.new(-9.1553e-05, 0.84952, -0.0007019), Size = Vector3.new(3.2028, 2.5262, 1.487), Triangles = 80 },
		{ Mesh = "shore/rack__Wood", Material = "Wood", Middle = Vector3.new(-9.1553e-05, 0.84952, -0.0007019), Size = Vector3.new(3.2028, 2.5262, 1.487), Triangles = 232 },
	},
	["shore/rope"] = {
		{ Mesh = "shore/rope__Rope", Material = "Rope", Middle = Vector3.new(0.0019531, 0.10013, 0.0019226), Size = Vector3.new(0.61792, 0.21722, 0.63666), Triangles = 1196 },
	},
	["shore/rowboat"] = {
		{ Mesh = "shore/rowboat__Paint", Material = "Paint", Middle = Vector3.new(6.1035e-05, 0.37659, -0.25128), Size = Vector3.new(1.4808, 0.87317, 4.4075), Triangles = 568 },
		{ Mesh = "shore/rowboat__Rust", Material = "Rust", Middle = Vector3.new(-9.1553e-05, 0.56406, 0.54602), Size = Vector3.new(1.4147, 0.080017, 0.023926), Triangles = 32 },
		{ Mesh = "shore/rowboat__Wood", Material = "Wood", Middle = Vector3.new(0, 0.34448, -0.19888), Size = Vector3.new(1.423, 0.69531, 4.2978), Triangles = 1100 },
	},
	["shore/smack"] = {
		{ Mesh = "shore/smack__Cloth", Material = "Cloth", Middle = Vector3.new(0.05603, 2.6426, 0.069244), Size = Vector3.new(0.255, 0.26648, 2.4077), Triangles = 60 },
		{ Mesh = "shore/smack__Glass", Material = "Glass", Middle = Vector3.new(0, 2.1871, 1.705), Size = Vector3.new(1.34, 0.59998, 1.29), Triangles = 6 },
		{ Mesh = "shore/smack__Paint", Material = "Paint", Middle = Vector3.new(0.0012207, 1.2986, -0.47867), Size = Vector3.new(2.6576, 2.7171, 8.7626), Triangles = 1336 },
		{ Mesh = "shore/smack__Rope", Material = "Rope", Middle = Vector3.new(0.00085449, 1.8195, 0.026459), Size = Vector3.new(2.7893, 2.0309, 3.1863), Triangles = 960 },
		{ Mesh = "shore/smack__RopeTarred", Material = "RopeTarred", Middle = Vector3.new(0, 3.3611, -1.6808), Size = Vector3.new(2.4524, 3.9984, 5.9195), Triangles = 96 },
		{ Mesh = "shore/smack__Rust", Material = "Rust", Middle = Vector3.new(0.36002, 2.9221, 2), Size = Vector3.new(0.093933, 0.55005, 0.093994), Triangles = 28 },
		{ Mesh = "shore/smack__Wood", Material = "Wood", Middle = Vector3.new(0, 2.7987, -0.3978), Size = Vector3.new(2.6022, 5.6066, 8.5956), Triangles = 2210 },
	},
	["shore/wreck"] = {
		{ Mesh = "shore/wreck__Paint", Material = "Paint", Middle = Vector3.new(-0.0224, 0.68024, 1.085), Size = Vector3.new(3.1119, 0.87061, 5.8707), Triangles = 716 },
		{ Mesh = "shore/wreck__Wood", Material = "Wood", Middle = Vector3.new(-0.021912, 1.0322, -0.26492), Size = Vector3.new(3.1971, 2.3445, 9.5298), Triangles = 1880 },
	},
	["strand/cobbles_a"] = {
		{ Mesh = "strand/cobbles_a__Shingle", Material = "Shingle", Middle = Vector3.new(-0.036407, 0.067963, -0.080963), Size = Vector3.new(1.3862, 0.24164, 1.2476), Triangles = 1183 },
	},
	["strand/cobbles_b"] = {
		{ Mesh = "strand/cobbles_b__Shingle", Material = "Shingle", Middle = Vector3.new(-0.041901, 0.063721, -0.030853), Size = Vector3.new(1.9437, 0.24951, 1.6688), Triangles = 919 },
	},
	["strand/crate_broken"] = {
		{ Mesh = "strand/crate_broken__Wood", Material = "Wood", Middle = Vector3.new(-0.053162, 0.10565, -0.1022), Size = Vector3.new(1.0042, 0.57532, 0.94232), Triangles = 364 },
	},
	["strand/drift_branch"] = {
		{ Mesh = "strand/drift_branch__Drift", Material = "Drift", Middle = Vector3.new(0.014557, 0.27469, 0.10767), Size = Vector3.new(1.8349, 0.5755, 0.61279), Triangles = 346 },
	},
	["strand/drift_log"] = {
		{ Mesh = "strand/drift_log__Drift", Material = "Drift", Middle = Vector3.new(-0.00039673, 0.19882, 0.1192), Size = Vector3.new(3.4312, 0.55951, 0.68176), Triangles = 346 },
		{ Mesh = "strand/drift_log__Endgrain", Material = "Endgrain", Middle = Vector3.new(-0.00039673, 0.11911, 0.076416), Size = Vector3.new(3.4312, 0.39178, 0.41443), Triangles = 22 },
	},
	["strand/drift_tree"] = {
		{ Mesh = "strand/drift_tree__Drift", Material = "Drift", Middle = Vector3.new(-0.27823, 0.24188, 0.085052), Size = Vector3.new(5.7847, 1.6613, 2.1957), Triangles = 1116 },
		{ Mesh = "strand/drift_tree__Endgrain", Material = "Endgrain", Middle = Vector3.new(-0.005188, 0.14139, 0.097961), Size = Vector3.new(5.2386, 0.88397, 0.84766), Triangles = 22 },
	},
	["strand/pebbles_a"] = {
		{ Mesh = "strand/pebbles_a__Shingle", Material = "Shingle", Middle = Vector3.new(0.029816, 0.011047, -0.031342), Size = Vector3.new(1.2326, 0.064453, 0.90204), Triangles = 1205 },
	},
	["strand/pebbles_b"] = {
		{ Mesh = "strand/pebbles_b__Shingle", Material = "Shingle", Middle = Vector3.new(0.032043, 0.01474, 0.054932), Size = Vector3.new(1.2725, 0.067932, 1.2299), Triangles = 1072 },
	},
	["strand/plank"] = {
		{ Mesh = "strand/plank__Wood", Material = "Wood", Middle = Vector3.new(0.085754, 0.00082397, 0.0021667), Size = Vector3.new(1.0129, 0.076111, 0.16254), Triangles = 56 },
	},
	["strand/sticks"] = {
		{ Mesh = "strand/sticks__Drift", Material = "Drift", Middle = Vector3.new(0.096344, 0.020538, 0.036377), Size = Vector3.new(2.3491, 0.06134, 0.97717), Triangles = 676 },
	},
	["strand/wrack_a"] = {
		{ Mesh = "strand/wrack_a__Kelp", Material = "Kelp", Middle = Vector3.new(0.039581, 0.072357, -0.035828), Size = Vector3.new(3.2081, 0.18378, 1.1475), Triangles = 9028 },
	},
	["strand/wrack_b"] = {
		{ Mesh = "strand/wrack_b__Kelp", Material = "Kelp", Middle = Vector3.new(0.1947, 0.064941, 0.032654), Size = Vector3.new(2.6844, 0.16736, 1.3917), Triangles = 6468 },
	},
	["tool/axe"] = {
		{ Mesh = "tool/axe__Endgrain", Material = "Endgrain", Middle = Vector3.new(0, 0.1355, 0.0062256), Size = Vector3.new(0.02356, 0.81104, 0.057495), Triangles = 20 },
		{ Mesh = "tool/axe__Haft", Material = "Haft", Middle = Vector3.new(0, 0.1355, 0.0083923), Size = Vector3.new(0.031006, 0.81104, 0.0672), Triangles = 240 },
		{ Mesh = "tool/axe__Iron", Material = "Iron", Middle = Vector3.new(0, 0.491, -0.032013), Size = Vector3.new(0.03894, 0.10797, 0.17999), Triangles = 236 },
		{ Mesh = "tool/axe__Steel", Material = "Steel", Middle = Vector3.new(0, 0.4895, -0.129), Size = Vector3.new(0.0091553, 0.12305, 0.039978), Triangles = 80 },
	},
	["tool/bottle"] = {
		{ Mesh = "tool/bottle__Bottle", Material = "Bottle", Middle = Vector3.new(0, 0.14301, 0), Size = Vector3.new(0.074951, 0.28601, 0.074951), Triangles = 648 },
		{ Mesh = "tool/bottle__Haft", Material = "Haft", Middle = Vector3.new(0, 0.28452, 0), Size = Vector3.new(0.022949, 0.028992, 0.022949), Triangles = 60 },
		{ Mesh = "tool/bottle__Label", Material = "Label", Middle = Vector3.new(0.019043, 0.091003, 0.00057983), Size = Vector3.new(0.038086, 0.026001, 0.075012), Triangles = 144 },
		{ Mesh = "tool/bottle__Paper", Material = "Paper", Middle = Vector3.new(0.018951, 0.091003, 0.00061035), Size = Vector3.new(0.037903, 0.078003, 0.074585), Triangles = 144 },
	},
	["tool/firewood"] = {
		{ Mesh = "tool/firewood__Bark", Material = "Bark", Middle = Vector3.new(0.00012207, 0.15198, -0.0044556), Size = Vector3.new(0.3645, 0.30334, 0.4259), Triangles = 216 },
		{ Mesh = "tool/firewood__Cord", Material = "Cord", Middle = Vector3.new(-6.1035e-05, 0.18149, 0.0025024), Size = Vector3.new(0.3761, 0.36517, 0.23535), Triangles = 360 },
		{ Mesh = "tool/firewood__Endgrain", Material = "Endgrain", Middle = Vector3.new(-0.00067139, 0.17899, -0.0044556), Size = Vector3.new(0.36145, 0.35797, 0.4259), Triangles = 72 },
		{ Mesh = "tool/firewood__Haft", Material = "Haft", Middle = Vector3.new(0.00012207, 0.17899, -0.0044556), Size = Vector3.new(0.3645, 0.35797, 0.4259), Triangles = 144 },
	},
	["tool/lantern"] = {
		{ Mesh = "tool/lantern__Glass", Material = "Glass", Middle = Vector3.new(0, -0.21152, 0), Size = Vector3.new(0.11304, 0.11298, 0.11304), Triangles = 240 },
		{ Mesh = "tool/lantern__Glow", Material = "Glow", Middle = Vector3.new(0, -0.229, 0), Size = Vector3.new(0.016968, 0.047974, 0.0093994), Triangles = 92 },
		{ Mesh = "tool/lantern__Iron", Material = "Iron", Middle = Vector3.new(0, -0.17596, 0), Size = Vector3.new(0.18604, 0.35803, 0.16199), Triangles = 1728 },
		{ Mesh = "tool/lantern__Rope", Material = "Rope", Middle = Vector3.new(0, -0.25598, 0), Size = Vector3.new(0.014038, 0.01001, 0.0030518), Triangles = 28 },
	},
	["tool/log"] = {
		{ Mesh = "tool/log__Bark", Material = "Bark", Middle = Vector3.new(0, 0.12674, -0.00024414), Size = Vector3.new(0.90002, 0.26227, 0.29541), Triangles = 396 },
		{ Mesh = "tool/log__Endgrain", Material = "Endgrain", Middle = Vector3.new(0, 0.12396, -0.00024414), Size = Vector3.new(0.90002, 0.25671, 0.29541), Triangles = 60 },
	},
	["tool/matches"] = {
		{ Mesh = "tool/matches__Haft", Material = "Haft", Middle = Vector3.new(0.00033569, 0.0086975, 0.043121), Size = Vector3.new(0.055481, 0.0067749, 0.09137), Triangles = 672 },
		{ Mesh = "tool/matches__Label", Material = "Label", Middle = Vector3.new(0, 0.015289, 0.019409), Size = Vector3.new(0.06604, 0.030579, 0.1488), Triangles = 874 },
		{ Mesh = "tool/matches__Paper", Material = "Paper", Middle = Vector3.new(0, 0.015137, 0.022797), Size = Vector3.new(0.06665, 0.030273, 0.15558), Triangles = 170 },
	},
	["tool/rope"] = {
		{ Mesh = "tool/rope__Cord", Material = "Cord", Middle = Vector3.new(0.0049133, 0.032043, 0.029907), Size = Vector3.new(0.4245, 0.078979, 0.45947), Triangles = 3624 },
	},
	["tool/sack"] = {
		{ Mesh = "tool/sack__Cord", Material = "Cord", Middle = Vector3.new(0.028992, 0.43423, 0.055908), Size = Vector3.new(0.10535, 0.15289, 0.18811), Triangles = 428 },
		{ Mesh = "tool/sack__Sacking", Material = "Sacking", Middle = Vector3.new(0.006958, 0.31625, 0.0016174), Size = Vector3.new(0.46802, 0.63251, 0.34747), Triangles = 870 },
	},
	["tool/tin"] = {
		{ Mesh = "tool/tin__Label", Material = "Label", Middle = Vector3.new(-6.1035e-05, 0.055023, 0), Size = Vector3.new(0.075439, 0.085999, 0.075806), Triangles = 144 },
		{ Mesh = "tool/tin__Paper", Material = "Paper", Middle = Vector3.new(-6.1035e-05, 0.054993, 0), Size = Vector3.new(0.07605, 0.037964, 0.076416), Triangles = 144 },
		{ Mesh = "tool/tin__Steel", Material = "Steel", Middle = Vector3.new(0, 0.054993, 0), Size = Vector3.new(0.077637, 0.10999, 0.077637), Triangles = 2160 },
	},
	["tower/floor"] = {
		{ Mesh = "tower/floor__Plank", Material = "Plank", Middle = Vector3.new(0.04361, -0.045013, 0.04361), Size = Vector3.new(5.0328, 0.090027, 5.0328), Triangles = 112 },
	},
	["tower/foot"] = {
		{ Mesh = "tower/foot__Rubble", Material = "Rubble", Middle = Vector3.new(0, -0.59, 0), Size = Vector3.new(6.9, 1.22, 6.9), Triangles = 192 },
		{ Mesh = "tower/foot__Stone", Material = "Stone", Middle = Vector3.new(0.00067139, -0.60059, -0.0032654), Size = Vector3.new(6.9653, 1.1888, 6.9727), Triangles = 4522 },
	},
	["tower/gallery"] = {
		{ Mesh = "tower/gallery__Mortar", Material = "Mortar", Middle = Vector3.new(0, -0.375, 0), Size = Vector3.new(4.84, 0.75, 4.84), Triangles = 448 },
		{ Mesh = "tower/gallery__Rust", Material = "Rust", Middle = Vector3.new(0, 0.53674, 0), Size = Vector3.new(4.6857, 1.0735, 4.6857), Triangles = 1472 },
	},
	["tower/hatch"] = {
		{ Mesh = "tower/hatch__Plank", Material = "Plank", Middle = Vector3.new(0.45413, -0.035004, 0.25183), Size = Vector3.new(1.9083, 0.070007, 2.3163), Triangles = 92 },
		{ Mesh = "tower/hatch__Wood", Material = "Wood", Middle = Vector3.new(0.52731, -0.059998, 0.2309), Size = Vector3.new(1.1546, 0.12, 2.3383), Triangles = 56 },
	},
	["tower/lamp"] = {
		{ Mesh = "tower/lamp__Glass", Material = "Glass", Middle = Vector3.new(0, 1.51, 0), Size = Vector3.new(0.89001, 1.02, 0.89001), Triangles = 740 },
		{ Mesh = "tower/lamp__Glow", Material = "Glow", Middle = Vector3.new(0, 1.47, 0), Size = Vector3.new(0.14001, 0.29999, 0.14001), Triangles = 32 },
		{ Mesh = "tower/lamp__Rust", Material = "Rust", Middle = Vector3.new(0, 0.5, 0), Size = Vector3.new(0.77991, 1, 0.80005), Triangles = 154 },
	},
	["tower/lantern"] = {
		{ Mesh = "tower/lantern__Glass", Material = "Glass", Middle = Vector3.new(0, 1.525, 0), Size = Vector3.new(2.7, 1.65, 2.5679), Triangles = 18 },
		{ Mesh = "tower/lantern__Paint", Material = "Paint", Middle = Vector3.new(0, 1.885, 0), Size = Vector3.new(3.2, 3.77, 3.2), Triangles = 1492 },
		{ Mesh = "tower/lantern__Rust", Material = "Rust", Middle = Vector3.new(-0.024994, 4.1, 0), Size = Vector3.new(0.64996, 0.79999, 0.034058), Triangles = 40 },
	},
	["tower/ring"] = {
		{ Mesh = "tower/ring__Mortar", Material = "Mortar", Middle = Vector3.new(0, 1.5, 0), Size = Vector3.new(6, 3, 6), Triangles = 768 },
	},
	["tower/ring_door"] = {
		{ Mesh = "tower/ring_door__Mortar", Material = "Mortar", Middle = Vector3.new(0, 1.5, -0.024231), Size = Vector3.new(6, 3, 5.9515), Triangles = 920 },
		{ Mesh = "tower/ring_door__Stone", Material = "Stone", Middle = Vector3.new(0, 1.095, 3.0442), Size = Vector3.new(1.6, 2.45, 1.0117), Triangles = 116 },
	},
	["tower/ring_window"] = {
		{ Mesh = "tower/ring_window__Glass", Material = "Glass", Middle = Vector3.new(0, 1.605, 2.6496), Size = Vector3.new(0.59998, 0.72998, 0.0039062), Triangles = 12 },
		{ Mesh = "tower/ring_window__Mortar", Material = "Mortar", Middle = Vector3.new(0, 1.5, 0), Size = Vector3.new(6, 3, 6), Triangles = 1072 },
		{ Mesh = "tower/ring_window__Paint", Material = "Paint", Middle = Vector3.new(0, 1.6025, 2.6496), Size = Vector3.new(0.68506, 0.82501, 0.036011), Triangles = 196 },
		{ Mesh = "tower/ring_window__Stone", Material = "Stone", Middle = Vector3.new(0, 1.11, 2.7185), Size = Vector3.new(0.97998, 0.099976, 0.54517), Triangles = 32 },
	},
	["tower/stair"] = {
		{ Mesh = "tower/stair__Rust", Material = "Rust", Middle = Vector3.new(0.0050354, 2.0766, -0.0040588), Size = Vector3.new(2.0255, 3.7781, 2.0251), Triangles = 444 },
		{ Mesh = "tower/stair__Stone", Material = "Stone", Middle = Vector3.new(-0.004364, 1.5088, 0.004364), Size = Vector3.new(4.8934, 2.9825, 4.8934), Triangles = 192 },
	},
	["wall/gate_4"] = {
		{ Mesh = "wall/gate_4__Paint", Material = "Paint", Middle = Vector3.new(0.0026245, 1.237, 0.02533), Size = Vector3.new(3.9993, 2.7311, 0.057373), Triangles = 636 },
		{ Mesh = "wall/gate_4__Wood", Material = "Wood", Middle = Vector3.new(0, 1.3, -0.070007), Size = Vector3.new(4, 2.6, 0.14001), Triangles = 84 },
	},
	["wall/lap_a"] = {
		{ Mesh = "wall/lap_a__Paint", Material = "Paint", Middle = Vector3.new(-0.00036621, 1.2453, 0.018219), Size = Vector3.new(2.0015, 2.7294, 0.038025), Triangles = 500 },
		{ Mesh = "wall/lap_a__Wood", Material = "Wood", Middle = Vector3.new(0, 1.3, -0.049988), Size = Vector3.new(2, 2.6, 0.099976), Triangles = 168 },
	},
	["wall/lap_b"] = {
		{ Mesh = "wall/lap_b__Paint", Material = "Paint", Middle = Vector3.new(0.00057983, 1.2424, 0.018188), Size = Vector3.new(2.0018, 2.7303, 0.037964), Triangles = 460 },
		{ Mesh = "wall/lap_b__Wood", Material = "Wood", Middle = Vector3.new(0, 1.3, -0.049988), Size = Vector3.new(2, 2.6, 0.099976), Triangles = 168 },
	},
	["wall/lap_broken"] = {
		{ Mesh = "wall/lap_broken__Paint", Material = "Paint", Middle = Vector3.new(0.0005188, 1.2453, 0.018341), Size = Vector3.new(2.0032, 2.7305, 0.038269), Triangles = 472 },
		{ Mesh = "wall/lap_broken__Wood", Material = "Wood", Middle = Vector3.new(0, 1.3, -0.049988), Size = Vector3.new(2, 2.6, 0.099976), Triangles = 168 },
	},
	["wall/lap_door"] = {
		{ Mesh = "wall/lap_door__Paint", Material = "Paint", Middle = Vector3.new(6.1035e-05, 1.2417, 0.018188), Size = Vector3.new(2.0017, 2.7309, 0.037964), Triangles = 660 },
		{ Mesh = "wall/lap_door__Wood", Material = "Wood", Middle = Vector3.new(0, 1.3, -0.049988), Size = Vector3.new(2, 2.6, 0.099976), Triangles = 224 },
	},
	["wall/lap_half"] = {
		{ Mesh = "wall/lap_half__Paint", Material = "Paint", Middle = Vector3.new(0, 1.2449, 0.018188), Size = Vector3.new(1.001, 2.7285, 0.037964), Triangles = 360 },
		{ Mesh = "wall/lap_half__Wood", Material = "Wood", Middle = Vector3.new(0, 1.3, -0.049988), Size = Vector3.new(1, 2.6, 0.099976), Triangles = 168 },
	},
	["wall/lap_window"] = {
		{ Mesh = "wall/lap_window__Paint", Material = "Paint", Middle = Vector3.new(6.1035e-05, 1.2463, 0.018219), Size = Vector3.new(2.0012, 2.7322, 0.038025), Triangles = 560 },
		{ Mesh = "wall/lap_window__Wood", Material = "Wood", Middle = Vector3.new(0, 1.3, -0.049988), Size = Vector3.new(2, 2.6, 0.099976), Triangles = 224 },
	},
	["wall/log_a"] = {
		{ Mesh = "wall/log_a__Mortar", Material = "Mortar", Middle = Vector3.new(0, 1.3, -0.13), Size = Vector3.new(2, 2.2473, 0.10999), Triangles = 40 },
		{ Mesh = "wall/log_a__Wood", Material = "Wood", Middle = Vector3.new(-3.0518e-05, 1.2987, -0.12982), Size = Vector3.new(2.0036, 2.6221, 0.28137), Triangles = 660 },
	},
	["wall/log_b"] = {
		{ Mesh = "wall/log_b__Mortar", Material = "Mortar", Middle = Vector3.new(0, 1.3, -0.13), Size = Vector3.new(2, 2.2473, 0.10999), Triangles = 40 },
		{ Mesh = "wall/log_b__Wood", Material = "Wood", Middle = Vector3.new(-3.0518e-05, 1.2975, -0.1286), Size = Vector3.new(2.0036, 2.6199, 0.276), Triangles = 660 },
	},
	["wall/log_broken"] = {
		{ Mesh = "wall/log_broken__Mortar", Material = "Mortar", Middle = Vector3.new(0, 1.6545, -0.13), Size = Vector3.new(2, 1.0654, 0.10999), Triangles = 12 },
		{ Mesh = "wall/log_broken__Wood", Material = "Wood", Middle = Vector3.new(-3.0518e-05, 1.3, -0.13083), Size = Vector3.new(2.0035, 2.6212, 0.2796), Triangles = 660 },
	},
	["wall/log_door"] = {
		{ Mesh = "wall/log_door__Endgrain", Material = "Endgrain", Middle = Vector3.new(0.00012207, 1.0621, -0.12997), Size = Vector3.new(1.0137, 2.1472, 0.26398), Triangles = 144 },
		{ Mesh = "wall/log_door__Mortar", Material = "Mortar", Middle = Vector3.new(0, 1.3, -0.13), Size = Vector3.new(2, 2.2473, 0.10999), Triangles = 72 },
		{ Mesh = "wall/log_door__Wood", Material = "Wood", Middle = Vector3.new(0, 1.2984, -0.13046), Size = Vector3.new(2.015, 2.6219, 0.28094), Triangles = 1256 },
	},
	["wall/log_half"] = {
		{ Mesh = "wall/log_half__Mortar", Material = "Mortar", Middle = Vector3.new(0, 1.3, -0.13), Size = Vector3.new(1, 2.2473, 0.10999), Triangles = 40 },
		{ Mesh = "wall/log_half__Wood", Material = "Wood", Middle = Vector3.new(-6.1035e-05, 1.3004, -0.12885), Size = Vector3.new(1.0063, 2.6204, 0.28333), Triangles = 660 },
	},
	["wall/log_window"] = {
		{ Mesh = "wall/log_window__Endgrain", Material = "Endgrain", Middle = Vector3.new(-0.00045776, 1.5346, -0.13028), Size = Vector3.new(0.91217, 1.2036, 0.26154), Triangles = 80 },
		{ Mesh = "wall/log_window__Mortar", Material = "Mortar", Middle = Vector3.new(0, 1.3, -0.13), Size = Vector3.new(2, 2.2473, 0.10999), Triangles = 56 },
		{ Mesh = "wall/log_window__Wood", Material = "Wood", Middle = Vector3.new(0.0014038, 1.3001, -0.12936), Size = Vector3.new(2.0088, 2.6258, 0.28131), Triangles = 1016 },
	},
	["wall/partition"] = {
		{ Mesh = "wall/partition__Plank", Material = "Plank", Middle = Vector3.new(0, 1.3, 0), Size = Vector3.new(2, 2.6, 0.099976), Triangles = 4 },
	},
	["wall/partition_door"] = {
		{ Mesh = "wall/partition_door__Plank", Material = "Plank", Middle = Vector3.new(0, 1.3, 0), Size = Vector3.new(2, 2.6, 0.099976), Triangles = 12 },
		{ Mesh = "wall/partition_door__Wood", Material = "Wood", Middle = Vector3.new(0, 1.055, 0), Size = Vector3.new(1.0601, 2.11, 0.15002), Triangles = 84 },
	},
	["wall/plank_a"] = {
		{ Mesh = "wall/plank_a__Paint", Material = "Paint", Middle = Vector3.new(0.0011597, 1.2263, 0.016388), Size = Vector3.new(1.9994, 2.7477, 0.0401), Triangles = 320 },
		{ Mesh = "wall/plank_a__Wood", Material = "Wood", Middle = Vector3.new(0, 1.3, -0.067505), Size = Vector3.new(2, 2.6, 0.13501), Triangles = 196 },
	},
	["wall/plank_b"] = {
		{ Mesh = "wall/plank_b__Paint", Material = "Paint", Middle = Vector3.new(-0.0010681, 1.2272, 0.015839), Size = Vector3.new(1.9924, 2.7458, 0.038025), Triangles = 288 },
		{ Mesh = "wall/plank_b__Wood", Material = "Wood", Middle = Vector3.new(0, 1.3, -0.049988), Size = Vector3.new(2, 2.6, 0.099976), Triangles = 168 },
	},
	["wall/plank_broken"] = {
		{ Mesh = "wall/plank_broken__Paint", Material = "Paint", Middle = Vector3.new(-0.18835, 1.2296, 0.017059), Size = Vector3.new(1.6134, 2.7412, 0.040588), Triangles = 300 },
		{ Mesh = "wall/plank_broken__Wood", Material = "Wood", Middle = Vector3.new(0, 1.3, -0.067505), Size = Vector3.new(2, 2.6, 0.13501), Triangles = 196 },
	},
	["wall/plank_door"] = {
		{ Mesh = "wall/plank_door__Paint", Material = "Paint", Middle = Vector3.new(-0.0025635, 1.2256, 0.017242), Size = Vector3.new(1.9989, 2.7501, 0.040588), Triangles = 448 },
		{ Mesh = "wall/plank_door__Wood", Material = "Wood", Middle = Vector3.new(0, 1.3, -0.049988), Size = Vector3.new(2, 2.6, 0.099976), Triangles = 224 },
	},
	["wall/plank_half"] = {
		{ Mesh = "wall/plank_half__Paint", Material = "Paint", Middle = Vector3.new(-0.00067139, 1.2266, 0.01413), Size = Vector3.new(0.99048, 2.7471, 0.034973), Triangles = 160 },
		{ Mesh = "wall/plank_half__Wood", Material = "Wood", Middle = Vector3.new(0, 1.3, -0.067505), Size = Vector3.new(1.0121, 2.6, 0.13501), Triangles = 196 },
	},
	["wall/plank_window"] = {
		{ Mesh = "wall/plank_window__Paint", Material = "Paint", Middle = Vector3.new(-0.00073242, 1.2256, 0.016479), Size = Vector3.new(1.9916, 2.7499, 0.039307), Triangles = 384 },
		{ Mesh = "wall/plank_window__Wood", Material = "Wood", Middle = Vector3.new(0, 1.3, -0.049988), Size = Vector3.new(2, 2.6, 0.099976), Triangles = 224 },
	},
	["wall/stone_a"] = {
		{ Mesh = "wall/stone_a__Rubble", Material = "Rubble", Middle = Vector3.new(0, 1.3, -0.25), Size = Vector3.new(2, 2.6, 0.5), Triangles = 6 },
		{ Mesh = "wall/stone_a__Stone", Material = "Stone", Middle = Vector3.new(-0.00033569, 1.3, -0.25015), Size = Vector3.new(1.9872, 2.5899, 0.65948), Triangles = 3126 },
	},
	["wall/stone_b"] = {
		{ Mesh = "wall/stone_b__Rubble", Material = "Rubble", Middle = Vector3.new(0, 1.3, -0.25), Size = Vector3.new(2, 2.6, 0.5), Triangles = 6 },
		{ Mesh = "wall/stone_b__Stone", Material = "Stone", Middle = Vector3.new(0.00018311, 1.3, -0.24899), Size = Vector3.new(1.9868, 2.5895, 0.65973), Triangles = 3130 },
	},
	["wall/stone_broken"] = {
		{ Mesh = "wall/stone_broken__Rubble", Material = "Rubble", Middle = Vector3.new(0, 0.91684, -0.25), Size = Vector3.new(2, 1.8337, 0.5), Triangles = 50 },
		{ Mesh = "wall/stone_broken__Stone", Material = "Stone", Middle = Vector3.new(-0.00091553, 0.95642, -0.24942), Size = Vector3.new(2.1326, 1.9016, 0.65533), Triangles = 2358 },
	},
	["wall/stone_door"] = {
		{ Mesh = "wall/stone_door__Rubble", Material = "Rubble", Middle = Vector3.new(0, 1.3, -0.25), Size = Vector3.new(2, 2.6, 0.5), Triangles = 20 },
		{ Mesh = "wall/stone_door__Stone", Material = "Stone", Middle = Vector3.new(0.00015259, 1.2998, -0.25128), Size = Vector3.new(1.9876, 2.5878, 0.66235), Triangles = 1952 },
		{ Mesh = "wall/stone_door__Wood", Material = "Wood", Middle = Vector3.new(0, 2.12, -0.45001), Size = Vector3.new(1.4, 0.15002, 0.13), Triangles = 28 },
	},
	["wall/stone_half"] = {
		{ Mesh = "wall/stone_half__Rubble", Material = "Rubble", Middle = Vector3.new(0, 1.3, -0.25), Size = Vector3.new(1, 2.6, 0.5), Triangles = 6 },
		{ Mesh = "wall/stone_half__Stone", Material = "Stone", Middle = Vector3.new(9.1553e-05, 1.3002, -0.25165), Size = Vector3.new(0.98737, 2.5894, 0.65332), Triangles = 1608 },
	},
	["wall/stone_window"] = {
		{ Mesh = "wall/stone_window__Rubble", Material = "Rubble", Middle = Vector3.new(0, 1.3, -0.25), Size = Vector3.new(2, 2.6, 0.5), Triangles = 24 },
		{ Mesh = "wall/stone_window__Stone", Material = "Stone", Middle = Vector3.new(0.00030518, 1.2997, -0.22131), Size = Vector3.new(1.9872, 2.5889, 0.71228), Triangles = 2344 },
		{ Mesh = "wall/stone_window__Wood", Material = "Wood", Middle = Vector3.new(0, 2.12, -0.45001), Size = Vector3.new(1.3, 0.15002, 0.13), Triangles = 28 },
	},
	["window/boarded"] = {
		{ Mesh = "window/boarded__Glass", Material = "Glass", Middle = Vector3.new(0, 1.505, -0.049988), Size = Vector3.new(0.73999, 0.92999, 0.00354), Triangles = 12 },
		{ Mesh = "window/boarded__Paint", Material = "Paint", Middle = Vector3.new(0, 1.5488, 0.01001), Size = Vector3.new(1.2, 1.2975, 0.22998), Triangles = 396 },
		{ Mesh = "window/boarded__Wood", Material = "Wood", Middle = Vector3.new(-0.019257, 1.5304, 0.071472), Size = Vector3.new(1.3619, 1.1332, 0.030884), Triangles = 192 },
	},
	["window/broken"] = {
		{ Mesh = "window/broken__Glass", Material = "Glass", Middle = Vector3.new(0, 1.35, -0.049988), Size = Vector3.new(0.73999, 0.62, 0.0047607), Triangles = 12 },
		{ Mesh = "window/broken__Paint", Material = "Paint", Middle = Vector3.new(0, 1.5488, 0.01001), Size = Vector3.new(1.2, 1.2975, 0.22998), Triangles = 396 },
	},
	["window/deep"] = {
		{ Mesh = "window/deep__Glass", Material = "Glass", Middle = Vector3.new(0, 1.505, -0.22), Size = Vector3.new(0.73999, 0.92999, 0.0048218), Triangles = 12 },
		{ Mesh = "window/deep__Paint", Material = "Paint", Middle = Vector3.new(0, 1.4763, -0.16), Size = Vector3.new(1.12, 1.1475, 0.23004), Triangles = 336 },
	},
	["window/deep_broken"] = {
		{ Mesh = "window/deep_broken__Glass", Material = "Glass", Middle = Vector3.new(0, 1.505, -0.22), Size = Vector3.new(0.73999, 0.92999, 0.0022583), Triangles = 11 },
		{ Mesh = "window/deep_broken__Paint", Material = "Paint", Middle = Vector3.new(0, 1.4763, -0.16), Size = Vector3.new(1.12, 1.1475, 0.23004), Triangles = 336 },
	},
	["window/empty"] = {
		{ Mesh = "window/empty__Paint", Material = "Paint", Middle = Vector3.new(0, 1.5488, 0.01001), Size = Vector3.new(1.2, 1.2975, 0.22998), Triangles = 228 },
	},
	["window/loft"] = {
		{ Mesh = "window/loft__Glass", Material = "Glass", Middle = Vector3.new(0, 0.905, -0.049988), Size = Vector3.new(0.54004, 0.52997, 0.0056152), Triangles = 9 },
		{ Mesh = "window/loft__Paint", Material = "Paint", Middle = Vector3.new(0, 0.94876, 0.01001), Size = Vector3.new(1, 0.89752, 0.22998), Triangles = 396 },
	},
	["window/shutter"] = {
		{ Mesh = "window/shutter__Paint", Material = "Paint", Middle = Vector3.new(0.23041, 0.54999, 0.019989), Size = Vector3.new(0.44641, 1.1, 0.039978), Triangles = 100 },
		{ Mesh = "window/shutter__Rust", Material = "Rust", Middle = Vector3.new(0.14999, 0.60999, 0.022522), Size = Vector3.new(0.29999, 0.77002, 0.0050049), Triangles = 40 },
	},
	["window/whole"] = {
		{ Mesh = "window/whole__Glass", Material = "Glass", Middle = Vector3.new(0, 1.505, -0.050018), Size = Vector3.new(0.73999, 0.92999, 0.0056763), Triangles = 12 },
		{ Mesh = "window/whole__Paint", Material = "Paint", Middle = Vector3.new(0, 1.5488, 0.01001), Size = Vector3.new(1.2, 1.2975, 0.22998), Triangles = 424 },
	},
	["yard/bale"] = {
		{ Mesh = "yard/bale__Hay", Material = "Hay", Middle = Vector3.new(0.0043945, 0.23233, -0.0018311), Size = Vector3.new(0.84937, 0.40851, 0.44397), Triangles = 280 },
		{ Mesh = "yard/bale__Rope", Material = "Rope", Middle = Vector3.new(-0.00057983, 0.23325, 0), Size = Vector3.new(0.45074, 0.46649, 0.53601), Triangles = 56 },
	},
	["yard/cart"] = {
		{ Mesh = "yard/cart__Rust", Material = "Rust", Middle = Vector3.new(0, 0.56, 0), Size = Vector3.new(1.5, 1.124, 1.124), Triangles = 360 },
		{ Mesh = "yard/cart__Wood", Material = "Wood", Middle = Vector3.new(0, 0.69598, 0.57809), Size = Vector3.new(1.6, 1.3719, 3.0284), Triangles = 1704 },
	},
	["yard/haystack"] = {
		{ Mesh = "yard/haystack__Endgrain", Material = "Endgrain", Middle = Vector3.new(0.012817, 2.175, 6.1035e-05), Size = Vector3.new(0.09436, 1.1518, 0.081909), Triangles = 8 },
		{ Mesh = "yard/haystack__Hay", Material = "Hay", Middle = Vector3.new(0.010071, 1.001, -0.012329), Size = Vector3.new(3.0242, 2.3516, 2.8188), Triangles = 536 },
		{ Mesh = "yard/haystack__Wood", Material = "Wood", Middle = Vector3.new(0.012817, 2.175, 6.1035e-05), Size = Vector3.new(0.09436, 1.1518, 0.081909), Triangles = 12 },
	},
	["yard/hutch"] = {
		{ Mesh = "yard/hutch__Net", Material = "Net", Middle = Vector3.new(0, 0.75, 0.32001), Size = Vector3.new(1, 0.62, 0.001), Triangles = 2 },
		{ Mesh = "yard/hutch__Wood", Material = "Wood", Middle = Vector3.new(0, 0.60806, 0.0013123), Size = Vector3.new(1.24, 1.2161, 0.87909), Triangles = 280 },
	},
	["yard/sign"] = {
		{ Mesh = "yard/sign__Paint", Material = "Paint", Middle = Vector3.new(0.076172, 1.815, 0.087036), Size = Vector3.new(2.0052, 0.46796, 0.077515), Triangles = 44 },
		{ Mesh = "yard/sign__Wood", Material = "Wood", Middle = Vector3.new(0.015778, 0.85001, 0), Size = Vector3.new(0.1485, 2.9012, 0.1189), Triangles = 44 },
	},
	["yard/sign_three"] = {
		{ Mesh = "yard/sign_three__Paint", Material = "Paint", Middle = Vector3.new(-0.075012, 1.8005, -0.029266), Size = Vector3.new(2.0137, 0.76654, 0.29779), Triangles = 66 },
		{ Mesh = "yard/sign_three__Wood", Material = "Wood", Middle = Vector3.new(0.015076, 0.85001, 0), Size = Vector3.new(0.15283, 2.9013, 0.12354), Triangles = 44 },
	},
	["yard/trough"] = {
		{ Mesh = "yard/trough__Wood", Material = "Wood", Middle = Vector3.new(0, 0.22903, 0), Size = Vector3.new(1.6, 0.50189, 0.54089), Triangles = 212 },
	},
	["yard/well"] = {
		{ Mesh = "yard/well__Endgrain", Material = "Endgrain", Middle = Vector3.new(0.050018, 1.4502, -0.0020447), Size = Vector3.new(1.8, 0.14771, 0.14594), Triangles = 14 },
		{ Mesh = "yard/well__Rope", Material = "Rope", Middle = Vector3.new(-0.015167, 1.151, 0), Size = Vector3.new(0.23358, 0.802, 0.20398), Triangles = 582 },
		{ Mesh = "yard/well__Rubble", Material = "Rubble", Middle = Vector3.new(0, 0.215, 0), Size = Vector3.new(1.6, 1.23, 1.6), Triangles = 168 },
		{ Mesh = "yard/well__Rust", Material = "Rust", Middle = Vector3.new(1.075, 1.325, 0), Size = Vector3.new(0.25, 0.27466, 0.025513), Triangles = 44 },
		{ Mesh = "yard/well__Stone", Material = "Stone", Middle = Vector3.new(0.0032349, 0.47754, -0.001709), Size = Vector3.new(1.791, 0.93481, 1.7803), Triangles = 2106 },
		{ Mesh = "yard/well__Wood", Material = "Wood", Middle = Vector3.new(0, 1.2182, 0), Size = Vector3.new(2.1, 2.4363, 1.0444), Triangles = 334 },
	},
	["yard/wheel"] = {
		{ Mesh = "yard/wheel__Rust", Material = "Rust", Middle = Vector3.new(0, 0.54999, 0.16), Size = Vector3.new(1.124, 1.1051, 0.33014), Triangles = 168 },
		{ Mesh = "yard/wheel__Wood", Material = "Wood", Middle = Vector3.new(0, 0.55002, 0.16), Size = Vector3.new(1.1, 1.0809, 0.3205), Triangles = 600 },
	},
}

return Manifest
