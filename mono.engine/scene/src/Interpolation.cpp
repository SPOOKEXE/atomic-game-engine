#include <engine/core/DeltaProfile.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/characters/Characters.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

namespace engine::scene {

	namespace {
		bool SameFrame(const core::CFrame &one, const core::CFrame &other) {
			return std::memcmp(&one, &other, sizeof(core::CFrame)) == 0;
		}

		// Lists the rows whose placement, or the copy of it, was written since the last
		// capture, or that joined or left the bodies and limbs.
		//
		// @return `false` where nobody kept that, or where so many moved that looking at
		//         every row is cheaper. `written` is then empty.
		bool ListWrittenPlacements(ecs::Store &store, std::vector<ecs::Entity> &written) {
			static const core::Name READER("scene.previous");
			const std::array subjects{
				ecs::Components::Of<Transform>(),
				ecs::Components::Of<PreviousTransform>(),
				ecs::Components::Of<Motion>(),
				ecs::Components::Of<CharacterLimb>(),
			};
			const std::span values = std::span(subjects).first(2);
			written.clear();
			if (!std::ranges::all_of(values, [&](ecs::ComponentId id) {
					return store.ComponentChangeVersion(id) != 0;
				}))
				return false;
			if (!ecs::TakeMembership(store, READER, subjects, written, values, subjects[2])) return false;
			for (const std::span<const ecs::Entity> rows :
				 {store.ChangedEntitiesOf<Transform>(), store.ChangedEntitiesOf<PreviousTransform>()})
				written.insert(written.end(), rows.begin(), rows.end());
			if (written.size() * 8 <= store.CountMatching<PreviousTransform>() + 64) return true;
			written.clear();
			return false;
		}
	}

	void CapturePreviousTransforms(ecs::Store &store) {
		// **Takes `parallel::Jobs::DEFAULT_GRAIN`, and nobody has checked whether
		// it should.** That is a dispatch floor of 32,768 rows. This note exists
		// because the neighbouring loops stopped taking the default and this one
		// has no reading to move on, which is a different thing from agreeing
		// with it.
		//
		// The case for a smaller grain: a row here is a whole `core::CFrame`,
		// the same 28 bytes `physics::IntegrateMotion` carries, and
		// `physics/Integrate.hpp` measures that body's crossover at 8,000 rows
		// against a grain of 1024.
		//
		// The case against: the resemblance stops at the bytes. That body does a
		// quaternion product, a normalise and a reciprocal square root; this one
		// does a 28-byte copy and no arithmetic whatsoever, which is the shape
		// `DEFAULT_GRAIN` *was* calibrated for. `parallel/AGENTS.md` records that
		// the bandwidth-bound case tops out near 1.3x however many threads it is
		// handed, and the three-float-add body it measured that on crosses near
		// 262,144 rows. A straight column copy may well cross there too, in which
		// case a grain of 1024 would dispatch this thirty times too early.
		//
		// **So it keeps the default until somebody measures it.** A guessed
		// constant under a confident comment is worse than a default under an
		// honest one. `engine.ecs.bench.iteration` is where the answer comes
		// from: this body, laddered either side of 8192 and again either side of
		// 262,144, with a grain small enough to force the handover at both.
		CapturePreviousLimbs(store);
		static thread_local std::vector<ecs::Entity> written;
		const bool known = ListWrittenPlacements(store, written);
		// Bodies are moved by the solver through walks that nobody counts, so they are
		// copied in every tick. What else stands has been copied after its last move.
		auto bodies = store.Query<PreviousTransform, const Transform>().Without<CharacterLimb>();
		if (known) bodies = std::move(bodies).With<Motion>();
		size_t looked = 0, moved = 0;
		if (core::DeltaProfile::IsEnabled())
			bodies.Each([&](ecs::Entity, const PreviousTransform &previous, const Transform &transform) {
				++looked;
				moved += SameFrame(previous.Frame, transform.Frame) ? 0 : 1;
			});
		bodies.EachParallel(
			[](ecs::Entity, PreviousTransform &previous, const Transform &transform) {
				previous.Frame = transform.Frame;
			}
		);
		for (const ecs::Entity entity : written) {
			if (!store.Alive(entity) || store.Has<CharacterLimb>(entity)) continue;
			const Transform *transform = store.Get<Transform>(entity);
			const PreviousTransform *previous = store.Get<PreviousTransform>(entity);
			if (transform == nullptr || previous == nullptr) continue;
			++looked;
			if (SameFrame(previous->Frame, transform->Frame)) continue;
			++moved;
			store.GetUnobserved<PreviousTransform>(entity)->Frame = transform->Frame;
		}
		if (looked != 0) ENGINE_DELTA_ROWS("scene.previous.capture", looked, moved);
	}

	size_t SnapPortalTransit(ecs::Store &store) {
		// **Gathered and then written, because writing adds a column.** A body
		// crossing for the first time has no `PortalTransitSeen` row, and adding
		// one is a structural change to the archetype the walk is standing on.
		// Every other pass in this engine that touches storage from inside an
		// iteration does the same two-phase thing.
		static thread_local std::vector<std::pair<ecs::Entity, uint32_t>> snapped;
		snapped.clear();

		store.Each<const PreviousTransform, const PortalTransit>(
			[&](ecs::Entity entity, const PreviousTransform &, const PortalTransit &went) {
				const PortalTransitSeen *seen = store.Get<PortalTransitSeen>(entity);
				if (seen != nullptr && seen->Serial == went.Serial) return;
				if (store.Has<Transform>(entity)) snapped.emplace_back(entity, went.Serial);
			}
		);
		for (const auto &[entity, serial] : snapped)
			store.GetUnobserved<PreviousTransform>(entity)->Frame = store.Get<Transform>(entity)->Frame;

		// **And every limb hanging off a snapped root.** A limb keeps its own
		// previous frame from the room the root left, and `PoseCharacters` puts
		// it on the far side, so without this the body is drawn whole at the new
		// position while its limbs streak across the gap. Placed from the root
		// rather than copied from the limb's own `Transform`, which may not have
		// been posed yet this frame.
		if (!snapped.empty()) {
			store.Each<const CharacterLimb, PreviousTransform>(
				[&](ecs::Entity, const CharacterLimb &limb, PreviousTransform &previous) {
					for (const auto &[entity, serial] : snapped) {
						if (entity != limb.Root) continue;
						if (const Transform *root = store.Get<Transform>(entity))
							previous.Frame = root->Frame * CharacterLimbFrame(store, limb);
						return;
					}
				}
			);
		}

		for (const auto &[entity, serial] : snapped) {
			store.Set(entity, PortalTransitSeen{serial});
		}

		return snapped.size();
	}

	namespace {
		thread_local bool PlacesForPicture = false;
	}

	PlacingForPicture::PlacingForPicture() : Outer(PlacesForPicture) {
		PlacesForPicture = true;
	}

	PlacingForPicture::~PlacingForPicture() {
		PlacesForPicture = Outer;
	}

	bool PlacingForPicture::Open() {
		return PlacesForPicture;
	}

	PictureAtTick::PictureAtTick(ecs::Store &store)
		: World(store), FrameDelta(store.Time().FrameDelta), Alpha(store.Time().Alpha) {
		World.SetFrame(FrameDelta, 1.0f);
	}

	PictureAtTick::~PictureAtTick() {
		World.SetFrame(FrameDelta, Alpha);
	}
}
