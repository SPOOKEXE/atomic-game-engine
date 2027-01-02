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
		// A unit octahedron: six corners, eight faces wound outward. The
		// fewest corners that still read as a ball, since every drawn particle
		// sends its corners to the renderer each step, twice over.
		struct Octahedron {
			std::array<Vector3, 6> Corners;
			std::array<uint32_t, 24> Faces;

			Octahedron() {
				Corners = {
					Vector3(1, 0, 0),
					Vector3(-1, 0, 0),
					Vector3(0, 1, 0),
					Vector3(0, -1, 0),
					Vector3(0, 0, 1),
					Vector3(0, 0, -1),
				};
				size_t at = 0;
				for (const int x : {1, -1})
					for (const int y : {1, -1})
						for (const int z : {1, -1}) {
							const uint32_t a = x > 0 ? 0 : 1, b = y > 0 ? 2 : 3, c = z > 0 ? 4 : 5;
							const bool outward = x * y * z > 0;
							Faces[at++] = a;
							Faces[at++] = outward ? b : c;
							Faces[at++] = outward ? c : b;
						}
			}
		};

		const Octahedron &Shape() {
			static const Octahedron shape;
			return shape;
		}
	}

	core::Color3 Colour(ParticleLook look) {
		switch (look) {
		case ParticleLook::Pinned:
			return core::Color3(1.0f, 0.15f, 0.15f);
		case ParticleLook::Touching:
			return core::Color3(1.0f, 0.85f, 0.1f);
		case ParticleLook::Free:
		case ParticleLook::Gone:
			break;
		}
		return core::Color3(1, 1, 1);
	}

	namespace {
		constexpr size_t CORNERS = 6;

		// The look a particle's first sphere wears: its own unless touching,
		// which the second sphere shows.
		ParticleLook Lasting(ParticleLook look) {
			return look == ParticleLook::Touching ? ParticleLook::Free : look;
		}

		// The corners of a particle's two spheres from `first`: the one its
		// look shows at `centre`, the other shrunk to the centre point, where
		// its triangles cover nothing; both shrunk when it is gone.
		void PlaceSpheres(
			std::span<Vector3> out, const Vector3 &centre, ParticleLook look, float r, const Octahedron &shape
		) {
			const bool touching = look == ParticleLook::Touching, gone = look == ParticleLook::Gone;
			for (size_t corner = 0; corner < CORNERS; ++corner) {
				const Vector3 at = centre + shape.Corners[corner] * r;
				out[corner] = touching || gone ? centre : at;
				out[CORNERS + corner] = touching && !gone ? at : centre;
			}
		}
	}

	void AppendParticleSpheres(
		scene::EditableMeshGeometry &geometry,
		std::span<const Vector3> positions,
		std::span<const ParticleLook> looks,
		float radius
	) {
		const Octahedron &shape = Shape();
		const float r = std::max(radius, 1e-3f);
		std::array<Vector3, CORNERS * 2> placed;
		for (size_t p = 0; p < positions.size(); ++p) {
			const uint32_t first = uint32_t(geometry.Positions.size());
			const ParticleLook look = p < looks.size() ? looks[p] : ParticleLook::Free;
			PlaceSpheres(placed, positions[p], look, r, shape);
			for (size_t sphere = 0; sphere < 2; ++sphere) {
				const core::Color3 colour = Colour(sphere == 0 ? Lasting(look) : ParticleLook::Touching);
				for (size_t corner = 0; corner < CORNERS; ++corner) {
					geometry.Positions.push_back(placed[sphere * CORNERS + corner]);
					geometry.Normals.push_back(shape.Corners[corner]);
					geometry.UVs.emplace_back();
					geometry.Colours.push_back(colour);
					geometry.Alphas.push_back(1.0f);
				}
				for (const uint32_t corner : shape.Faces)
					geometry.Indices.push_back(first + uint32_t(sphere * CORNERS) + corner);
			}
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
		const Octahedron &shape = Shape();
		const size_t count = sheet.size() + centres.size() * CORNERS * 2;
		const scene::EditableMesh *mesh = store.Get<scene::EditableMesh>(entity);
		if (mesh == nullptr || mesh->Positions.size() != count) return false;
		const float r = std::max(radius, 1e-3f);
		std::vector<Vector3> positions(count);
		std::copy(sheet.begin(), sheet.end(), positions.begin());
		bool recoloured = false;
		for (size_t p = 0; p < centres.size(); ++p) {
			const size_t first = sheet.size() + p * CORNERS * 2;
			const ParticleLook look = p < looks.size() ? looks[p] : ParticleLook::Free;
			PlaceSpheres(std::span(positions).subspan(first, CORNERS * 2), centres[p], look, r, shape);
			// Only a pin or its release recolours; touching moves vertices.
			recoloured =
				recoloured || (look != ParticleLook::Touching && mesh->Colours[first] != Colour(look));
		}
		if (recoloured) {
			std::vector<scene::EditableAttribute> colours(centres.size() * CORNERS * 2);
			for (size_t p = 0; p < centres.size(); ++p) {
				const size_t first = sheet.size() + p * CORNERS * 2;
				const ParticleLook look = p < looks.size() ? looks[p] : ParticleLook::Free;
				for (size_t sphere = 0; sphere < 2; ++sphere) {
					// A touching particle's hidden sphere keeps the colour it has.
					const core::Color3 colour = sphere == 1 ? Colour(ParticleLook::Touching)
												: look == ParticleLook::Touching ? mesh->Colours[first]
																				 : Colour(look);
					std::fill_n(
						colours.begin() + long((p * 2 + sphere) * CORNERS),
						CORNERS,
						scene::EditableAttribute{
							colour.R, colour.G, colour.B, mesh->Alphas[first + sphere * CORNERS]
						}
					);
				}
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

	bool SpherePositions(
		std::vector<Vector3> &out,
		size_t was,
		std::span<const core::Color3> colours,
		std::span<const Vector3> centres,
		std::span<const ParticleLook> looks,
		float radius
	) {
		const Octahedron &shape = Shape();
		const size_t sheet = out.size(), count = sheet + centres.size() * CORNERS * 2;
		if (was != count || colours.size() != count) return false;
		const float r = std::max(radius, 1e-3f);
		out.resize(count);
		for (size_t p = 0; p < centres.size(); ++p) {
			const size_t first = sheet + p * CORNERS * 2;
			const ParticleLook look = p < looks.size() ? looks[p] : ParticleLook::Free;
			if (look != ParticleLook::Touching && colours[first] != Colour(look)) return false;
			PlaceSpheres(std::span(out).subspan(first, CORNERS * 2), centres[p], look, r, shape);
		}
		return true;
	}

	void GrowBySpheres(
		Vector3 &low,
		Vector3 &high,
		std::span<const Vector3> centres,
		std::span<const ParticleLook> looks,
		float radius
	) {
		const float round = std::max(radius, 1e-3f);
		for (size_t p = 0; p < centres.size(); ++p) {
			const float r = p < looks.size() && looks[p] == ParticleLook::Gone ? 0.0f : round;
			const Vector3 &at = centres[p];
			low = Vector3(std::min(low.X, at.X - r), std::min(low.Y, at.Y - r), std::min(low.Z, at.Z - r));
			high =
				Vector3(std::max(high.X, at.X + r), std::max(high.Y, at.Y + r), std::max(high.Z, at.Z + r));
		}
	}

	void PublishParticleSpheres(
		ecs::Store &store,
		ecs::Entity entity,
		std::span<const Vector3> positions,
		std::span<const ParticleLook> looks,
		float radius,
		bool drawn
	) {
		if (positions.empty()) return;
		Vector3 low = positions[0], high = low;
		GrowBySpheres(low, high, positions, looks, radius);
		if (!drawn || !MoveParticleSpheres(store, entity, {}, positions, looks, radius)) {
			scene::EditableMeshGeometry geometry;
			AppendParticleSpheres(geometry, positions, looks, radius);
			(void)scene::ReplaceEditableMesh(store, entity, std::move(geometry));
		}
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
