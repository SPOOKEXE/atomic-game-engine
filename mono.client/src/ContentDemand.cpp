#include <engine/ecs/Store.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/gui/Components.hpp>
#include <engine/imagegraph/Content.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/TileSets.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>

#include <array>
#include <client/ContentDemand.hpp>
#include <cstddef>
#include <string_view>
#include <unordered_set>

namespace client {

	namespace {
		uint64_t Fold(uint64_t hash, uint64_t value) {
			hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
			return hash;
		}

		template <class T> void ObserveRevision(engine::ecs::Store &store, uint64_t &revision) {
			store.Observe<T>();
			revision = Fold(revision, store.ComponentChangeVersion<T>());
			// Membership epochs include removals, destruction and replacements
			// with unchanged counts, without querying matching archetypes.
			revision = Fold(revision, store.ComponentMembershipVersion<T>());
		}

		// Appends one name if it is a name at all.
		void Want(
			std::vector<engine::core::Name> &out,
			std::unordered_set<uint32_t> &seen,
			const engine::core::Name &name
		) {
			if (!name.IsValid()) return;
			// A UDIM set wants each of its tiles rather than its own name.
			if (engine::scene::IsTileSet(name.Text())) {
				if (!seen.insert(name.Id()).second) return;
				for (const auto &tile : engine::scene::ExpandTileSet(name.Text()))
					if (seen.insert(tile.Texture.Id()).second) out.push_back(tile.Texture);
				return;
			}
			// So does the layer set of a texture array.
			if (engine::scene::IsLayerSet(name.Text())) {
				if (!seen.insert(name.Id()).second) return;
				for (const auto &layer : engine::scene::ExpandLayerSet(name.Text()))
					if (seen.insert(layer.Id()).second) out.push_back(layer);
				return;
			}
			if (seen.insert(name.Id()).second) {
				out.push_back(name);
			}
		}

		// Tells a row that names exactly what the previous row of the same walk
		// named. Rows of one table mostly share their names, and wanting a name
		// again adds nothing, so a repeat skips its lookups.
		template <size_t N> class RepeatFilter {
		  public:
			bool Repeat(const std::array<engine::core::Name, N> &names) {
				if (Any && names == Last) return true;
				Any = true;
				Last = names;
				return false;
			}

		  private:
			bool Any = false;
			std::array<engine::core::Name, N> Last{};
		};
	}

	uint64_t WantedContentRevision(engine::ecs::Store &store) {
		uint64_t revision = 0xcbf29ce484222325ull;
		ObserveRevision<engine::scene::Visual>(store, revision);
		ObserveRevision<engine::scene::MaterialRef>(store, revision);
		ObserveRevision<engine::scene::BakedShader>(store, revision);
		ObserveRevision<engine::scene::Sound>(store, revision);
		ObserveRevision<engine::scene::LocalSound>(store, revision);
		ObserveRevision<engine::scene::SurfaceAppearance>(store, revision);
		ObserveRevision<engine::gui::Picture>(store, revision);
		ObserveRevision<engine::gui::Scrolling>(store, revision);
		ObserveRevision<engine::gui::VideoSource>(store, revision);
		ObserveRevision<engine::scene::LODAuto>(store, revision);
		ObserveRevision<engine::scene::LODCustom>(store, revision);
		ObserveRevision<engine::scene::ImageGraph>(store, revision);
		ObserveRevision<engine::scene::FoliageSpecies>(store, revision);
		ObserveRevision<engine::effects::ParticleEmitter>(store, revision);
		ObserveRevision<engine::effects::ParticleMesh>(store, revision);
		ObserveRevision<engine::effects::Beam>(store, revision);
		ObserveRevision<engine::effects::Trail>(store, revision);
		ObserveRevision<engine::effects::Decal>(store, revision);
		ObserveRevision<engine::effects::ProjectedDecal>(store, revision);
		ObserveRevision<engine::effects::Texture>(store, revision);
		ObserveRevision<engine::scene::SkyboxTextures>(store, revision);
		ObserveRevision<engine::scene::AnimationClip>(store, revision);
		ObserveRevision<engine::ecs::Hierarchy>(store, revision);
		ObserveRevision<engine::scene::TerrainLayer>(store, revision);
		// What a layer's material is made of is known once the material has arrived.
		// Other materials write what they name into their part.
		if (store.CountMatching<engine::scene::TerrainLayer>() != 0)
			if (const auto *materials = store.Resource<engine::scene::MaterialCatalogue>())
				revision = Fold(revision, materials->Revision);
		return revision;
	}

	void CollectWantedContent(engine::ecs::Store &store, std::vector<engine::core::Name> &out) {
		// Separate typed walks keep every content-bearing component explicit.
		// `WantedContentRevision` prevents this function from running at all in
		// the steady state, so this path is paid when a reference changes rather
		// than once per presentation.
		std::unordered_set<uint32_t> seen;
		seen.reserve(out.size() + 16);
		for (const engine::core::Name &name : out) {
			if (name.IsValid()) {
				seen.insert(name.Id());
			}
		}

		store.Each<const engine::scene::ImageGraph>(
			[&out, &seen](engine::ecs::Entity, const engine::scene::ImageGraph &graph) {
				Want(out, seen, graph.Graph);
				// A script graph that reads another instance's output demands that
				// output like an image slot would, so the producer is evaluated. The
				// quoted references are read straight from the text: this runs whenever
				// an input moves, and parsing every document then costs milliseconds.
				constexpr std::string_view OPENING = "\"imagegraph-instance://";
				const std::string_view text = graph.Document;
				for (size_t at = text.find(OPENING); at != text.npos; at = text.find(OPENING, at + 1)) {
					const size_t end = text.find('"', at + 1);
					if (end == text.npos) return;
					const std::string_view source = text.substr(at + 1, end - at - 1);
					if (engine::imagegraph::IsInstanceSource(source))
						Want(out, seen, engine::core::Name(source));
				}
			}
		);

		const auto *meshes = store.Resource<engine::scene::MeshCatalogue>();
		RepeatFilter<1> visuals;
		store.Each<const engine::scene::Visual>(
			[&out, &seen, &visuals, meshes](engine::ecs::Entity, const engine::scene::Visual &visual) {
				if (visuals.Repeat({visual.Mesh})) return;
				Want(out, seen, visual.Mesh);
				if (meshes)
					for (const auto texture : meshes->Sheets(visual.Mesh))
						Want(out, seen, texture);
			}
		);

		// Plants draw their meshes without a `Visual`, every level of them.
		store.Each<const engine::scene::FoliageSpecies>(
			[&out, &seen, meshes](engine::ecs::Entity, const engine::scene::FoliageSpecies &species) {
				for (const engine::core::Name &mesh : species.Meshes) {
					Want(out, seen, mesh);
					if (meshes)
						for (const auto texture : meshes->Sheets(mesh))
							Want(out, seen, texture);
				}
			}
		);

		// So do an emitter's particles, near and far.
		store.Each<const engine::effects::ParticleMesh>(
			[&out, &seen, meshes](engine::ecs::Entity, const engine::effects::ParticleMesh &particle) {
				for (const engine::core::Name &mesh : {particle.Mesh, particle.FarMesh}) {
					Want(out, seen, mesh);
					if (meshes)
						for (const auto texture : meshes->Sheets(mesh))
							Want(out, seen, texture);
				}
			}
		);

		// The ground's layers name their materials without a part that wears them.
		store.Each<const engine::scene::TerrainLayer>([&](engine::ecs::Entity,
														  const engine::scene::TerrainLayer &layer) {
			if (!layer.Material.IsValid()) return;
			Want(out, seen, layer.Material);
			const engine::scene::MaterialMaps maps = engine::scene::ColourMapOf(store, layer.Material);
			for (const engine::core::Name &name :
				 {maps.Colour, maps.Normal, maps.Roughness, maps.Occlusion, maps.Height, maps.PackedPbr})
				Want(out, seen, name);
		});

		RepeatFilter<12> materials;
		store.Each<const engine::scene::MaterialRef>(
			[&out, &seen, &materials](engine::ecs::Entity, const engine::scene::MaterialRef &material) {
				const std::array<engine::core::Name, 12> names{
					material.Asset,
					material.Shader,
					material.ColourMap,
					material.NormalMap,
					material.RoughnessMap,
					material.OcclusionMap,
					material.HeightMap,
					material.MetalnessMap,
					material.EmissiveMap,
					material.PackedPbrMap,
					material.MaterialTexture0,
					material.MaterialTexture1
				};
				if (materials.Repeat(names)) return;
				for (const engine::core::Name &name : names)
					if (name != material.Shader || name.Text().ends_with(".ashader")) Want(out, seen, name);
			}
		);

		// What a material graph's shaders were compiled into.
		store.Each<const engine::scene::BakedShader>(
			[&out, &seen](engine::ecs::Entity, const engine::scene::BakedShader &baked) {
				Want(out, seen, baked.Asset);
			}
		);

		store.Each<const engine::scene::Sound>([&out, &seen](
												   engine::ecs::Entity, const engine::scene::Sound &sound
											   ) { Want(out, seen, sound.SoundId); });

		// What this client's own scripts put on a server's sound.
		store.Each<const engine::scene::LocalSound>(
			[&out, &seen](engine::ecs::Entity, const engine::scene::LocalSound &local) {
				Want(out, seen, local.Value.SoundId);
			}
		);

		store.Each<const engine::scene::AnimationClip>(
			[&out, &seen](engine::ecs::Entity, const engine::scene::AnimationClip &clip) {
				Want(out, seen, clip.Asset);
			}
		);

		RepeatFilter<10> appearances;
		store.Each<const engine::scene::SurfaceAppearance>(
			[&out,
			 &seen,
			 &appearances](engine::ecs::Entity, const engine::scene::SurfaceAppearance &appearance) {
				// **Every map a part names, not just its colour.** A normal map
				// nothing asked for is a texture that never arrives, and the
				// G-buffer then samples the default for a material that has one
				// - which looks like the map being wrong rather than missing.
				if (appearances.Repeat(
						{appearance.ColourMap,
						 appearance.NormalMap,
						 appearance.RoughnessMap,
						 appearance.OcclusionMap,
						 appearance.HeightMap,
						 appearance.MetalnessMap,
						 appearance.EmissiveMap,
						 appearance.PackedPbrMap,
						 appearance.MaterialTexture0,
						 appearance.MaterialTexture1}
					))
					return;
				Want(out, seen, appearance.ColourMap);
				Want(out, seen, appearance.NormalMap);
				Want(out, seen, appearance.RoughnessMap);
				Want(out, seen, appearance.OcclusionMap);
				Want(out, seen, appearance.HeightMap);
				Want(out, seen, appearance.MetalnessMap);
				Want(out, seen, appearance.EmissiveMap);
				Want(out, seen, appearance.PackedPbrMap);
				Want(out, seen, appearance.MaterialTexture0);
				Want(out, seen, appearance.MaterialTexture1);
			}
		);

		store.Each<const engine::gui::Picture>(
			[&out, &seen](engine::ecs::Entity, const engine::gui::Picture &picture) {
				Want(out, seen, picture.Image);
				Want(out, seen, picture.HoverImage);
				Want(out, seen, picture.PressedImage);
			}
		);

		store.Each<const engine::gui::Scrolling>(
			[&out, &seen](engine::ecs::Entity, const engine::gui::Scrolling &scrolling) {
				Want(out, seen, scrolling.TopImage);
				Want(out, seen, scrolling.MidImage);
				Want(out, seen, scrolling.BottomImage);
			}
		);
		store.Each<const engine::gui::VideoSource>(
			[&out, &seen](engine::ecs::Entity, const engine::gui::VideoSource &source) {
				Want(out, seen, source.Video);
			}
		);
		store.Each<const engine::scene::LODAuto>([&out, &seen](
													 engine::ecs::Entity, const engine::scene::LODAuto &lod
												 ) { Want(out, seen, lod.Billboard); });
		store.Each<const engine::scene::LODCustom>(
			[&out, &seen](engine::ecs::Entity, const engine::scene::LODCustom &lod) {
				Want(out, seen, lod.Billboard);
			}
		);

		store.Each<const engine::effects::ParticleEmitter>(
			[&out, &seen](engine::ecs::Entity, const engine::effects::ParticleEmitter &emitter) {
				Want(out, seen, emitter.Texture);
			}
		);

		store.Each<const engine::effects::Beam>([&out, &seen](
													engine::ecs::Entity, const engine::effects::Beam &beam
												) { Want(out, seen, beam.Texture); });

		store.Each<const engine::effects::Trail>([&out, &seen](
													 engine::ecs::Entity, const engine::effects::Trail &trail
												 ) { Want(out, seen, trail.Texture); });

		store.Each<const engine::effects::Decal>([&out, &seen](
													 engine::ecs::Entity, const engine::effects::Decal &decal
												 ) { Want(out, seen, decal.Image); });

		store.Each<const engine::effects::ProjectedDecal>(
			[&out, &seen](engine::ecs::Entity, const engine::effects::ProjectedDecal &decal) {
				Want(out, seen, decal.ColourMap);
				Want(out, seen, decal.NormalMap);
				Want(out, seen, decal.RoughnessMap);
				Want(out, seen, decal.MetalnessMap);
				Want(out, seen, decal.EmissiveMap);
			}
		);

		store.Each<const engine::effects::Texture>(
			[&out, &seen](engine::ecs::Entity, const engine::effects::Texture &texture) {
				Want(out, seen, texture.Image);
			}
		);

		// Skybox faces are demand-loaded like every other texture, but only for
		// the provider hierarchy resolution selected. Asking for every inactive
		// sibling would spend device memory on content that cannot reach a pixel.
		const engine::scene::Environment environment = engine::scene::EnvironmentOf(store);
		if (environment.Skybox == engine::scene::SkyboxSource::Textures && environment.Textures.Enabled) {
			Want(out, seen, environment.Textures.Front);
			Want(out, seen, environment.Textures.Back);
			Want(out, seen, environment.Textures.Left);
			Want(out, seen, environment.Textures.Right);
			Want(out, seen, environment.Textures.Up);
			Want(out, seen, environment.Textures.Down);
		}
	}
}
