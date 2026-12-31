#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <algorithm>
#include <bit>
#include <client/Compositor.hpp>
#include <cstring>
#include <utility>

namespace client {

	namespace {
		// A view frame is a camera and then an instance array.
		//
		// Copied as object representations, which is legal here and nowhere
		// near a wire: both ends of this channel are this process, and
		// `ViewChannel`'s payload is opaque bytes precisely so that the two
		// ends can agree on a layout the layer between them never learns. The
		// instances are `scene::DrawInstance` now, which is the `shared` type a
		// host of any tier can write - but a view crossing a *process* boundary
		// still needs a real encoding rather than this memcpy, because the
		// `core::Name`s inside a draw instance are process-local ids.
		struct alignas(alignof(engine::scene::DrawInstance)) Prefix {
			engine::core::CFrame Frame;
			engine::scene::Camera Camera;
			uint32_t Instances = 0;
			uint32_t Joints = 0;
			uint64_t Rows = 0;
			engine::render::WrittenRows Written{};
		};

		// The rows and joints sit right after the prefix, aligned, so a
		// composed view with a single source can be drawn from the slot itself.
		static_assert(sizeof(Prefix) % alignof(engine::scene::DrawInstance) == 0);
		static_assert(sizeof(engine::scene::DrawInstance) % alignof(engine::core::CFrame) == 0);
		static_assert(alignof(engine::scene::DrawInstance) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__);

		// Rows copied per batch in `Publish`, small enough that a batch is
		// still in cache when its rows are stamped.
		constexpr size_t STAMP_BATCH = 64;

		// Rows per job when `Publish` spreads a large list over the pool. The
		// copy is memory bound, so more threads means more loads in flight.
		constexpr size_t PUBLISH_GRAIN = 2048;

		size_t PayloadFor(size_t instances, size_t joints = 0) {
			return sizeof(Prefix) + instances * sizeof(engine::scene::DrawInstance) +
				   joints * sizeof(engine::core::CFrame);
		}

		// How much a channel grows by when a world outgrows it.
		//
		// **A step rather than the exact size**, because reserving precisely
		// what this frame needed would allocate again on the next frame that
		// added one instance - which is the per-frame allocation the channel
		// was reserved up front to avoid. 512 is chosen rather than measured:
		// large enough that a world settling at some size stops growing within
		// a handful of frames, small enough that overshooting costs a fraction
		// of a megabyte.
		constexpr size_t GROWTH_INSTANCES = 512;

		// Rounds an instance count up to the next growth step.
		size_t GrownTo(size_t instances) {
			return ((instances / GROWTH_INSTANCES) + 1) * GROWTH_INSTANCES;
		}
	}

	void Compositor::Track(engine::world::WorldId id, engine::core::Name world, size_t maximumInstances) {
		if (Find(id) != nullptr) {
			return;
		}

		Slot slot;
		slot.State.Id = id;
		slot.State.World = world;
		slot.Channel = std::make_unique<engine::world::ViewChannel>(PayloadFor(maximumInstances));

		Slots.push_back(std::move(slot));
		States.emplace_back(Slots.back().State);
	}

	bool Compositor::Untrack(engine::world::WorldId id) {
		// The drawn rows may live in the slot about to go, and they stay
		// readable until the next `Compose`, so they are copied out first.
		if (Find(id) != nullptr && Drawn.data() != Combined.data()) {
			Combined.assign(Drawn.begin(), Drawn.end());
			CombinedJoints.assign(DrawnJoints.begin(), DrawnJoints.end());
			Drawn = Combined;
			DrawnJoints = CombinedJoints;
		}
		const auto removed = std::erase_if(Slots, [id](const Slot &slot) { return slot.State.Id == id; });
		if (removed == 0) return false;
		std::erase_if(States, [id](const ViewState &state) { return state.Id == id; });
		return true;
	}

	Compositor::Slot *Compositor::Find(engine::world::WorldId id) {
		const auto found = std::find_if(Slots.begin(), Slots.end(), [id](const Slot &slot) {
			return slot.State.Id.Index == id.Index;
		});
		return found == Slots.end() ? nullptr : &*found;
	}

	// Raises a channel's ceiling when a list outgrows it, and returns the
	// payload size the list needs.
	size_t Compositor::Fit(Slot &slot, size_t instances, size_t joints) {
		const size_t bytes = PayloadFor(instances, joints);
		if (bytes > slot.Channel->MaximumPayload()) {
			// **Grown rather than refused.** The size passed to `Track` is a
			// starting guess - on the client it is `--entities`, which is the
			// demo scene's cube count and says nothing about what a script
			// builds. A world that outgrew it used to stop being drawn
			// entirely, which reads as a rendering bug and is not one: the
			// draw list was fine and there was nowhere to put it.
			//
			// Truncating was never the alternative. Half a draw list is a
			// frame with holes in it, and a hole looks like a bug in whatever
			// was supposed to fill it.
			const size_t grown = GrownTo(instances);
			const size_t grownBytes = std::max(bytes, PayloadFor(grown, joints));
			slot.Channel->Reserve(grownBytes);

			// Info rather than a warning, and once per growth rather than once
			// per frame: a world finding its size is ordinary. A line that
			// keeps appearing is a draw list growing without bound, which is
			// the thing actually worth seeing.
			ENGINE_INFO(
				"view '{}': grown to {} instances ({} instance(s) published)",
				slot.State.World.Text(),
				grown,
				instances
			);
		}

		return bytes;
	}

	bool Compositor::Publish(
		engine::world::WorldId id,
		const engine::core::CFrame &frame,
		const engine::scene::Camera &camera,
		std::span<const engine::scene::DrawInstance> list,
		uint64_t tick,
		float alpha,
		std::span<const engine::core::CFrame> joints,
		uint64_t rows,
		const engine::render::WrittenRows *written
	) {
		ENGINE_PROFILE_CAT("Compositor::Publish", engine::core::ProfileCategory::Render);
		Slot *slot = Find(id);
		if (slot == nullptr) {
			return false;
		}
		if (!HeldRows(id, rows, list.size(), joints.size()).empty())
			return RepeatRows(id, frame, camera, tick, alpha);

		const size_t bytes = Fit(*slot, list.size(), joints.size());
		ENGINE_DELTA("client.worlds.rows.publish");
		Prefix prefix;
		prefix.Frame = frame;
		prefix.Camera = camera;
		prefix.Instances = static_cast<uint32_t>(list.size());
		prefix.Joints = static_cast<uint32_t>(joints.size());
		prefix.Rows = rows;
		if (written != nullptr) prefix.Written = *written;

		engine::world::ViewHeader header;
		header.World = slot->State.World;
		header.SourceTick = tick;
		header.Alpha = alpha;
		header.Camera = frame;
		header.PayloadBytes = static_cast<uint32_t>(bytes);

		// Written straight into the channel's free slot, and stamped there:
		// every row gets this world as its source when it names none, and a
		// skin range past the joints is dropped. Doing it here, while each
		// batch is in cache, is what lets `Compose` draw a lone view from the
		// slot without copying it again.
		const engine::core::Name world = slot->State.World;
		return slot->Channel->PublishInPlace(header, bytes, [&](std::span<std::byte> out) {
			Keep(*slot, out, rows, list.size(), joints.size());
			// Nothing says which of the slots this is, so none is known any more.
			for (Slot::Standing &standing : slot->Stand)
				standing.Missed.From = 0;
			std::memcpy(out.data(), &prefix, sizeof(Prefix));
			auto *rowsOut = reinterpret_cast<engine::scene::DrawInstance *>(out.data() + sizeof(Prefix));
			engine::parallel::Jobs::For(list.size(), PUBLISH_GRAIN, [&](size_t begin, size_t end) {
				for (size_t first = begin; first < end; first += STAMP_BATCH) {
					const size_t count = std::min(STAMP_BATCH, end - first);
					std::memcpy(
						rowsOut + first, list.data() + first, count * sizeof(engine::scene::DrawInstance)
					);
					for (size_t at = first; at < first + count; at++) {
						engine::scene::DrawInstance &row = rowsOut[at];
						if (!row.SourceWorld.IsValid()) row.SourceWorld = world;
						if (row.SkinCount != 0 &&
							static_cast<uint64_t>(row.SkinFirst) + row.SkinCount > joints.size()) {
							row.SkinFirst = 0;
							row.SkinCount = 0;
						}
					}
				}
			});
			if (!joints.empty()) {
				std::memcpy(
					out.data() + sizeof(Prefix) + list.size_bytes(), joints.data(), joints.size_bytes()
				);
			}
		});
	}

	std::span<engine::scene::DrawInstance>
	Compositor::OpenRows(engine::world::WorldId id, size_t rows, size_t joints) {
		Slot *slot = Find(id);
		if (slot == nullptr) return {};
		slot->Opened = slot->Channel->Open(Fit(*slot, rows, joints));
		if (slot->Opened.empty()) return {};
		slot->OpenedRows = rows;
		slot->OpenedJoints = joints;
		// Whoever opened the slot may write to it and never close it.
		Slot::Standing &standing = slot->Stand[slot->Channel->OpenedSlot()];
		slot->OpenedMissed = standing.Missed;
		slot->OpenedMissed.Had = static_cast<uint32_t>(standing.Rows);
		if (standing.Joints != joints) slot->OpenedMissed.From = 0;
		standing.Missed.From = 0;
		return {reinterpret_cast<engine::scene::DrawInstance *>(slot->Opened.data() + sizeof(Prefix)), rows};
	}

	const engine::render::WrittenRows *Compositor::MissedRows(engine::world::WorldId id) const {
		const auto found = std::find_if(Slots.begin(), Slots.end(), [id](const Slot &slot) {
			return slot.State.Id.Index == id.Index;
		});
		if (found == Slots.end() || found->Opened.empty() || found->OpenedMissed.From == 0) return nullptr;
		return &found->OpenedMissed;
	}

	bool Compositor::CloseRows(
		engine::world::WorldId id,
		const engine::core::CFrame &frame,
		const engine::scene::Camera &camera,
		uint64_t tick,
		float alpha,
		std::span<const engine::core::CFrame> joints,
		uint64_t rows,
		const engine::render::WrittenRows *written
	) {
		ENGINE_PROFILE_CAT("Compositor::CloseRows", engine::core::ProfileCategory::Render);
		Slot *slot = Find(id);
		if (slot == nullptr || slot->Opened.empty()) return false;
		const std::span<std::byte> out = std::exchange(slot->Opened, {});
		const uint32_t closed = slot->Channel->OpenedSlot();
		if (written != nullptr && !written->TellsPlaces(rows)) written = nullptr;
		for (uint32_t index = 0; index < slot->Stand.size(); index++) {
			Slot::Standing &standing = slot->Stand[index];
			if (index != closed) {
				if (standing.Missed.From != 0) standing.Missed.Follow(written);
				continue;
			}
			standing.Missed = {};
			standing.Missed.From = standing.Missed.To = rows;
			standing.Rows = slot->OpenedRows;
			standing.Joints = slot->OpenedJoints;
		}
		// The slot has room for the joints `OpenRows` was told of and no more.
		joints = joints.first(std::min(joints.size(), slot->OpenedJoints));

		Prefix prefix;
		prefix.Frame = frame;
		prefix.Camera = camera;
		prefix.Instances = static_cast<uint32_t>(slot->OpenedRows);
		prefix.Joints = static_cast<uint32_t>(joints.size());
		prefix.Rows = rows;
		if (written != nullptr) prefix.Written = *written;
		std::memcpy(out.data(), &prefix, sizeof(Prefix));
		Keep(*slot, out, rows, slot->OpenedRows, joints.size());
		if (!joints.empty()) {
			std::memcpy(
				out.data() + sizeof(Prefix) + slot->OpenedRows * sizeof(engine::scene::DrawInstance),
				joints.data(),
				joints.size_bytes()
			);
		}

		engine::world::ViewHeader header;
		header.World = slot->State.World;
		header.SourceTick = tick;
		header.Alpha = alpha;
		header.Camera = frame;
		return slot->Channel->Close(header);
	}

	void
	Compositor::Keep(Slot &slot, std::span<std::byte> payload, uint64_t rows, size_t count, size_t joints) {
		slot.Last = {reinterpret_cast<engine::scene::DrawInstance *>(payload.data() + sizeof(Prefix)), count};
		slot.LastRevision = rows;
		slot.LastJoints = joints;
		slot.Again.reset();
	}

	std::span<engine::scene::DrawInstance>
	Compositor::HeldRows(engine::world::WorldId id, uint64_t rows, size_t count, size_t joints) {
		const Slot *slot = Find(id);
		if (slot == nullptr || rows == 0 || slot->LastRevision != rows || slot->Last.size() != count ||
			slot->LastJoints != joints)
			return {};
		return slot->Last;
	}

	bool Compositor::RepeatRows(
		engine::world::WorldId id,
		const engine::core::CFrame &frame,
		const engine::scene::Camera &camera,
		uint64_t tick,
		float alpha
	) {
		Slot *slot = Find(id);
		if (slot == nullptr || slot->Last.data() == nullptr) return false;
		slot->Again = Slot::Repeat{.Frame = frame, .Camera = camera, .Tick = tick, .Alpha = alpha};
		return true;
	}

	engine::core::Name Compositor::WorldOf(engine::world::WorldId id) const {
		const auto found = std::find_if(Slots.begin(), Slots.end(), [id](const Slot &slot) {
			return slot.State.Id.Index == id.Index;
		});
		return found == Slots.end() ? engine::core::Name{} : found->State.World;
	}

	void Compositor::Compose(float spacing, engine::world::WorldId selected) {
		ENGINE_PROFILE_CAT("Compositor::Compose", engine::core::ProfileCategory::Render);

		// Composing is a pure function of each channel's rows and the layout
		// below, so the combined revision folds exactly those inputs.
		uint64_t revision = engine::scene::MixSignature(1, selected.Index);
		revision = engine::scene::MixSignature(revision, std::bit_cast<uint32_t>(spacing));
		bool revised = true;
		// The same number for the list as it was before the last view's rows were written.
		uint64_t earlier = revision;
		DrawnWritten = {};
		if (selected.IsValid()) {
			spacing = 0;
			ViewFrame = {};
			ViewCamera = {};
		}

		// The views that contribute rows this frame, in slot order.
		Parts.clear();
		size_t totalInstances = 0;
		size_t totalJoints = 0;
		for (size_t index = 0; index < Slots.size(); index++) {
			Slot &slot = Slots[index];

			engine::world::ViewHeader header;
			if (slot.Channel->Borrow(header, slot.Payload)) {
				slot.State.Header = header;
				slot.State.Fresh = true;
				slot.State.Stale = 0;
			} else if (slot.Again && !slot.Again->Told) {
				slot.State.Fresh = true;
				slot.State.Stale = 0;
			} else {
				// The last frame is kept and redrawn. A world flickering out of
				// existence for one frame is worse than a world one frame
				// behind, and a compositor running faster than its producers is
				// the normal case rather than a fault.
				slot.State.Fresh = false;
				slot.State.Stale++;
			}
			if (slot.Again) {
				slot.Again->Told = true;
				slot.State.Header.SourceTick = slot.Again->Tick;
				slot.State.Header.Alpha = slot.Again->Alpha;
				slot.State.Header.Camera = slot.Again->Frame;
			}

			if (slot.Payload.size() < sizeof(Prefix)) {
				slot.State.Instances = 0;
				continue;
			}

			Prefix prefix;
			std::memcpy(&prefix, slot.Payload.data(), sizeof(Prefix));
			if (slot.Again) {
				prefix.Frame = slot.Again->Frame;
				prefix.Camera = slot.Again->Camera;
			}

			// Trusted only as far as the buffer goes. The producer is this
			// process, but a count read back out of a buffer is still a count
			// that decides how far a memcpy runs.
			const size_t availableInstances =
				(slot.Payload.size() - sizeof(Prefix)) / sizeof(engine::scene::DrawInstance);
			const size_t count = std::min<size_t>(prefix.Instances, availableInstances);
			const size_t instanceBytes = count * sizeof(engine::scene::DrawInstance);
			const size_t remaining = slot.Payload.size() - sizeof(Prefix) - instanceBytes;
			const size_t jointCount =
				std::min<size_t>(prefix.Joints, remaining / sizeof(engine::core::CFrame));
			slot.State.Instances = count;
			if (selected.IsValid() && slot.State.Id != selected) continue;

			if (index == 0 || selected.IsValid()) {
				ViewFrame = prefix.Frame;
				ViewCamera = prefix.Camera;
			}

			revised = revised && prefix.Rows != 0;
			const auto folded = [&](uint64_t before, uint64_t published, size_t rowCount) {
				for (const uint64_t part :
					 {published,
					  uint64_t(index),
					  uint64_t(slot.State.World.Id()),
					  uint64_t(rowCount),
					  uint64_t(jointCount)})
					before = engine::scene::MixSignature(before, part);
				return before;
			};
			// Only a view that is drawn alone keeps its rows' places.
			if (Parts.empty() && prefix.Written.TellsPlaces(prefix.Rows)) DrawnWritten = prefix.Written;
			earlier = folded(revision, prefix.Written.From, prefix.Written.RowsBefore(count));
			revision = folded(revision, prefix.Rows, count);

			// `Publish` already stamped each row's source world and dropped
			// skin ranges past its joints, so the slot's rows are drawable as
			// they stand.
			const auto *rows =
				reinterpret_cast<const engine::scene::DrawInstance *>(slot.Payload.data() + sizeof(Prefix));
			const auto *joints = reinterpret_cast<const engine::core::CFrame *>(
				slot.Payload.data() + sizeof(Prefix) + instanceBytes
			);
			Parts.push_back({index, std::span(rows, count), std::span(joints, jointCount)});
			totalInstances += count;
			totalJoints += jointCount;
		}

		// **One view is drawn from its channel slot**, which the slot keeps
		// valid until the next `Compose`. Only rows that must move or be
		// renumbered need a combined copy: a view after the first is shifted
		// by the spacing, and its skin ranges follow the earlier views' joints.
		if (Parts.size() == 1 && (Parts[0].Index == 0 || spacing == 0.0f)) {
			Drawn = Parts[0].Rows;
			DrawnJoints = Parts[0].Joints;
		} else {
			// Sized once, so a steady list neither reallocates nor
			// value-initialises rows it is about to overwrite.
			ENGINE_DELTA("client.worlds.rows.combine");
			Combined.resize(totalInstances);
			CombinedJoints.resize(totalJoints);
			size_t before = 0;
			size_t jointBefore = 0;
			for (const Part &part : Parts) {
				if (!part.Rows.empty()) {
					std::memcpy(Combined.data() + before, part.Rows.data(), part.Rows.size_bytes());
				}
				if (!part.Joints.empty()) {
					std::memcpy(
						CombinedJoints.data() + jointBefore, part.Joints.data(), part.Joints.size_bytes()
					);
				}
				// Placed, because two worlds' coordinates do not mean the same
				// thing - nothing says they should, and overlaying them would
				// draw two scenes inside each other and call it one.
				const float offset =
					part.Index > 0 && spacing != 0.0f ? spacing * static_cast<float>(part.Index) : 0.0f;
				if (offset != 0.0f || jointBefore != 0) {
					for (size_t at = before; at < before + part.Rows.size(); at++) {
						Combined[at].Frame.Position.X += offset;
						if (Combined[at].SkinCount != 0)
							Combined[at].SkinFirst += static_cast<uint32_t>(jointBefore);
					}
				}
				before += part.Rows.size();
				jointBefore += part.Joints.size();
			}
			Drawn = Combined;
			DrawnJoints = CombinedJoints;
		}

		// Framed so the whole row is visible rather than only the first world.
		// A compositor with one camera and several worlds has to choose, and
		// showing something beats showing the first world and a black gap.
		if (Slots.size() > 1 && spacing != 0.0f) {
			const float span = spacing * static_cast<float>(Slots.size() - 1);
			ViewFrame.Position.X += span * 0.5f;
			ViewFrame.Position.Z += span * 0.5f;
		}

		for (size_t index = 0; index < Slots.size(); index++) {
			States[index] = Slots[index].State;
		}
		CombinedRevision = revised ? (revision | 1) : 0;
		if (DrawnWritten.From != 0 && Parts.size() == 1 && CombinedRevision != 0) {
			DrawnWritten.From = earlier | 1;
			DrawnWritten.To = CombinedRevision;
		} else
			DrawnWritten = {};
	}

	uint64_t Compositor::Dropped() const {
		uint64_t dropped = 0;
		for (const Slot &slot : Slots) {
			dropped += slot.Channel->Dropped();
		}
		return dropped;
	}

	uint64_t Compositor::Growths() const {
		uint64_t growths = 0;
		for (const Slot &slot : Slots) {
			growths += slot.Channel->Growths();
		}
		return growths;
	}

	size_t Compositor::StaleViews() const {
		size_t stale = 0;
		for (const Slot &slot : Slots) {
			if (!slot.State.Fresh) {
				stale++;
			}
		}
		return stale;
	}
}
