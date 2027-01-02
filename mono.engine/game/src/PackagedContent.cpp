#include <engine/assets/ContentForm.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/game/PackagedContent.hpp>
#include <engine/game/PlanetContent.hpp>
#include <engine/game/RootMotion.hpp>
#include <engine/game/SoundLengths.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/Planets.hpp>

#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace engine::game {
	namespace {
		template <class T> uint64_t RevisionOf(ecs::Store &store, uint64_t revision) {
			store.Observe<T>();
			for (const uint64_t value :
				 {store.ComponentChangeVersion<T>(), store.ComponentMembershipVersion<T>()})
				revision ^= value + 0x9e3779b97f4a7c15ull + (revision << 6) + (revision >> 2);
			return revision;
		}

		// The packaged names of one kind that a world uses, each once.
		class Wanted {
		  public:
			void Add(core::Name name) {
				// Neighbouring rows mostly name the same thing.
				if (!name.IsValid() || name == Last) return;
				Last = name;
				if (assets::IsPackagedName(name.Text()) && Seen.insert(name.Id()).second)
					Names.push_back(name);
			}
			const std::vector<core::Name> &All() const {
				return Names;
			}

		  private:
			core::Name Last;
			std::unordered_set<uint32_t> Seen;
			std::vector<core::Name> Names;
		};
	}

	PackagedContentReader::PackagedContentReader(std::filesystem::path root) : Root(std::move(root)) {}

	size_t PackagedContentReader::Update(ecs::Store &store) {
		uint64_t revision = 0xcbf29ce484222325ull;
		revision = RevisionOf<scene::Collider>(store, revision);
		revision = RevisionOf<scene::Visual>(store, revision);
		revision = RevisionOf<scene::AnimationClip>(store, revision);
		revision = RevisionOf<scene::Sound>(store, revision);
		revision = RevisionOf<scene::TerrainPlanet>(store, revision);
		if (revision == Scanned) return 0;
		Scanned = revision;

		ENGINE_PROFILE_CAT("packaged content", core::ProfileCategory::Assets);
		ENGINE_DELTA("game.content.names.scan");
		Wanted meshes;
		Wanted clips;
		Wanted sounds;
		Wanted planets;
		store.Each<const scene::Collider>([&](ecs::Entity entity, const scene::Collider &collider) {
			if (!scene::NamesBakedShape(collider.Shape)) return;
			meshes.Add(collider.Geometry);
			// The shape is placed by the box of the mesh its part draws.
			if (const scene::Visual *visual = store.Get<scene::Visual>(entity)) meshes.Add(visual->Mesh);
		});
		store.Each<const scene::AnimationClip>([&](ecs::Entity, const scene::AnimationClip &clip) {
			if (clip.Asset.IsValid() && assets::FormOfName(clip.Asset.Text()) != assets::ContentForm::ASeq)
				clips.Add(clip.Asset);
		});
		store.Each<const scene::Sound>([&](ecs::Entity, const scene::Sound &sound) {
			sounds.Add(sound.SoundId);
		});
		store.Each<const scene::TerrainPlanet>([&](ecs::Entity, const scene::TerrainPlanet &planet) {
			planets.Add(planet.Map);
		});

		size_t read = 0;
		// Hands the file of every wanted name the world lacks to `add`, which says
		// whether it could use it.
		const auto gather = [&](const Wanted &wanted, const auto &has, const auto &add) {
			size_t added = 0;
			for (const core::Name name : wanted.All()) {
				if (has(name) || Unusable.contains(name.Id())) continue;
				const std::optional<std::vector<std::byte>> bytes = assets::ReadPackaged(Root, name.Text());
				if (!bytes) ENGINE_WARN("content: this program ships no '{}'", name.Text());
				read += bytes ? 1 : 0;
				if (bytes && add(name, std::span<const std::byte>(*bytes)))
					added++;
				else
					Unusable.insert(name.Id());
			}
			return added;
		};

		const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);
		scene::CollisionShapes arrived;
		const size_t baked = gather(
			meshes,
			[&](core::Name name) {
				return shapes != nullptr &&
					   (shapes->FindHull(name) != nullptr || shapes->FindMesh(name) != nullptr);
			},
			[&](core::Name name, std::span<const std::byte> bytes) {
				return AddCollisionShapes(arrived, name, bytes);
			}
		);
		if (baked != 0) MergeCollisionShapes(store, arrived);

		const auto *motion = store.Resource<scene::RootMotionClips>();
		scene::RootMotionClips moved;
		const size_t curves = gather(
			clips,
			[&](core::Name name) { return motion != nullptr && motion->Timelines.contains(name.Id()); },
			[&](core::Name name, std::span<const std::byte> bytes) {
				return AddRootMotionClip(moved, name, bytes);
			}
		);
		if (curves != 0) MergeRootMotionClips(store, moved);

		const auto *lengths = store.Resource<scene::SoundLengths>();
		scene::SoundLengths heard = lengths != nullptr ? *lengths : scene::SoundLengths{};
		const size_t timed = gather(
			sounds,
			[&](core::Name name) { return heard.Seconds.contains(name.Id()); },
			[&](core::Name name, std::span<const std::byte> bytes) {
				return AddSoundLength(heard, name, bytes);
			}
		);
		if (timed != 0) store.SetResource(std::move(heard));

		scene::PlanetMaps mapped;
		const size_t maps = gather(
			planets,
			[&](core::Name name) { return scene::PlanetMapOf(store, name) != nullptr; },
			[&](core::Name name, std::span<const std::byte> bytes) {
				return AddPlanetMap(mapped, name, bytes);
			}
		);
		if (maps != 0) scene::MergePlanetMaps(store, mapped);

		if (read != 0) core::Metrics::Count("content.packaged.files", static_cast<double>(read));
		return read;
	}

	void RegisterPackagedContentSystem(ecs::Scheduler &scheduler, const std::filesystem::path &root) {
		if (scheduler.HasSystem("content.packaged", ecs::Phase::PreSimulation)) return;
		// The scheduler belongs to one world, so its reader does too.
		scheduler.Add(
			"content.packaged",
			ecs::Phase::PreSimulation,
			[reader = std::make_shared<PackagedContentReader>(root)](ecs::Store &store) {
				if (store.AdoptOnly()) return;
				(void)reader->Update(store);
				// What its host holds came before the first tick and what ships has just been
				// read, so a map that is not here now never comes.
				if (store.CountMatching<scene::TerrainPlanet>() != 0) scene::CompletePlanetMaps(store);
			},
			ecs::SystemOrder{
				{}, {}, {"animation.clip-timelines", "animation.root-motion", "character.step"}, {}
			}
		);
		scheduler.SetCategory("content.packaged", core::ProfileCategory::Assets);
	}
}
