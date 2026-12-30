--!strict
-- Made by builtin_demos/Orrery/source/manifest.py from the glb files. Do not edit.

export type Piece = { Mesh: string, Look: string, Middle: Vector3, Size: Vector3 }

local Manifest: { [string]: { Piece } } = {
	["staff"] = {
		{ Mesh = "demoassets/Orrery/mesh/mage/staff__Silver.amesh", Look = "Silver", Middle = Vector3.new(0.0040894, -0.26672, 0.0030212), Size = Vector3.new(0.082886, 1.5465, 0.069397) },
		{ Mesh = "demoassets/Orrery/mesh/mage/staff__Stone.amesh", Look = "Stone", Middle = Vector3.new(0.010864, 0.68954, 0.0007019), Size = Vector3.new(0.082153, 0.15887, 0.079773) },
		{ Mesh = "demoassets/Orrery/mesh/mage/staff__Wood.amesh", Look = "Wood", Middle = Vector3.new(0.00012207, -0.077057, -0.00091553), Size = Vector3.new(0.229, 1.8867, 0.2262) },
	},
}

return Manifest
