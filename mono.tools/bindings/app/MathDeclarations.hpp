#pragma once

// The declarations of the scripts' `math`, in both languages. The functions
// are `script/MathLibrary.hpp`; the Luau text declares Luau's own members too,
// because a declaration replaces the built-in one whole.

inline constexpr const char *LUAU_MATH_DECLARATION =
	R"LUAU(-- Luau's own `math`, and the engine's groups on it. `docs/engine/MATH.md` is
-- the reference, with every buffer layout.
--
-- Rays are an origin and a direction: distances are in multiples of the
-- direction, so a direction that spans a segment with a limit of 1 tests the
-- segment. A miss is nil. A mesh is lists or buffers, and a function that
-- answers with a mesh answers in the kind it was given. A function ending in
-- `Into` writes to buffers the caller owns and returns false, having written
-- nothing, when one is too short or an index is out of range.
export type MathMesh = { Positions: { Vector3 }, Indices: { number } }
export type MathBufferMesh = {
	Positions: buffer,
	Indices: buffer,
	-- Counts default to what the buffers hold.
	VertexCount: number?,
	IndexCount: number?,
	-- Defaults to "f32" and "u32".
	PositionType: ("f32" | "f64")?,
	IndexType: ("u16" | "u32")?,
	-- Bytes. A stride of 0 is tightly packed.
	PositionOffset: number?,
	PositionStride: number?,
	IndexOffset: number?,
}
-- A hit on a mesh. Triangle counts from 0, like the indices; A, B and C are
-- the weights of the hit point on the triangle's corners.
export type TriangleHit = { Triangle: number, Distance: number, Position: Vector3, A: number, B: number, C: number }
-- Where one value per row sits in a buffer, in bytes.
export type MathField = { Offset: number, Stride: number, Type: "u8" | "u16" | "u32" | "f32" }
-- MaxBend is radians per joint; a negative entry is unlimited.
export type ChainOptions = { Iterations: number?, Tolerance: number?, Pole: Vector3?, MaxBend: { number }? }

declare math: {
	pi: number,
	huge: number,
	nan: number,
	e: number,
	phi: number,
	sqrt2: number,
	tau: number,
	abs: (n: number) -> number,
	acos: (n: number) -> number,
	asin: (n: number) -> number,
	atan: (n: number) -> number,
	atan2: (y: number, x: number) -> number,
	ceil: (n: number) -> number,
	clamp: (n: number, min: number, max: number) -> number,
	cos: (n: number) -> number,
	cosh: (n: number) -> number,
	deg: (n: number) -> number,
	exp: (n: number) -> number,
	floor: (n: number) -> number,
	fmod: (a: number, b: number) -> number,
	frexp: (n: number) -> (number, number),
	isfinite: (n: number) -> boolean,
	isinf: (n: number) -> boolean,
	isnan: (n: number) -> boolean,
	ldexp: (s: number, e: number) -> number,
	lerp: (a: number, b: number, t: number) -> number,
	log: (n: number, base: number?) -> number,
	log10: (n: number) -> number,
	map: (n: number, inmin: number, inmax: number, outmin: number, outmax: number) -> number,
	max: (number, ...number) -> number,
	min: (number, ...number) -> number,
	modf: (n: number) -> (number, number),
	noise: (x: number, y: number?, z: number?) -> number,
	pow: (n: number, exponent: number) -> number,
	rad: (n: number) -> number,
	random: (number?, number?) -> number,
	randomseed: (seed: number) -> (),
	round: (n: number) -> number,
	sign: (n: number) -> number,
	sin: (n: number) -> number,
	sinh: (n: number) -> number,
	sqrt: (n: number) -> number,
	tan: (n: number) -> number,
	tanh: (n: number) -> number,

	raycast: {
		-- Distance and corner weights. twoSided defaults to true; false skips a
		-- triangle seen from behind.
		triangle: (origin: Vector3, direction: Vector3, a: Vector3, b: Vector3, c: Vector3, limit: number?, twoSided: boolean?) -> (number?, number?, number?, number?),
		-- Distance, and u, v with a at (0, 0), b at (1, 0), c at (1, 1), d at (0, 1).
		quad: (origin: Vector3, direction: Vector3, a: Vector3, b: Vector3, c: Vector3, d: Vector3, limit: number?, twoSided: boolean?) -> (number?, number?, number?),
		-- Distance, position and normal against a turned box of a full size.
		box: (origin: Vector3, direction: Vector3, frame: CFrame, size: Vector3, limit: number?) -> (number?, Vector3?, Vector3?),
		-- The same against an axis-aligned box.
		bounds: (origin: Vector3, direction: Vector3, minimum: Vector3, maximum: Vector3, limit: number?) -> (number?, Vector3?, Vector3?),
		sphere: (origin: Vector3, direction: Vector3, centre: Vector3, radius: number, limit: number?) -> (number?, Vector3?, Vector3?),
		-- Distance and position, from either side.
		plane: (origin: Vector3, direction: Vector3, point: Vector3, normal: Vector3, limit: number?) -> (number?, Vector3?),
		-- The nearest triangle of a tree from `math.mesh.buildTree`, or of a mesh.
		nearest: (triangles: buffer | MathMesh | MathBufferMesh, origin: Vector3, direction: Vector3, limit: number?, twoSided: boolean?) -> TriangleHit?,
		-- Every triangle met, nearest first.
		all: (triangles: buffer | MathMesh | MathBufferMesh, origin: Vector3, direction: Vector3, limit: number?, twoSided: boolean?) -> { TriangleHit },
	},

	triangles: {
		-- The closest point, its weights, and its squared distance from p.
		closestTo: (p: Vector3, a: Vector3, b: Vector3, c: Vector3) -> (Vector3, number, number, number, number),
		-- The weights of p moved straight onto the plane; negative outside.
		barycentric: (p: Vector3, a: Vector3, b: Vector3, c: Vector3) -> (number, number, number),
		evaluate: (a: Vector3, b: Vector3, c: Vector3, wa: number, wb: number, wc: number) -> Vector3,
		-- Unit, by the right-hand rule; zero when there is no area.
		normal: (a: Vector3, b: Vector3, c: Vector3) -> Vector3,
		area: (a: Vector3, b: Vector3, c: Vector3) -> number,
		-- The nearest point on rows of stride f64 (a, b, c, value) and its value.
		-- A row whose first corner is reach farther than the best is skipped.
		nearest: (rows: buffer, count: number, stride: number, x: number, y: number, z: number, reach: number) -> (number?, number?, number?, number?),
		-- The triangles of selected groups that lean toward (ox, oy, oz) past the
		-- threshold cosine, as a new buffer of rows of 11 f64 for `nearest`.
		facing: (mesh: buffer, streams: { Positions: number, Triangles: number, TriangleCount: number, Groups: number }, selected: buffer, values: buffer, ox: number, oy: number, oz: number, threshold: number) -> buffer?,
	},

	quads: {
		-- The closest point, its u and v, and its squared distance from p.
		closestTo: (p: Vector3, a: Vector3, b: Vector3, c: Vector3, d: Vector3) -> (Vector3, number, number, number),
		evaluate: (a: Vector3, b: Vector3, c: Vector3, d: Vector3, u: number, v: number) -> Vector3,
		normal: (a: Vector3, b: Vector3, c: Vector3, d: Vector3) -> Vector3,
		area: (a: Vector3, b: Vector3, c: Vector3, d: Vector3) -> number,
	},

	segments: {
		-- The closest point and how far along it is, 0 to 1.
		closestTo: (p: Vector3, a: Vector3, b: Vector3) -> (Vector3, number),
		-- The closest point on each segment, and how far along each.
		closestBetween: (a1: Vector3, b1: Vector3, a2: Vector3, b2: Vector3) -> (Vector3, Vector3, number, number),
	},

	boxes: {
		-- p itself when it is inside.
		closestTo: (p: Vector3, frame: CFrame, size: Vector3) -> Vector3,
		contains: (p: Vector3, frame: CFrame, size: Vector3) -> boolean,
		-- Zero inside.
		distance: (p: Vector3, frame: CFrame, size: Vector3) -> number,
		-- The smallest world-aligned box around a turned one: its two corners.
		bounds: (frame: CFrame, size: Vector3) -> (Vector3, Vector3),
	},

	planes: {
		closestTo: (p: Vector3, point: Vector3, normal: Vector3) -> Vector3,
		-- Positive on the side the normal points to.
		distance: (p: Vector3, point: Vector3, normal: Vector3) -> number,
	},

	mesh: {
		-- A circle of radius swept along path. Sides default to 16, 3 to 256.
		tube: ((path: { Vector3 }, radius: number, sides: number?, closed: boolean?) -> MathMesh) & ((path: buffer, radius: number, sides: number?, closed: boolean?) -> MathBufferMesh),
		-- A profile (X radius, Y height) turned about +Y.
		lathe: ((profile: { Vector3 }, sides: number?) -> MathMesh) & ((profile: buffer, sides: number?) -> MathBufferMesh),
		-- A loop closed by a fan, its centre raised dome along the loop's normal.
		cap: ((loop: { Vector3 }, dome: number?) -> MathMesh) & ((loop: buffer, dome: number?) -> MathBufferMesh),
		-- A band between two loops, resampled to one count.
		stitch: ((a: { Vector3 }, b: { Vector3 }) -> MathMesh) & ((a: buffer, b: buffer) -> MathBufferMesh),
		merge: ((a: MathMesh, b: MathMesh) -> MathMesh) & ((a: MathBufferMesh, b: MathBufferMesh) -> MathBufferMesh),
		-- Every triangle split into four, flat.
		subdivide: ((mesh: MathMesh) -> MathMesh) & ((mesh: MathBufferMesh) -> MathBufferMesh),
		-- Reflected across the plane through the origin normal to axis, and joined.
		mirror: ((mesh: MathMesh, axis: ("X" | "Y" | "Z")?) -> MathMesh) & ((mesh: MathBufferMesh, axis: ("X" | "Y" | "Z")?) -> MathBufferMesh),
		-- Vertices within tolerance (default 1e-4) become one.
		weld: ((mesh: MathMesh, tolerance: number?) -> MathMesh) & ((mesh: MathBufferMesh, tolerance: number?) -> MathBufferMesh),
		-- Points spread over the surface by area, the same for the same seed.
		scatter: (mesh: MathMesh | MathBufferMesh, count: number, seed: number?) -> { { Triangle: number, A: number, B: number, C: number, Position: Vector3 } },
		-- One unit normal per vertex, each face weighted by its area.
		normals: ((mesh: MathMesh) -> { Vector3 }) & ((mesh: MathBufferMesh) -> buffer),
		-- A tree for `math.raycast` and `closestTo`. It copies the corners, so
		-- build it again after they move.
		buildTree: (mesh: MathMesh | MathBufferMesh) -> buffer?,
		treeTriangleCount: (tree: buffer) -> number,
		-- The closest surface point within limit of p.
		closestTo: (triangles: buffer | MathMesh | MathBufferMesh, p: Vector3, limit: number?) -> TriangleHit?,
		-- Whether the mesh is buffers these functions read in place: the layout
		-- fits the buffers. Never raises.
		isBufferCompatible: (mesh: any) -> boolean,
		-- What is wrong with a mesh, its indices included; nil when it is whole.
		validate: (mesh: any) -> string?,

		bandsInto: (indices: buffer, rings: number, sides: number, closed: boolean) -> boolean,
		tubeInto: (positions: buffer, points: buffer, count: number, radius: number, taper: number, sides: number, closed: boolean) -> boolean,
		latheInto: (positions: buffer, profile: buffer, rows: number, sides: number, ox: number, oy: number, oz: number) -> boolean,
		capInto: (positions: buffer, indices: buffer, points: buffer, count: number, height: number, rings: number, flip: boolean) -> boolean,
		stitchInto: (positions: buffer, a: buffer, aCount: number, b: buffer, bCount: number, count: number) -> boolean,
		mirrorInto: (positions: buffer, indices: buffer, source: buffer, vertices: number, sourceIndices: buffer, indexCount: number) -> boolean,
		-- The vertex count written, or false.
		subdivideInto: (positions: buffer, indices: buffer, source: buffer, vertices: number, sourceIndices: buffer, indexCount: number) -> number | false,
		mergeInto: (positions: buffer, indices: buffer, a: buffer, aVertices: number, aIndices: buffer, aIndexCount: number, b: buffer, bVertices: number, bIndices: buffer, bIndexCount: number) -> boolean,
		-- Linear blend skinning: 3x4 row-major matrices, 4 u16 indices and 4 f32
		-- weights per vertex.
		skinInto: (out: buffer, input: buffer, matrices: buffer, indices: buffer, weights: buffer, count: number) -> boolean,
		-- weld names each vertex's canonical vertex, so a seam shares a normal.
		normalsInto: (out: buffer, positions: buffer, triangles: buffer, weld: buffer?, count: number) -> boolean,
		-- Masked Laplacian smoothing; vertex v's neighbours are
		-- neighbours[offsets[v]] up to neighbours[offsets[v + 1]].
		smoothInto: (out: buffer, positions: buffer, offsets: buffer, neighbours: buffer, mask: buffer?, iterations: number, amount: number) -> boolean,
		-- f32 depth under each vertex along its inward normal, marched through a
		-- cell hash from starts[v] (limit skips it), plus inset.
		depthInto: (out: buffer, positions: buffer, normals: buffer, triangles: buffer, triangleCount: number, vertexCount: number, starts: buffer, limit: number, cell: number, inset: number) -> boolean,
	},

	-- Arithmetic over f32 values and u32 indices.
	streams: {
		-- out[i] += a * x[i].
		axpy: (out: buffer, a: number, x: buffer, count: number) -> boolean,
		-- out[v * stride + k] += weights[v] * x[v * stride + k].
		weightedAxpy: (out: buffer, weights: buffer, x: buffer, count: number, stride: number) -> boolean,
		-- out[i] = input[indices[i]], each element width 4-byte words.
		gather: (out: buffer, input: buffer, indices: buffer, width: number) -> boolean,
		-- out[indices[i]] = input[i]; a later entry wins a shared slot.
		scatter: (out: buffer, input: buffer, indices: buffer, width: number) -> boolean,
		-- components values per row from input (row indices[indexOffset / 4 + r]
		-- when given) to out row r, converted as value * multiply / divide.
		interleave: (out: buffer, to: MathField, input: buffer, from: MathField, components: number, count: number, indices: buffer?, indexOffset: number?, multiply: number?, divide: number?) -> boolean,
	},

	-- The inner loops of a script's own cloth, soft tissue and soft bones, over
	-- f64 values.
	deform: {
		-- XPBD links: per link u32 a, u32 b, f64 rest, compliance, squashCompliance.
		solveLinks: (positions: buffer, weights: buffer, links: buffer, count: number, iterations: number) -> boolean,
		shapeMatch: (positions: buffer, pinned: buffer, offsets: buffer, members: buffer, rest: buffer, clusters: number, share: number) -> boolean,
		dualQuaternionSkin: (out: buffer, rest: buffer, bones: buffer, boneCount: number, offsets: buffer, influences: buffer, vertices: number, girth: number) -> boolean,
	},

)LUAU"
	R"LUAU(	raster: {
		-- Capsules (9 f32: a, b, radius, strength, kind) painted into one UDIM
		-- tile of RGBA8 pixels; mesh streams are byte offsets into `mesh`. Whether
		-- any texel was written (or raised, with channels); nil when refused.
		capsules: (pixels: buffer, width: number, height: number, tile: number, mesh: buffer, streams: { Triangles: number, TriangleCount: number, CornerVertex: number, CornerUV: number, Positions: number }, values: buffer, capsules: buffer, count: number, kinds: buffer, cell: number, channels: boolean?) -> boolean?,
	},

	-- Bone chains: joint positions root first, or local frames where locals[i] is
	-- bone i in bone i - 1 and locals[1] the root bone in base.
	kinematics: {
		forward: (base: CFrame, locals: { CFrame }) -> { CFrame },
		toLocal: (base: CFrame, worlds: { CFrame }) -> { CFrame },
		-- Analytic three-joint solve; the knee bends toward pole.
		twoBone: (root: Vector3, mid: Vector3, tip: Vector3, target: Vector3, pole: Vector3?) -> { Mid: Vector3, Tip: Vector3, Reached: boolean },
		fabrik: (joints: { Vector3 }, target: Vector3, options: ChainOptions?) -> { Joints: { Vector3 }, Error: number, Iterations: number },
		-- Turns local rotations only, so bone twist is kept.
		ccd: (base: CFrame, locals: { CFrame }, target: Vector3, options: ChainOptions?) -> { Locals: { CFrame }, Error: number, Iterations: number },
		-- World frames moved onto solved joints, each turned the least way.
		aim: (worlds: { CFrame }, joints: { Vector3 }) -> { CFrame },
	},
}
)LUAU";

inline constexpr const char *TS_MATH_DECLARATION =
	R"TS(// The engine's `math`, beside the language's own `Math`.
// `docs/engine/MATH.md` is the reference, with every buffer layout.
//
// As the Luau declaration describes, with three differences: a miss is `null`,
// several results are one array, and a buffer is an ArrayBuffer or a
// typed-array view over the bytes it covers. A buffer answered is an
// ArrayBuffer.
type MeshStream = ArrayBuffer | ArrayBufferView;

interface MathMesh {
	Positions: Vector3[];
	Indices: number[];
}

interface MathBufferMesh {
	Positions: MeshStream;
	Indices: MeshStream;
	// Counts default to what the buffers hold.
	VertexCount?: number;
	IndexCount?: number;
	// Defaults to "f32" and "u32".
	PositionType?: "f32" | "f64";
	IndexType?: "u16" | "u32";
	// Bytes. A stride of 0 is tightly packed.
	PositionOffset?: number;
	PositionStride?: number;
	IndexOffset?: number;
}

// A hit on a mesh. Triangle counts from 0, like the indices; A, B and C are
// the weights of the hit point on the triangle's corners.
interface TriangleHit {
	Triangle: number;
	Distance: number;
	Position: Vector3;
	A: number;
	B: number;
	C: number;
}

// Where one value per row sits in a buffer, in bytes.
interface MathField {
	Offset: number;
	Stride: number;
	Type: "u8" | "u16" | "u32" | "f32";
}

// MaxBend is radians per joint; a negative entry is unlimited.
interface ChainOptions {
	Iterations?: number;
	Tolerance?: number;
	Pole?: Vector3;
	MaxBend?: number[];
}

declare const math: {
	readonly raycast: {
		// Distance and corner weights. twoSided defaults to true; false skips a
		// triangle seen from behind.
		triangle(origin: Vector3, direction: Vector3, a: Vector3, b: Vector3, c: Vector3, limit?: number, twoSided?: boolean): [number, number, number, number] | null;
		// Distance, and u, v with a at (0, 0), b at (1, 0), c at (1, 1), d at (0, 1).
		quad(origin: Vector3, direction: Vector3, a: Vector3, b: Vector3, c: Vector3, d: Vector3, limit?: number, twoSided?: boolean): [number, number, number] | null;
		// Distance, position and normal against a turned box of a full size.
		box(origin: Vector3, direction: Vector3, frame: CFrame, size: Vector3, limit?: number): [number, Vector3, Vector3] | null;
		// The same against an axis-aligned box.
		bounds(origin: Vector3, direction: Vector3, minimum: Vector3, maximum: Vector3, limit?: number): [number, Vector3, Vector3] | null;
		sphere(origin: Vector3, direction: Vector3, centre: Vector3, radius: number, limit?: number): [number, Vector3, Vector3] | null;
		// Distance and position, from either side.
		plane(origin: Vector3, direction: Vector3, point: Vector3, normal: Vector3, limit?: number): [number, Vector3] | null;
		// The nearest triangle of a tree from `math.mesh.buildTree`, or of a mesh.
		nearest(triangles: MeshStream | MathMesh | MathBufferMesh, origin: Vector3, direction: Vector3, limit?: number, twoSided?: boolean): TriangleHit | null;
		// Every triangle met, nearest first.
		all(triangles: MeshStream | MathMesh | MathBufferMesh, origin: Vector3, direction: Vector3, limit?: number, twoSided?: boolean): TriangleHit[];
	};

	readonly triangles: {
		// The closest point, its weights, and its squared distance from p.
		closestTo(p: Vector3, a: Vector3, b: Vector3, c: Vector3): [Vector3, number, number, number, number];
		// The weights of p moved straight onto the plane; negative outside.
		barycentric(p: Vector3, a: Vector3, b: Vector3, c: Vector3): [number, number, number];
		evaluate(a: Vector3, b: Vector3, c: Vector3, wa: number, wb: number, wc: number): Vector3;
		// Unit, by the right-hand rule; zero when there is no area.
		normal(a: Vector3, b: Vector3, c: Vector3): Vector3;
		area(a: Vector3, b: Vector3, c: Vector3): number;
		// The nearest point on rows of stride f64 (a, b, c, value) and its value.
		// A row whose first corner is reach farther than the best is skipped.
		nearest(rows: MeshStream, count: number, stride: number, x: number, y: number, z: number, reach: number): [number, number, number, number] | null;
		// The triangles of selected groups that lean toward (ox, oy, oz) past the
		// threshold cosine, as a new buffer of rows of 11 f64 for `nearest`.
		facing(mesh: MeshStream, streams: { Positions: number; Triangles: number; TriangleCount: number; Groups: number }, selected: MeshStream, values: MeshStream, ox: number, oy: number, oz: number, threshold: number): ArrayBuffer | null;
	};

	readonly quads: {
		// The closest point, its u and v, and its squared distance from p.
		closestTo(p: Vector3, a: Vector3, b: Vector3, c: Vector3, d: Vector3): [Vector3, number, number, number];
		evaluate(a: Vector3, b: Vector3, c: Vector3, d: Vector3, u: number, v: number): Vector3;
		normal(a: Vector3, b: Vector3, c: Vector3, d: Vector3): Vector3;
		area(a: Vector3, b: Vector3, c: Vector3, d: Vector3): number;
	};

	readonly segments: {
		// The closest point and how far along it is, 0 to 1.
		closestTo(p: Vector3, a: Vector3, b: Vector3): [Vector3, number];
		// The closest point on each segment, and how far along each.
		closestBetween(a1: Vector3, b1: Vector3, a2: Vector3, b2: Vector3): [Vector3, Vector3, number, number];
	};

	readonly boxes: {
		// p itself when it is inside.
		closestTo(p: Vector3, frame: CFrame, size: Vector3): Vector3;
		contains(p: Vector3, frame: CFrame, size: Vector3): boolean;
		// Zero inside.
		distance(p: Vector3, frame: CFrame, size: Vector3): number;
		// The smallest world-aligned box around a turned one: its two corners.
		bounds(frame: CFrame, size: Vector3): [Vector3, Vector3];
	};

	readonly planes: {
		closestTo(p: Vector3, point: Vector3, normal: Vector3): Vector3;
		// Positive on the side the normal points to.
		distance(p: Vector3, point: Vector3, normal: Vector3): number;
	};

	readonly mesh: {
		// A circle of radius swept along path. Sides default to 16, 3 to 256.
		tube(path: Vector3[], radius: number, sides?: number, closed?: boolean): MathMesh;
		tube(path: MeshStream, radius: number, sides?: number, closed?: boolean): MathBufferMesh;
		// A profile (X radius, Y height) turned about +Y.
		lathe(profile: Vector3[], sides?: number): MathMesh;
		lathe(profile: MeshStream, sides?: number): MathBufferMesh;
		// A loop closed by a fan, its centre raised dome along the loop's normal.
		cap(loop: Vector3[], dome?: number): MathMesh;
		cap(loop: MeshStream, dome?: number): MathBufferMesh;
		// A band between two loops, resampled to one count.
		stitch(a: Vector3[], b: Vector3[]): MathMesh;
		stitch(a: MeshStream, b: MeshStream): MathBufferMesh;
		merge(a: MathMesh, b: MathMesh): MathMesh;
		merge(a: MathBufferMesh, b: MathBufferMesh): MathBufferMesh;
		// Every triangle split into four, flat.
		subdivide(mesh: MathMesh): MathMesh;
		subdivide(mesh: MathBufferMesh): MathBufferMesh;
		// Reflected across the plane through the origin normal to axis, and joined.
		mirror(mesh: MathMesh, axis?: "X" | "Y" | "Z"): MathMesh;
		mirror(mesh: MathBufferMesh, axis?: "X" | "Y" | "Z"): MathBufferMesh;
		// Vertices within tolerance (default 1e-4) become one.
		weld(mesh: MathMesh, tolerance?: number): MathMesh;
		weld(mesh: MathBufferMesh, tolerance?: number): MathBufferMesh;
		// Points spread over the surface by area, the same for the same seed.
		scatter(mesh: MathMesh | MathBufferMesh, count: number, seed?: number): { Triangle: number; A: number; B: number; C: number; Position: Vector3 }[];
		// One unit normal per vertex, each face weighted by its area.
		normals(mesh: MathMesh): Vector3[];
		normals(mesh: MathBufferMesh): ArrayBuffer;
		// A tree for `math.raycast` and `closestTo`. It copies the corners, so
		// build it again after they move.
		buildTree(mesh: MathMesh | MathBufferMesh): ArrayBuffer | null;
		treeTriangleCount(tree: MeshStream): number;
		// The closest surface point within limit of p.
		closestTo(triangles: MeshStream | MathMesh | MathBufferMesh, p: Vector3, limit?: number): TriangleHit | null;
		// Whether the mesh is buffers these functions read in place: the layout
		// fits the buffers. Never raises.
		isBufferCompatible(mesh: unknown): boolean;
		// What is wrong with a mesh, its indices included; null when it is whole.
		validate(mesh: unknown): string | null;

		bandsInto(indices: MeshStream, rings: number, sides: number, closed: boolean): boolean;
		tubeInto(positions: MeshStream, points: MeshStream, count: number, radius: number, taper: number, sides: number, closed: boolean): boolean;
		latheInto(positions: MeshStream, profile: MeshStream, rows: number, sides: number, ox: number, oy: number, oz: number): boolean;
		capInto(positions: MeshStream, indices: MeshStream, points: MeshStream, count: number, height: number, rings: number, flip: boolean): boolean;
		stitchInto(positions: MeshStream, a: MeshStream, aCount: number, b: MeshStream, bCount: number, count: number): boolean;
		mirrorInto(positions: MeshStream, indices: MeshStream, source: MeshStream, vertices: number, sourceIndices: MeshStream, indexCount: number): boolean;
		// The vertex count written, or false.
		subdivideInto(positions: MeshStream, indices: MeshStream, source: MeshStream, vertices: number, sourceIndices: MeshStream, indexCount: number): number | false;
		mergeInto(positions: MeshStream, indices: MeshStream, a: MeshStream, aVertices: number, aIndices: MeshStream, aIndexCount: number, b: MeshStream, bVertices: number, bIndices: MeshStream, bIndexCount: number): boolean;
		// Linear blend skinning: 3x4 row-major matrices, 4 u16 indices and 4 f32
		// weights per vertex.
		skinInto(out: MeshStream, input: MeshStream, matrices: MeshStream, indices: MeshStream, weights: MeshStream, count: number): boolean;
		// weld names each vertex's canonical vertex, so a seam shares a normal.
		normalsInto(out: MeshStream, positions: MeshStream, triangles: MeshStream, weld: MeshStream | null | undefined, count: number): boolean;
		// Masked Laplacian smoothing; vertex v's neighbours are
		// neighbours[offsets[v]] up to neighbours[offsets[v + 1]].
		smoothInto(out: MeshStream, positions: MeshStream, offsets: MeshStream, neighbours: MeshStream, mask: MeshStream | null | undefined, iterations: number, amount: number): boolean;
		// f32 depth under each vertex along its inward normal, marched through a
		// cell hash from starts[v] (limit skips it), plus inset.
		depthInto(out: MeshStream, positions: MeshStream, normals: MeshStream, triangles: MeshStream, triangleCount: number, vertexCount: number, starts: MeshStream, limit: number, cell: number, inset: number): boolean;
	};

	// Arithmetic over f32 values and u32 indices.
	readonly streams: {
		// out[i] += a * x[i].
		axpy(out: MeshStream, a: number, x: MeshStream, count: number): boolean;
		// out[v * stride + k] += weights[v] * x[v * stride + k].
		weightedAxpy(out: MeshStream, weights: MeshStream, x: MeshStream, count: number, stride: number): boolean;
		// out[i] = input[indices[i]], each element width 4-byte words.
		gather(out: MeshStream, input: MeshStream, indices: MeshStream, width: number): boolean;
		// out[indices[i]] = input[i]; a later entry wins a shared slot.
		scatter(out: MeshStream, input: MeshStream, indices: MeshStream, width: number): boolean;
		// components values per row from input (row indices[indexOffset / 4 + r]
		// when given) to out row r, converted as value * multiply / divide.
		interleave(out: MeshStream, to: MathField, input: MeshStream, from: MathField, components: number, count: number, indices?: MeshStream, indexOffset?: number, multiply?: number, divide?: number): boolean;
	};

	// The inner loops of a script's own cloth, soft tissue and soft bones, over
	// f64 values.
	readonly deform: {
		// XPBD links: per link u32 a, u32 b, f64 rest, compliance, squashCompliance.
		solveLinks(positions: MeshStream, weights: MeshStream, links: MeshStream, count: number, iterations: number): boolean;
		shapeMatch(positions: MeshStream, pinned: MeshStream, offsets: MeshStream, members: MeshStream, rest: MeshStream, clusters: number, share: number): boolean;
		dualQuaternionSkin(out: MeshStream, rest: MeshStream, bones: MeshStream, boneCount: number, offsets: MeshStream, influences: MeshStream, vertices: number, girth: number): boolean;
	};

	readonly raster: {
		// Capsules (9 f32: a, b, radius, strength, kind) painted into one UDIM
		// tile of RGBA8 pixels; mesh streams are byte offsets into `mesh`. Whether
		// any texel was written (or raised, with channels); null when refused.
		capsules(pixels: MeshStream, width: number, height: number, tile: number, mesh: MeshStream, streams: { Triangles: number; TriangleCount: number; CornerVertex: number; CornerUV: number; Positions: number }, values: MeshStream, capsules: MeshStream, count: number, kinds: MeshStream, cell: number, channels?: boolean): boolean | null;
	};

	// Bone chains: joint positions root first, or local frames where locals[i] is
	// bone i in bone i - 1 and locals[1] the root bone in base.
	readonly kinematics: {
		forward(base: CFrame, locals: CFrame[]): CFrame[];
		toLocal(base: CFrame, worlds: CFrame[]): CFrame[];
		// Analytic three-joint solve; the knee bends toward pole.
		twoBone(root: Vector3, mid: Vector3, tip: Vector3, target: Vector3, pole?: Vector3): { Mid: Vector3; Tip: Vector3; Reached: boolean };
		fabrik(joints: Vector3[], target: Vector3, options?: ChainOptions): { Joints: Vector3[]; Error: number; Iterations: number };
		// Turns local rotations only, so bone twist is kept.
		ccd(base: CFrame, locals: CFrame[], target: Vector3, options?: ChainOptions): { Locals: CFrame[]; Error: number; Iterations: number };
		// World frames moved onto solved joints, each turned the least way.
		aim(worlds: CFrame[], joints: Vector3[]): CFrame[];
	};
};
)TS";
