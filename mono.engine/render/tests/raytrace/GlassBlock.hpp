#pragma once

// A closed block of glass for the scenes that rays are bent in.

#include "../StageFixture.hpp"

#include <catch2/catch_test_macros.hpp>

#include <numbers>

namespace engine::render::test {
	// A block of clear glass, closed all round so that light bends going in and coming out.
	inline scene::DrawInstance &AddGlass(
		Stage &stage, glm::vec3 at, glm::quat turn, glm::vec3 size, core::Color3 colour, float thickness
	) {
		const core::Name name("stage.block");
		assets::MeshData block;
		const float quarter = std::numbers::pi_v<float> / 2;
		for (int side = 0; side < 6; ++side) {
			const glm::quat turned = side < 4
										 ? glm::angleAxis(quarter * float(side), glm::vec3(0, 1, 0))
										 : glm::angleAxis(side == 4 ? quarter : -quarter, glm::vec3(1, 0, 0));
			const auto first = uint32_t(block.Vertices.size());
			const glm::vec3 out = turned * glm::vec3(0, 0, 1);
			for (const glm::vec2 corner : {glm::vec2(-1, -1), {1, -1}, {1, 1}, {-1, 1}}) {
				const glm::vec3 place = turned * glm::vec3(corner * 0.5f, 0.5f);
				block.Vertices.push_back(
					{{place.x, place.y, place.z}, {out.x, out.y, out.z}, {corner.x, corner.y}}
				);
			}
			for (const uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u})
				block.Indices.push_back(first + index);
		}
		block.ComputeBounds();
		REQUIRE(stage.Fixture.Render.AddMesh(name, block));
		scene::DrawInstance &row = stage.Add(at, turn, {size.x, size.y}, colour);
		row.Mesh = name;
		row.HalfExtent.Z = size.z * 0.5f;
		row.RoughnessMap = core::Name("stage.black");
		row.MetalnessMap = core::Name("stage.black");
		row.SpecularFactor = 1.0f;
		row.TransmissionFactor = 1.0f;
		row.IndexOfRefraction = 1.5f;
		row.Thickness = thickness;
		return row;
	}
}
