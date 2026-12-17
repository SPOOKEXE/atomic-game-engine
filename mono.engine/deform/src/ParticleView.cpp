// See `ParticleView.hpp`.

#include "ParticleView.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::deform::detail {

	namespace {
		// A unit icosahedron: twelve corners, twenty faces.
		struct Icosahedron {
			std::array<Vector3, 12> Corners;
			std::array<uint32_t, 60> Faces;

			Icosahedron() {
				const float t = (1.0f + std::sqrt(5.0f)) * 0.5f;
				const float corners[12][3] = {
					{-1, t, 0},
					{1, t, 0},
					{-1, -t, 0},
					{1, -t, 0},
					{0, -1, t},
					{0, 1, t},
					{0, -1, -t},
					{0, 1, -t},
					{t, 0, -1},
					{t, 0, 1},
					{-t, 0, -1},
					{-t, 0, 1},
				};
				const float scale = 1.0f / std::sqrt(1.0f + t * t);
				for (size_t i = 0; i < 12; ++i)
					Corners[i] = Vector3(corners[i][0], corners[i][1], corners[i][2]) * scale;
				Faces = {0, 11, 5,	0, 5,  1, 0, 1, 7, 0, 7,  10, 0, 10, 11, 1, 5, 9, 5, 11,
						 4, 11, 10, 2, 10, 7, 6, 7, 1, 8, 3,  9,  4, 3,	 4,	 2, 3, 2, 6, 3,
						 6, 8,	3,	8, 9,  4, 9, 5, 2, 4, 11, 6,  2, 10, 8,	 6, 7, 9, 8, 1};
			}
		};

		const Icosahedron &Shape() {
			static const Icosahedron shape;
			return shape;
		}

		core::Color3 Colour(ParticleLook look) {
			switch (look) {
			case ParticleLook::Pinned:
				return core::Color3(1.0f, 0.15f, 0.15f);
			case ParticleLook::Touching:
				return core::Color3(1.0f, 0.85f, 0.1f);
			case ParticleLook::Free:
				break;
			}
			return core::Color3(1, 1, 1);
		}
	}

	void AppendParticleSpheres(
		scene::EditableMeshGeometry &geometry,
		std::span<const Vector3> positions,
		std::span<const ParticleLook> looks,
		float radius
	) {
		const Icosahedron &shape = Shape();
		const float r = std::max(radius, 1e-3f);
		for (size_t p = 0; p < positions.size(); ++p) {
			const uint32_t first = uint32_t(geometry.Positions.size());
			const core::Color3 colour = Colour(p < looks.size() ? looks[p] : ParticleLook::Free);
			for (const Vector3 &corner : shape.Corners) {
				geometry.Positions.push_back(positions[p] + corner * r);
				geometry.Normals.push_back(corner);
				geometry.UVs.emplace_back();
				geometry.Colours.push_back(colour);
				geometry.Alphas.push_back(1.0f);
			}
			for (const uint32_t corner : shape.Faces)
				geometry.Indices.push_back(first + corner);
		}
	}

	bool MoveParticleSpheres(
		ecs::Store &store,
		ecs::Entity entity,
		std::span<const Vector3> sheet,
		std::span<const Vector3> centres,
		std::span<const ParticleLook> looks,
		float radius
	) {
		const Icosahedron &shape = Shape();
		constexpr size_t CORNERS = 12;
		const size_t count = sheet.size() + centres.size() * CORNERS;
		const scene::EditableMesh *mesh = store.Get<scene::EditableMesh>(entity);
		if (mesh == nullptr || mesh->Positions.size() != count) return false;
		const float r = std::max(radius, 1e-3f);
		std::vector<Vector3> positions(count);
		std::copy(sheet.begin(), sheet.end(), positions.begin());
		bool recoloured = false;
		for (size_t p = 0; p < centres.size(); ++p) {
			const size_t first = sheet.size() + p * CORNERS;
			for (size_t corner = 0; corner < CORNERS; ++corner)
				positions[first + corner] = centres[p] + shape.Corners[corner] * r;
			recoloured = recoloured ||
						 mesh->Colours[first] != Colour(p < looks.size() ? looks[p] : ParticleLook::Free);
		}
		if (recoloured) {
			std::vector<scene::EditableAttribute> colours(centres.size() * CORNERS);
			for (size_t p = 0; p < centres.size(); ++p) {
				const core::Color3 colour = Colour(p < looks.size() ? looks[p] : ParticleLook::Free);
				std::fill_n(
					colours.begin() + long(p * CORNERS),
					CORNERS,
					scene::EditableAttribute{
						colour.R, colour.G, colour.B, mesh->Alphas[sheet.size() + p * CORNERS]
					}
				);
			}
			(void)scene::SetEditableVertexStream(
				store,
				entity,
				scene::EditableVertexStream::Colour,
				std::as_bytes(std::span(colours)),
				uint32_t(sheet.size())
			);
		}
		return scene::SetEditableVertexStream(
			store, entity, scene::EditableVertexStream::Position, std::as_bytes(std::span(positions))
		);
	}

	void PublishParticleSpheres(
		ecs::Store &store,
		ecs::Entity entity,
		std::span<const Vector3> positions,
		std::span<const ParticleLook> looks,
		float radius
	) {
		scene::EditableMeshGeometry geometry;
		AppendParticleSpheres(geometry, positions, looks, radius);
		if (geometry.Positions.empty()) return;
		Vector3 low = geometry.Positions[0], high = low;
		for (const Vector3 &p : geometry.Positions) {
			low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
			high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
		}
		(void)scene::ReplaceEditableMesh(store, entity, std::move(geometry));
		const Vector3 half = (high - low) * 0.5f;
		if (auto *transform = store.GetMutable<scene::Transform>(entity)) {
			if (auto *previous = store.GetMutable<scene::PreviousTransform>(entity))
				previous->Frame = transform->Frame;
			transform->Frame = core::CFrame((low + high) * 0.5f);
		}
		if (auto *bounds = store.GetMutable<scene::Bounds>(entity))
			bounds->HalfExtent =
				Vector3(std::max(half.X, 1e-3f), std::max(half.Y, 1e-3f), std::max(half.Z, 1e-3f));
		if (auto *visual = store.GetMutable<scene::Visual>(entity)) {
			const core::Name name = scene::EditableMeshContentName(store, entity);
			if (visual->Mesh != name) visual->Mesh = name;
		}
	}
}
