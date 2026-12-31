#include <engine/assets/Builtin.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/gui/Components.hpp>
#include <engine/imagegraph/Content.hpp>
#include <engine/imagegraph/Reference.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/TileSets.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/BouncedLight.hpp>
#include <engine/scene/environment/ReflectionProbe.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/StyleFields.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <client/ContentDemand.hpp>
#include <cstddef>
#include <span>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace client {

	namespace {
		uint64_t Fold(uint64_t hash, uint64_t value) {
			hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
			return hash;
		}

		// Appends one name if it is a name at all.
		void Want(
			std::vector<engine::core::Name> &out,
			std::unordered_set<uint32_t> &seen,
			const engine::core::Name &name
		) {
			// A style is its own content: there is no file of that name.
			if (!name.IsValid() || engine::scene::IsStyleText(name.Text())) return;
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

		using engine::core::Name;
		using engine::ecs::ComponentId;
		using engine::ecs::Entity;
		using engine::ecs::Store;

		// What each kind of row names. Most rows of a kind name the same things.
		template <class T> struct Naming;
		template <> struct Naming<engine::scene::Visual> {
			static auto Of(const engine::scene::Visual &row) {
				return std::array{row.Mesh};
			}
		};
		template <> struct Naming<engine::scene::FoliageSpecies> {
			static const auto &Of(const engine::scene::FoliageSpecies &row) {
				return row.Meshes;
			}
		};
		template <> struct Naming<engine::effects::ParticleMesh> {
			static auto Of(const engine::effects::ParticleMesh &row) {
				return std::array{row.Mesh, row.FarMesh};
			}
		};
		template <> struct Naming<engine::scene::TerrainLayer> {
			static auto Of(const engine::scene::TerrainLayer &row) {
				return std::array{row.Material};
			}
		};
		template <> struct Naming<engine::scene::WaterCaustics> {
			static auto Of(const engine::scene::WaterCaustics &row) {
				return std::array{row.Map};
			}
		};
		template <> struct Naming<engine::scene::LightProbes> {
			static auto Of(const engine::scene::LightProbes &row) {
				return std::array{row.Baked};
			}
		};
		template <> struct Naming<engine::scene::ReflectionProbe> {
			static auto Of(const engine::scene::ReflectionProbe &row) {
				return std::array{row.Baked};
			}
		};
		template <> struct Naming<engine::scene::MaterialRef> {
			static auto Of(const engine::scene::MaterialRef &row) {
				return std::array{
					row.Asset,
					// A shader's own name is a program and no file, unless it is one.
					row.Shader.Text().ends_with(".ashader") ? row.Shader : Name{},
					row.ColourMap,
					row.NormalMap,
					row.RoughnessMap,
					row.OcclusionMap,
					row.HeightMap,
					row.MetalnessMap,
					row.EmissiveMap,
					row.PackedPbrMap,
					row.ScatterMap,
					row.MaterialTexture0,
					row.MaterialTexture1
				};
			}
		};
		template <> struct Naming<engine::scene::BakedShader> {
			static auto Of(const engine::scene::BakedShader &row) {
				return std::array{row.Asset};
			}
		};
		template <> struct Naming<engine::scene::Sound> {
			static auto Of(const engine::scene::Sound &row) {
				return std::array{row.SoundId};
			}
		};
		// What this client's own scripts put on a server's sound.
		template <> struct Naming<engine::scene::LocalSound> {
			static auto Of(const engine::scene::LocalSound &row) {
				return std::array{row.Value.SoundId};
			}
		};
		template <> struct Naming<engine::scene::AnimationClip> {
			static auto Of(const engine::scene::AnimationClip &row) {
				return std::array{row.Asset};
			}
		};
		// Every map and not the colour alone: one that nothing asked for never
		// arrives, and then the picture looks wrong and not unfinished.
		template <> struct Naming<engine::scene::SurfaceAppearance> {
			static auto Of(const engine::scene::SurfaceAppearance &row) {
				return std::array{
					row.ColourMap,
					row.NormalMap,
					row.RoughnessMap,
					row.OcclusionMap,
					row.HeightMap,
					row.MetalnessMap,
					row.EmissiveMap,
					row.PackedPbrMap,
					row.ScatterMap,
					row.MaterialTexture0,
					row.MaterialTexture1
				};
			}
		};
		template <> struct Naming<engine::gui::Picture> {
			static auto Of(const engine::gui::Picture &row) {
				return std::array{row.Image, row.HoverImage, row.PressedImage};
			}
		};
		template <> struct Naming<engine::gui::Scrolling> {
			static auto Of(const engine::gui::Scrolling &row) {
				return std::array{row.TopImage, row.MidImage, row.BottomImage};
			}
		};
		template <> struct Naming<engine::gui::VideoSource> {
			static auto Of(const engine::gui::VideoSource &row) {
				return std::array{row.Video};
			}
		};
		template <> struct Naming<engine::scene::LODAuto> {
			static auto Of(const engine::scene::LODAuto &row) {
				return std::array{row.Billboard};
			}
		};
		template <> struct Naming<engine::scene::LODCustom> {
			static auto Of(const engine::scene::LODCustom &row) {
				return std::array{row.Billboard};
			}
		};
		template <> struct Naming<engine::effects::ParticleEmitter> {
			static auto Of(const engine::effects::ParticleEmitter &row) {
				return std::array{row.Texture};
			}
		};
		template <> struct Naming<engine::effects::Beam> {
			static auto Of(const engine::effects::Beam &row) {
				return std::array{row.Texture};
			}
		};
		template <> struct Naming<engine::effects::Trail> {
			static auto Of(const engine::effects::Trail &row) {
				return std::array{row.Texture};
			}
		};
		template <> struct Naming<engine::effects::Decal> {
			static auto Of(const engine::effects::Decal &row) {
				return std::array{row.Image};
			}
		};
		template <> struct Naming<engine::effects::ProjectedDecal> {
			static auto Of(const engine::effects::ProjectedDecal &row) {
				return std::array{
					row.ColourMap, row.NormalMap, row.RoughnessMap, row.MetalnessMap, row.EmissiveMap
				};
			}
		};
		template <> struct Naming<engine::effects::Texture> {
			static auto Of(const engine::effects::Texture &row) {
				return std::array{row.Image};
			}
		};
		template <> struct Naming<engine::scene::TerrainPlanet> {
			static auto Of(const engine::scene::TerrainPlanet &row) {
				return std::array{row.Map};
			}
		};
		template <> struct Naming<engine::scene::ImageGraph> {
			// Where the outputs of other instances that its document reads begin. The asset
			// and the key by which others name this one stand before them.
			static constexpr size_t KEY = 1;
			static constexpr size_t SOURCES = 2;

			// The quoted references are read straight from the text: parsing every document
			// that a moving input belongs to costs milliseconds.
			static std::vector<Name> Of(const engine::scene::ImageGraph &row) {
				std::vector<Name> names{row.Graph, row.InstanceKey};
				constexpr std::string_view OPENING = "\"imagegraph-instance://";
				const std::string_view text = row.Document;
				for (size_t at = text.find(OPENING); at != text.npos; at = text.find(OPENING, at + 1)) {
					const size_t end = text.find('"', at + 1);
					if (end == text.npos) break;
					const std::string_view source = text.substr(at + 1, end - at - 1);
					if (engine::imagegraph::IsInstanceSource(source)) names.emplace_back(source);
				}
				return names;
			}
		};

		// How often each different list of names occurs in one kind of row, and which
		// one every row has. A write that leaves a row's names alone changes neither.
		struct NamedRows {
			struct List {
				std::vector<Name> Names{};
				size_t Rows = 0;
			};
			std::vector<List> Lists{};
			std::unordered_multimap<uint64_t, uint32_t> ByHash{};
			std::unordered_map<uint64_t, uint32_t> OfRow{};

			// @return Whether a list came into use or went out of it.
			bool Set(Entity row, std::span<const Name> names) {
				uint32_t list = 0;
				const auto held = OfRow.find(row.Id);
				if (held != OfRow.end() && std::ranges::equal(Lists[held->second].Names, names)) return false;
				uint64_t hash = 0;
				for (const Name &name : names)
					hash = Fold(hash, name.Id());
				bool known = false;
				const auto [first, last] = ByHash.equal_range(hash);
				for (auto at = first; at != last && !known; ++at)
					if (std::ranges::equal(Lists[at->second].Names, names)) {
						known = true;
						list = at->second;
					}
				if (!known) {
					list = static_cast<uint32_t>(Lists.size());
					Lists.push_back({{names.begin(), names.end()}});
					ByHash.emplace(hash, list);
				}
				bool moved = false;
				if (held != OfRow.end()) {
					moved = --Lists[held->second].Rows == 0;
					held->second = list;
				} else {
					OfRow.emplace(row.Id, list);
				}
				return Lists[list].Rows++ == 0 || moved;
			}

			bool Drop(Entity row) {
				const auto held = OfRow.find(row.Id);
				if (held == OfRow.end()) return false;
				const bool moved = --Lists[held->second].Rows == 0;
				OfRow.erase(held);
				return moved;
			}
		};

		// The kinds of row that can name content. `CollectWantedContent` lists their
		// names in this order.
		template <class... T> struct KindList {
			static constexpr size_t COUNT = sizeof...(T);
			static const std::array<ComponentId, COUNT> &Ids() {
				static const std::array<ComponentId, COUNT> ids{engine::ecs::Components::Of<T>()...};
				return ids;
			}
			template <class Body> static void Each(Body &&body) {
				size_t kind = 0;
				(body.template operator()<T>(kind++), ...);
			}
		};
		// `WantGraphSources` takes the graphs from the first place.
		using Kinds = KindList<
			engine::scene::ImageGraph,
			engine::scene::Visual,
			engine::scene::FoliageSpecies,
			engine::effects::ParticleMesh,
			engine::scene::TerrainLayer,
			engine::scene::MaterialRef,
			engine::scene::BakedShader,
			engine::scene::Sound,
			engine::scene::LocalSound,
			engine::scene::AnimationClip,
			engine::scene::SurfaceAppearance,
			engine::gui::Picture,
			engine::gui::Scrolling,
			engine::gui::VideoSource,
			engine::scene::LODAuto,
			engine::scene::LODCustom,
			engine::effects::ParticleEmitter,
			engine::effects::Beam,
			engine::effects::Trail,
			engine::effects::Decal,
			engine::effects::ProjectedDecal,
			engine::effects::Texture,
			engine::scene::WaterCaustics,
			engine::scene::LightProbes,
			engine::scene::ReflectionProbe,
			engine::scene::TerrainPlanet>;

		// The names of one world. A resource of it, and never saved: a loaded world
		// reads back an empty one and is walked once.
		struct NamedContent {
			std::array<NamedRows, Kinds::COUNT> Kinds_{};
			// The kinds each row was last read as, one bit a kind. A row is then only
			// asked about what it is or was, and not about every kind there is.
			std::unordered_map<uint64_t, uint32_t> Held{};
			// The last write of each kind that was read.
			std::array<uint64_t, Kinds::COUNT> Writes{};
			// Everything that can move an answer, folded.
			uint64_t Seen = 0;
			// The selected sky, and what decides which one that is.
			uint64_t SkySeen = 0;
			std::vector<Name> Sky{};
			uint64_t Materials = 0;
			uint64_t Revision = 0;
			// Rows read since the world was made, for tests of what a frame costs.
			uint64_t RowsRead = 0;
		};

		// Never the same number twice in a process: a host keeps it by the world's
		// place in a list, and another world may stand there next.
		uint64_t NextRevision() {
			static std::atomic<uint64_t> last{0};
			return ++last;
		}

		std::vector<Name> SkyOf(const Store &store) {
			// Only the sky that hierarchy resolution selected. Asking for every inactive
			// sibling would spend device memory on content that cannot reach a pixel.
			const engine::scene::Environment environment = engine::scene::EnvironmentOf(store);
			if (environment.Skybox != engine::scene::SkyboxSource::Textures || !environment.Textures.Enabled)
				return {};
			const auto &sky = environment.Textures;
			return {sky.Front, sky.Back, sky.Left, sky.Right, sky.Up, sky.Down};
		}

		// Which kinds each of `rows` is now, one bit a kind. A dead row is none.
		void KindsOf(const Store &store, std::span<const Entity> rows, std::vector<uint32_t> &kinds) {
			static_assert(Kinds::COUNT <= 32);
			kinds.clear();
			kinds.reserve(rows.size());
			// Rows of one table share the list of their components, and neighbours
			// are mostly of one table.
			const ComponentId *table = nullptr;
			uint32_t ofTable = 0;
			for (const Entity entity : rows) {
				const std::span<const ComponentId> held = store.ComponentsOf(entity);
				if (held.data() != table) {
					table = held.data();
					ofTable = 0;
					for (size_t kind = 0; kind < Kinds::COUNT; kind++)
						if (std::ranges::binary_search(
								held, Kinds::Ids()[kind].Index, {}, &ComponentId::Index
							))
							ofTable |= 1u << kind;
				}
				kinds.push_back(ofTable);
			}
		}

		// Brings the names of a world up to date by reading the rows that moved.
		const NamedContent &SyncNames(Store &store) {
			uint64_t now = 1;
			const auto fold = [&store](uint64_t hash, ComponentId id) {
				store.Observe(id);
				hash = Fold(hash, store.ComponentChangeVersion(id));
				// Membership epochs include removals, destruction and replacements with
				// unchanged counts.
				return Fold(hash, store.ComponentMembershipVersion(id));
			};
			for (const ComponentId id : Kinds::Ids())
				now = fold(now, id);
			// What a layer's material is made of is known once the material has arrived.
			// Other materials write what they name into their part.
			uint64_t materials = 0;
			if (store.CountMatching<engine::scene::TerrainLayer>() != 0)
				if (const auto *catalogue = store.Resource<engine::scene::MaterialCatalogue>())
					materials = catalogue->Revision;
			// A world without a sky of its own does not care how its tree moves.
			uint64_t sky = fold(1, engine::ecs::Components::Of<engine::scene::SkyboxTextures>());
			if (store.CountMatching<engine::scene::SkyboxTextures>() != 0)
				sky = fold(sky, engine::ecs::Components::Of<engine::ecs::Hierarchy>());

			const NamedContent *held = store.Resource<NamedContent>();
			if (held != nullptr && held->Seen == now && held->SkySeen == sky && held->Materials == materials)
				return *held;
			if (held == nullptr) store.SetResource(NamedContent{});

			static const Name READER("client.NamedContent");
			std::vector<Entity> listed;
			const bool complete =
				engine::ecs::TakeMembership(store, READER, Kinds::Ids(), listed, Kinds::Ids());
			NamedContent &content = *store.ResourceMutable<NamedContent>();
			bool moved = !complete || content.Revision == 0;
			// Every row that moved or was written, once each: the lists of the kinds
			// name one row again and again.
			Kinds::Each([&]<class T>(size_t kind) {
				const uint64_t writes = store.ComponentChangeVersion(Kinds::Ids()[kind]);
				if (std::exchange(content.Writes[kind], writes) == writes || !complete) return;
				const std::span<const Entity> written = store.ChangedEntitiesOf<T>();
				listed.insert(listed.end(), written.begin(), written.end());
			});
			std::ranges::sort(listed, {}, &Entity::Id);
			listed.erase(std::ranges::unique(listed, {}, &Entity::Id).begin(), listed.end());
			std::vector<uint32_t> present;
			KindsOf(store, listed, present);
			// The kinds each listed row was held as until now.
			std::vector<uint32_t> before(listed.size());
			if (!complete) content.Held.clear();
			for (size_t at = 0; at < listed.size(); at++) {
				const auto held = content.Held.find(listed[at].Id);
				if (held != content.Held.end()) before[at] = held->second;
				if (present[at] == before[at]) continue;
				if (present[at] == 0)
					content.Held.erase(held);
				else if (held != content.Held.end())
					held->second = present[at];
				else
					content.Held.emplace(listed[at].Id, present[at]);
			}

			Kinds::Each([&]<class T>(size_t kind) {
				NamedRows &rows = content.Kinds_[kind];
				const uint32_t bit = 1u << kind;
				const auto read = [&](Entity entity, const T &row) {
					content.RowsRead++;
					moved = rows.Set(entity, Naming<T>::Of(row)) || moved;
				};
				if (!complete) {
					rows = {};
					store.Each<const T>([&](Entity entity, const T &row) {
						content.Held[entity.Id] |= bit;
						read(entity, row);
					});
					return;
				}
				for (size_t at = 0; at < listed.size(); at++)
					if ((present[at] & bit) != 0)
						read(listed[at], *store.Get<T>(listed[at]));
					else if ((before[at] & bit) != 0)
						moved = rows.Drop(listed[at]) || moved;
			});
			if (content.SkySeen != sky) {
				std::vector<Name> names = SkyOf(store);
				moved = moved || names != content.Sky;
				content.Sky = std::move(names);
			}
			moved = moved || content.Materials != materials;
			content.Seen = now;
			content.SkySeen = sky;
			content.Materials = materials;
			if (moved) content.Revision = NextRevision();
			return content;
		}
	}

	void RegisterContentDemand() {
		engine::ecs::Components::Register<NamedContent>(
			"client.NamedContent",
			[](engine::core::ByteWriter &, const void *, size_t) {},
			[](engine::core::ByteReader &, void *values, size_t count) {
				for (size_t at = 0; at < count; at++)
					static_cast<NamedContent *>(values)[at] = {};
			}
		);
		engine::ecs::RegisterMembershipJournal();
	}

	uint64_t WantedContentRevision(Store &store) {
		return SyncNames(store).Revision;
	}

	uint64_t ContentRowsRead(const Store &store) {
		const NamedContent *held = store.Resource<NamedContent>();
		return held == nullptr ? 0 : held->RowsRead;
	}

	bool IsMadeHere(std::string_view name) {
		engine::assets::BuiltinMesh mesh;
		engine::assets::BuiltinTexture texture;
		return engine::imagegraph::IsEditableMeshReference(name) ||
			   engine::imagegraph::IsEditableImageReference(name) ||
			   engine::scene::IsRenderCameraContent(name) || engine::assets::BuiltinFromName(name, mesh) ||
			   engine::assets::BuiltinFromName(name, texture);
	}

	namespace {
		// Wants the outputs that shown graphs read from other instances, and what those read in
		// turn. A graph nobody shows wants nothing: a world that only keeps graphs for its
		// clients would otherwise evaluate all but the last of a chain.
		void WantGraphSources(
			const NamedRows &graphs, std::vector<Name> &out, std::unordered_set<uint32_t> &seen
		) {
			using Graph = Naming<engine::scene::ImageGraph>;
			std::unordered_multimap<uint32_t, const NamedRows::List *> byKey;
			for (const NamedRows::List &list : graphs.Lists)
				if (list.Rows != 0 && list.Names.size() > Graph::SOURCES)
					byKey.emplace(list.Names[Graph::KEY].Id(), &list);
			if (byKey.empty()) return;
			constexpr std::string_view INSTANCE = "imagegraph-instance://";
			// The list grows while it is walked, and holds every name once.
			for (size_t at = 0; at < out.size(); at++) {
				const std::string_view text = out[at].Text();
				if (!text.starts_with(INSTANCE)) continue;
				const std::string_view key = text.substr(INSTANCE.size());
				const auto [first, last] = byKey.equal_range(Name(key.substr(0, key.find('#'))).Id());
				for (auto reader = first; reader != last; ++reader)
					for (const Name &source : std::span(reader->second->Names).subspan(Graph::SOURCES))
						Want(out, seen, source);
			}
		}
	}

	void CollectWantedContent(Store &store, std::vector<Name> &out) {
		const NamedContent &content = SyncNames(store);
		std::unordered_set<uint32_t> seen;
		seen.reserve(out.size() + 16);
		for (const Name &name : out)
			if (name.IsValid()) seen.insert(name.Id());

		const auto *meshes = store.Resource<engine::scene::MeshCatalogue>();
		Kinds::Each([&]<class T>(size_t kind) {
			// These draw their meshes with the sheets the mesh files name.
			constexpr bool MESHES = std::is_same_v<T, engine::scene::Visual> ||
									std::is_same_v<T, engine::scene::FoliageSpecies> ||
									std::is_same_v<T, engine::effects::ParticleMesh>;
			for (const NamedRows::List &list : content.Kinds_[kind].Lists) {
				if (list.Rows == 0) continue;
				if constexpr (std::is_same_v<T, engine::scene::ImageGraph>) {
					Want(out, seen, list.Names.front());
					continue;
				}
				for (const Name &name : list.Names) {
					Want(out, seen, name);
					if constexpr (MESHES) {
						if (meshes)
							for (const auto texture : meshes->Sheets(name))
								Want(out, seen, texture);
					}
					// The ground's layers name their materials without a part that wears them.
					if constexpr (std::is_same_v<T, engine::scene::TerrainLayer>) {
						if (!name.IsValid()) continue;
						const engine::scene::MaterialMaps maps = engine::scene::ColourMapOf(store, name);
						for (const Name &map :
							 {maps.Colour,
							  maps.Normal,
							  maps.Roughness,
							  maps.Occlusion,
							  maps.Height,
							  maps.PackedPbr,
							  maps.Scatter})
							Want(out, seen, map);
					}
				}
			}
		});
		for (const Name &face : content.Sky)
			Want(out, seen, face);
		WantGraphSources(content.Kinds_[0], out, seen);
	}

	void
	RefusePlanetMaps(engine::ecs::Store &store, std::span<const engine::core::Name> never, bool sources) {
		if (store.CountMatching<engine::scene::TerrainPlanet>() == 0) return;
		std::vector<Name> refused;
		store.Each<const engine::scene::TerrainPlanet>([&](engine::ecs::Entity,
														   const engine::scene::TerrainPlanet &planet) {
			if (engine::scene::PlanetLandOf(store, planet).State != engine::scene::PlanetLandState::Awaited)
				return;
			if (std::ranges::find(never, planet.Map) != never.end() ||
				(!sources && !engine::assets::IsPackagedName(planet.Map.Text())))
				refused.push_back(planet.Map);
		});
		for (const Name name : refused)
			engine::scene::RefusePlanetMap(store, name);
	}
}
