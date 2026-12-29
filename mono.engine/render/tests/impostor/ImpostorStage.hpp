#pragma once

// A stage whose parts end in impostors, on a real device.

#include "../StageFixture.hpp"
#include "../foliage/FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "impostor/PartImpostors.hpp"

#include <engine/core/Log.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <vector>

namespace engine::render::test {
	// The same mesh with its leaves and its wood as two materials, because a part
	// does not read the channels of a plant.
	//
	// @param vertices Whether the vertices have the colours too, as an editable mesh's do.
	inline FoliageShape Painted(FoliageShape shape, bool vertices = false) {
		std::array<std::vector<uint32_t>, 2> runs;
		for (size_t at = 0; at + 2 < shape.Mesh.Indices.size(); at += 3) {
			const bool leaf = shape.Mesh.Attributes[1][shape.Mesh.Indices[at]][3] > 0.95f;
			for (size_t corner = 0; corner < 3; ++corner)
				runs[leaf].push_back(shape.Mesh.Indices[at + corner]);
		}
		constexpr std::array<std::array<float, 4>, 2> COLOURS{
			{{0.42f, 0.24f, 0.12f, 1.0f}, {0.16f, 0.42f, 0.07f, 1.0f}}
		};
		shape.Mesh.Indices.clear();
		for (size_t run = 0; run < runs.size(); ++run) {
			if (runs[run].empty()) continue;
			assets::Submesh &part = shape.Mesh.Submeshes.emplace_back();
			part.FirstIndex = uint32_t(shape.Mesh.Indices.size());
			part.IndexCount = uint32_t(runs[run].size());
			std::ranges::copy(COLOURS[run], std::begin(part.BaseColour));
			if (vertices) {
				auto &paint = shape.Mesh.Attributes[assets::MeshData::PAINT];
				paint.resize(shape.Mesh.Vertices.size(), COLOURS[0]);
				for (const uint32_t vertex : runs[run])
					paint[vertex] = COLOURS[run];
			}
			shape.Mesh.Indices.insert(shape.Mesh.Indices.end(), runs[run].begin(), runs[run].end());
		}
		return shape;
	}

	struct PartImpostorStage : Stage {
		PartImpostorStage(uint32_t width, uint32_t height) : Stage(width, height) {
			if (std::getenv("ATOMIC_STAGE_SHOTS") != nullptr) core::Log::SetLevel(core::LogLevel::Debug);
			View.Lighting.Ambient = View.Lighting.OutdoorAmbient = {0.35f, 0.4f, 0.5f};
			View.Lighting.Direct = {1.3f, 1.2f, 1.0f};
			View.Lighting.Direction = {0.4f, -0.7f, -0.6f};
			View.Camera.FarPlane = 4000.0f;
			Use(graph::Write(graph::DefaultPbrDocument()) + ExportNode("image-export", "wormholed"));
		}

		void Know(const char *name, const FoliageShape &shape) {
			REQUIRE(Fixture.Render.AddMesh(core::Name(name), shape.Mesh));
		}

		scene::DrawInstance &Stand(const char *mesh, glm::vec3 at, glm::quat turn, glm::vec3 half) {
			scene::DrawInstance &row = Add(at, turn, {1.0f, 1.0f}, {1.0f, 1.0f, 1.0f});
			row.Mesh = core::Name(mesh);
			row.HalfExtent = {half.x, half.y, half.z};
			row.CastShadow = false;
			return row;
		}

		const ImpostorLibrary &Library() {
			const auto &library = RendererAccess::State(Fixture.Render)->Impostors;
			REQUIRE(library != nullptr);
			return *library;
		}
		const PartImpostorCounts &Counts() {
			return RendererAccess::State(Fixture.Render)->PartImpostorDraws->Counts();
		}

		// Draws until nothing is asked for that is still to be answered.
		void Settle() {
			Draw();
			for (int frame = 0; frame < 900 && Library().WorkSignature() != 0; ++frame) {
				Draw();
				SDL_Delay(1);
			}
			REQUIRE(Library().WorkSignature() == 0);
			Draw();
		}
	};
}
