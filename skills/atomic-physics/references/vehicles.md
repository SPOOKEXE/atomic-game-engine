# Vehicles

A vehicle is ordinary parts and joints plus one `VehicleController`. Every `WheelConstraint`
whose `Attachment0` is on the chassis, or on a part welded to it, is a wheel. The wheel
joint's X axis is the axle and its Y axis the suspension travel. The chassis looks along -Z.

| Class | Members | Facts |
|---|---|---|
| `VehicleController` | `Chassis`, `MaxSpeed` (30), `ReverseSpeed` (8) | Metres per second. |
| | `DriveTorque`, `BrakeTorque`, `HandbrakeTorque`, `CoastTorque` | Newton metres on a wheel whose share is 1. |
| | `Drive(steering, throttle, brake?, handbrake?)`, `StopDriving()` | Server only. Steering right is positive, -1 to 1. False while somebody else drives. Controls stand until the next call. |
| | `Speed`, `Steering`, `Throttle`, `Brake`, `Handbrake`, `Driver`, `SteerSpeed`, `Enabled` | |
| `WheelConstraint` | `MaxSteerAngle` (degrees), `DriveShare`, `BrakeShare`, `HandbrakeShare` | 0 steer angle is a fixed wheel. |
| | `Grounded`, `Ground`, `Load` (N), `Compression` (m), `SpinSpeed`, `SlipRatio`, `SlipAngle`, `SteerAngle` | Read-only telemetry, not sent to clients. |
| `Seat` | `Vehicle`, `Occupant`, `Enabled` | An `Attachment`. With a `Vehicle`, the sitter's walk direction drives. Jumping gets up. |

`SlipRatio`: 0 rolls, 1 spins in place, -1 is locked.

See [Car.luau](../examples/Car.luau) and the `DrivingRange` demo.
