--!strict
-- What the parts of the Rally demo tell each other. One unit is one metre, and a car's frame has its origin on the
-- ground midway between the axles at rest, -Z forwards, +X to the right.

export type Wheel = {
	Frame: CFrame, -- world frame of the hub, steered but not spun: -Z forwards, +X out to the car's right
	Spin: number, -- radians turned about the axle so far, for drawing
	SpinSpeed: number, -- radians a second, forwards is positive
	Compression: number, -- metres the spring is pressed in from its rest at full droop
	Slip: number, -- 0 grips, 1 slides fully
	Grounded: boolean,
	Contact: Vector3, -- where the tyre meets the ground
	Surface: string, -- "Asphalt", "Gravel" or "Grass"
}

export type CarState = {
	Frame: CFrame, -- world frame of the car as drawn this frame
	Velocity: Vector3,
	Speed: number, -- metres a second along the car, negative backwards
	Rpm: number,
	MaxRpm: number,
	Gear: number, -- -1 reverse, 0 neutral, 1 to 6
	SinceShift: number, -- seconds since the last change of gear
	Throttle: number, -- 0 to 1
	Brake: number, -- 0 to 1
	Handbrake: boolean,
	Pad: boolean, -- a gamepad was used last, and not the keys
	Steer: number, -- -1 left to 1 right, smoothed as the front wheels are
	Drift: number, -- radians between where the car points and where it goes, 0 when it stands
	Along: number, -- metres along the road from the start, 0 to Path.Length
	Aside: number, -- metres right of the middle of the road
	Wheels: { Wheel }, -- front left, front right, rear left, rear right
	View: string, -- "Cockpit", "Chase" or "Bonnet"
	Seconds: number, -- the drive's clock
	Struck: number, -- metres a second lost in this tick to signs and posts that it ran down, 0 in every other tick
	Broke: { { Sound: string, Size: number, At: Vector3 } }, -- what broke against the car in this tick: `Vehicle.Thing`
	Resets: number, -- goes up when the car is put back at the start, so trails and smoothing start afresh
}

return nil
