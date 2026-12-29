#pragma once

// Packs a prepared tornado for `weather-vortex.glsl`.

#include <engine/scene/environment/WeatherVortex.hpp>

#include <glm/vec4.hpp>

namespace engine::render {
	// One `VortexField` as the shaders declare it. All zero is no vortex.
	struct VortexUniform {
		glm::vec4 CentreRotation{};
		glm::vec4 Size{};
		glm::vec4 Speeds{};
		glm::vec4 Flow{};
		glm::vec4 Upper{};
		glm::vec4 TravelDebris{};
		glm::vec4 Cloud{};
		glm::vec4 Bend{};
		glm::vec4 Suction{};
		glm::vec4 Phases[3]{};
	};
	static_assert(sizeof(VortexUniform) == 192);

	[[nodiscard]] inline VortexUniform VortexUniformOf(const scene::VortexField &field) {
		const auto &phases = field.Phases;
		return {
			.CentreRotation =
				{field.CentreMetres.X, field.CentreMetres.Y, field.CentreMetres.Z, field.Rotation},
			.Size = {field.CoreRadius, field.InfluenceRadius, field.TopHeight, field.Tightness},
			.Speeds = {field.Tangential, field.Inflow, field.Updraft, field.Downdraft},
			.Flow = {field.Outflow, field.Turbulence, field.PressureDeficit, field.GroundFriction},
			.Upper = {field.UpperWind.X, field.UpperWind.Z, field.UpperDirection.X, field.UpperDirection.Z},
			.TravelDebris =
				{field.Translation.X, field.Translation.Y, field.Translation.Z, field.DebrisDensity},
			.Cloud = {field.Condensation, field.WallMoisture, field.StreamlineScale, field.CloudBase},
			.Bend = {field.Lean.X, field.Lean.Z, field.Sway, field.FunnelMoisture},
			.Suction = {field.SuctionVortices, field.SuctionStrength, field.FunnelPower, field.DebrisHeight},
			.Phases = {
				{phases[0], phases[1], phases[2], phases[3]},
				{phases[4], phases[5], phases[6], phases[7]},
				{phases[8], phases[9], phases[10], phases[11]}
			},
		};
	}
}
