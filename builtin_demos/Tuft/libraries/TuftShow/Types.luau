--!strict
-- What the film, its sets and its actor agree on.
--
-- A set is a folder `TuftSet<Name>` whose `init.luau` returns a `SetModule`. Everything in a shot is in
-- the set's own space: metres, +Y up, measured from the origin the film gives the set. An origin only
-- moves a set, it never turns it, so a direction means the same in the set and in the world.
-- Tuft looks along -Z, as `CFrame.LookVector` does.

-- Where the camera is at one moment. `At` runs from 0 to 1 over the shot, and the camera goes through
-- the keys on one smooth line. `Fov` is in degrees from top to bottom, `Roll` in degrees, clockwise
-- positive. `Focus` is the distance in metres that is sharp; a shot with no `Focus` is sharp all over.
export type CameraKey = { At: number, Eye: Vector3, Aim: Vector3, Fov: number, Roll: number?, Focus: number? }

-- One thing Tuft does. It starts `At` seconds into the shot and takes `Seconds`. The feet go along a
-- smooth line through `Path`, at an even pace; clips in the air keep an even pace over the ground
-- instead, so an arc falls as things do. After the last cue Tuft stays where it ended.
-- Where no frame of a path is turned, Tuft faces the way it goes. Otherwise it turns as the frames do,
-- which is how it banks, or walks backwards. One frame is a place to stand.
-- `Speed` is how fast the clip plays, 1 as it was made. Without it a walking clip keeps step with the
-- ground, whatever the pace.
export type Cue = {
	At: number,
	Clip: string,
	Path: { CFrame },
	Seconds: number,
	Speed: number?,
	-- Seconds taken to get up to pace, and to come to rest.
	EaseIn: number?,
	EaseOut: number?,
	-- What the face does, how much of it, and a place in the set the eyes keep to, or "Camera".
	Face: string?,
	FaceAmount: number?,
	LookAt: (Vector3 | string)?,
}

-- `Follow`, 0 to 1, is how much the eye and the aim ride along with Tuft, on top of the keys, which are
-- given for the place where Tuft starts.
export type Shot = {
	Id: number,
	Seconds: number,
	Keys: { CameraKey },
	Look: string,
	Cues: { Cue },
	Follow: number?,
	-- What Tuft has on, such as { "Backpack" }.
	Wear: { string }?,
	-- How much the hand that holds the camera moves: 1 when left out, 0 for a crane.
	Handheld: number?,
	-- Seconds into the shot at which Tuft blinks. Left out, Tuft blinks now and then, but never within 0.6
	-- seconds of a cut; an empty list keeps the eyes open.
	Blinks: { number }?,
	-- Seconds into the shot at which the film's name begins to show, before the camera.
	Title: number?,
}

export type SetModule = {
	Name: string,
	-- Places everything once, under `parent`. The film carries what is there out of the world while the set
	-- is not needed and back before its next shot, so `parent` is where a thing belongs that costs time,
	-- and nothing in it may be destroyed later. An ocean is everywhere, so it is there on its own shots only.
	-- One mesh of many plants or stones is carried much faster than many parts.
	Build: (parent: Instance, origin: CFrame) -> (),
	Shots: { Shot },
	-- Moves things from the shot's own clock and nothing else, so a shot repeats exactly. Called on every
	-- tick of a shot, first with 0 seconds.
	Step: ((shot: number, seconds: number) -> ())?,
}

-- One picture's light. Colours are as seen on the screen, before the grade.
export type Look = {
	-- The way to the sun. The height of the sun does not dim it: `Power` is what reaches the ground.
	Sun: Vector3,
	Power: number,
	-- How large the disc of the sun is: 0.05 reaches 2.6 degrees to each side of its middle, 1 reaches 11.5.
	SunSize: number?,
	-- What lights the shade: from everywhere, and from the open sky.
	Ambient: Color3,
	Outdoor: Color3,
	Zenith: Color3,
	Horizon: Color3,
	Ground: Color3?,
	-- How thick the air of the sky is.
	Air: number?,
	-- `Height` runs from 0 to 1, low to high over the horizon.
	Clouds: { Cover: number, Density: number, Color: Color3, Height: number?, Wind: Vector2?, Shadow: number? }?,
	-- `Haze` is the distance at which 63 percent is the fog's colour. Without it the fog ends at `End`.
	Fog: { Color: Color3, Start: number?, End: number?, Haze: number? }?,
	Bloom: { Intensity: number, Threshold: number, Radius: number }?,
	-- Shafts of light from the sky round the sun, when it is ahead: how strong, how far they reach as a part
	-- of the picture's height, and their colour, the horizon's when left out.
	Rays: { Strength: number, Reach: number, Color: Color3? }?,
	-- How far on either side of `Focus` stays sharp, as a part of that distance, and how soft the rest gets.
	Lens: { Range: number, Radius: number }?,
	-- The last step: brightness, how strong the colours are, the tint of the bright and of the dark parts,
	-- and how much darker the corners get.
	Exposure: number?,
	Saturation: number?,
	Contrast: number?,
	Warm: Vector3?,
	Cool: Vector3?,
	Vignette: number?,
	-- Metres to the far end of the picture. Sets stand 7680 apart: keep it below 6000.
	Far: number?,
	Near: number?,
}

export type Looks = { [string]: Look }

-- What `TuftCritter` gives the film.
export type Critter = {
	Model: Instance,
	Pose: (clip: string, seconds: number, feet: CFrame) -> (),
	Face: (expression: string, amount: number) -> (),
	Look: (at: Vector3?) -> (),
	-- How many seconds the next poses are from the middle of the nearest blink.
	Blink: ((from: number?) -> ())?,
	Wear: (item: string, on: boolean) -> (),
	-- The field of view Tuft is seen with, for how fine the coat has to be.
	Lens: ((degrees: number) -> ())?,
}

return {}
