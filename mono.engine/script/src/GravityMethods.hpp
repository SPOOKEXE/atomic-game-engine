#pragma once

// Which way is up and how hard a place pulls, for scripts, and where things are on a round body.
//
// Every position is one a script reads or writes, relative to the world's origin.

#include <span>

namespace engine::script {
	struct InstanceMethod;

	// Of `Workspace`:
	//
	// - `GetUpAt(position)` -> Vector3: the way up there, of length one. +Y in a flat world.
	// - `GetGravityAt(position)` -> Vector3: the pull there, in metres per second squared.
	// - `GetTimeRate(position)` -> number: own seconds in one of the world there, 0 to 4.
	//
	// Of `BasePart`, whose `GravityController` counts:
	//
	// - `GetGravity()` -> Vector3: what pulls it now, in metres per second squared.
	// - `GetGravityUp()` -> Vector3: the way its feet should point away from, of length one.
	//
	// Of `TerrainPlanet`:
	//
	// - `GetAltitudeAt(position)` -> number: metres over its zero height.
	// - `PointAt(latitude, longitude, altitude?)` -> Vector3, the angles in degrees.
	// - `GetClimateAt(position)` -> { Temperature, Moisture, Rock }, or nil while its `Map` is
	//   not there.
	// - `GetBiomeAt(position)` -> { [name]: share } of the ground under or over the position, or nil
	//   likewise. The shares add up to one.
	// - `GetWeatherAt(position)` -> { Cloud, LiquidMillimetresPerHour, SnowMillimetresPerHour }: what
	//   the clouds round it drop there, or nil likewise. All are zero without such clouds.
	std::span<const InstanceMethod> GravityInstanceMethods();
}
