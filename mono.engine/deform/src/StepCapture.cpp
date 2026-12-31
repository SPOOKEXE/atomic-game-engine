// See `engine/deform/StepCapture.hpp`.

#include "StepCapture.hpp"

#include <engine/deform/StepCapture.hpp>
#include <engine/ecs/Store.hpp>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <type_traits>

namespace engine::deform {

	namespace {
		// Names every field of a step once, for writing and reading alike:
		// `archive(value)` moves one value either way.
		template <typename Archive, typename Value> void Fields(Archive &archive, Value &value) {
			using Plain = std::remove_cvref_t<Value>;
			if constexpr (std::is_same_v<Plain, Link>) {
				archive(value.A, value.B, value.Rest, value.Compliance, value.Kind, value.Torn);
			} else if constexpr (std::is_same_v<Plain, LinkCap>) {
				archive(value.Knee, value.Compliance);
			} else if constexpr (std::is_same_v<Plain, Anchor>) {
				archive(value.Particle, value.Target, value.Strength, value.From);
			} else if constexpr (std::is_same_v<Plain, Volume>) {
				archive(value.Particles, value.Rest, value.Compliance);
			} else if constexpr (std::is_same_v<Plain, VolumeGroup>) {
				archive(value.Tets, value.Rest, value.Compliance);
			} else if constexpr (std::is_same_v<Plain, Cluster>) {
				archive(
					value.Members,
					value.Shape,
					value.Share,
					value.Rotate,
					value.Squash,
					value.Rotation,
					value.Fitted
				);
			} else if constexpr (std::is_same_v<Plain, Collider>) {
				archive(
					value.Shape, value.Frame, value.Size, value.From, value.Mass, value.Turns, value.Friction
				);
				// Read after `Mass`, so a shape nothing pushes keeps its bytes.
				if (value.Mass > 0.0f) archive(value.Carried);
				if (value.Carried) archive(value.Gained, value.MeetsHeld, value.Bounce);
				// Read after `Bounce`, so a carried shape with no loss keeps its
				// bytes as well.
				if (value.Bounce >= 0.0f) archive(value.Approach, value.Leaving);
			} else if constexpr (std::is_same_v<Plain, Settings>) {
				archive(value.Gravity, value.Wind, value.WindDrag, value.Damping, value.Substeps);
				archive(
					value.Iterations, value.Thickness, value.Friction, value.TearStretch, value.TearLattice
				);
				archive(value.SelfCollision, value.EdgeCollision, value.SweepLimit, value.StretchLimit);
				archive(value.MaxSpeed, value.PullFirst, value.Solver);
			} else {
				archive(value.Positions, value.Previous, value.InverseMasses, value.RestPositions);
				archive(value.Links, value.Faces, value.Tethers, value.Anchors, value.Volumes);
				archive(value.VolumeGroups, value.Clusters, value.Accelerations, value.Collides);
			}
		}

		// Whether a value's bytes are all its own: no padding between fields.
		template <typename Value>
		constexpr bool IsRaw =
			std::is_arithmetic_v<Value> || std::is_enum_v<Value> || std::is_same_v<Value, Vector3> ||
			std::is_same_v<Value, CFrame> || std::is_same_v<Value, glm::quat> || std::is_array_v<Value> ||
			std::is_same_v<Value, std::array<uint32_t, 3>> || std::is_same_v<Value, std::array<uint32_t, 4>>;
		static_assert(sizeof(Vector3) == 12 && sizeof(CFrame) == 28 && sizeof(glm::quat) == 16);

		class StepWriter {
		  public:
			explicit StepWriter(const std::filesystem::path &path) : File(path, std::ios::binary) {}

			template <typename... Values> void operator()(const Values &...values) {
				(Write(values), ...);
			}

		  private:
			template <typename Value> void Write(const Value &value) {
				if constexpr (IsRaw<Value>)
					File.write(reinterpret_cast<const char *>(&value), sizeof(value));
				else
					Fields(*this, value);
			}
			template <typename Value> void Write(const std::vector<Value> &values) {
				Write(uint64_t(values.size()));
				for (const Value &value : values)
					Write(value);
			}
			template <typename Value> void Write(const std::optional<Value> &value) {
				Write(value.has_value());
				if (value) Write(*value);
			}

			std::ofstream File;
		};

		class StepReader {
		  public:
			explicit StepReader(const std::filesystem::path &path) : File(path, std::ios::binary) {}

			template <typename... Values> void operator()(Values &...values) {
				(Read(values), ...);
			}
			bool Whole() const {
				return bool(File);
			}
			// Whether the file goes on past what was read. A peek at the end
			// sets eof, and one more would fail the file, so it is not tried.
			bool More() {
				return File && !File.eof() && File.peek() != std::char_traits<char>::eof();
			}

		  private:
			template <typename Value> void Read(Value &value) {
				if constexpr (IsRaw<Value>)
					File.read(reinterpret_cast<char *>(&value), sizeof(value));
				else
					Fields(*this, value);
			}
			template <typename Value> void Read(std::vector<Value> &values) {
				uint64_t count = 0;
				Read(count);
				values.clear();
				// One at a time, so a file cut short cannot ask for its count.
				for (uint64_t k = 0; k < count && File; ++k)
					Read(values.emplace_back());
			}
			template <typename Value> void Read(std::optional<Value> &value) {
				bool held = false;
				Read(held);
				if (held) Read(value.emplace());
			}

			std::ifstream File;
		};
	}

	void CopyInputs(const ParticleSystem &from, ParticleSystem &to) {
		to.Positions = from.Positions;
		to.Previous = from.Previous;
		to.InverseMasses = from.InverseMasses;
		to.RestPositions = from.RestPositions;
		to.Links = from.Links;
		to.Faces = from.Faces;
		to.Tethers = from.Tethers;
		to.Anchors = from.Anchors;
		to.Volumes = from.Volumes;
		to.VolumeGroups = from.VolumeGroups;
		to.Clusters = from.Clusters;
		to.Accelerations = from.Accelerations;
		to.Collides = from.Collides;
		to.LinkDampings = from.LinkDampings;
		to.LinkCaps = from.LinkCaps;
		to.Dropped = from.Dropped;
		to.SleepAfter = from.SleepAfter;
		to.Asleep = from.Asleep;
		to.StillFor = from.StillFor;
		to.SleptUnder = from.SleptUnder;
		to.SleepPieces = from.SleepPieces;
		to.SleepShapes = from.SleepShapes;
		to.SleepBoxes = from.SleepBoxes;
		to.Pieces = from.Pieces;
		to.PieceCount = from.PieceCount;
		to.PieceLinks = from.PieceLinks;
	}

	std::vector<StepInput> ReadSteps(const std::filesystem::path &directory) {
		std::vector<std::filesystem::path> paths;
		std::error_code missing;
		for (const auto &entry : std::filesystem::directory_iterator(directory, missing))
			if (entry.path().extension() == ".step") paths.push_back(entry.path());
		std::sort(paths.begin(), paths.end());
		std::vector<StepInput> steps;
		for (const std::filesystem::path &path : paths) {
			StepInput input;
			input.Name = path.stem().string();
			StepReader read(path);
			read(input.Delta, input.Solve, input.Colliders, input.System);
			// Last and only when set, so a step without them keeps its bytes:
			// the dampings, then the dropped particles, then the caps, then
			// the still times and the sleepers (cloth-pieces.md PS13), then a
			// soft body's room to stretch.
			if (read.More()) read(input.System.LinkDampings);
			if (read.More()) read(input.System.Dropped);
			if (read.More()) read(input.System.LinkCaps);
			if (read.More()) {
				ParticleSystem &system = input.System;
				read(system.SleepAfter, system.StillFor, system.Asleep, system.SleptUnder);
				read(system.SleepPieces, system.SleepShapes, system.SleepBoxes);
			}
			if (read.More()) read(input.Solve.StretchRoom);
			// Pieces are not archived: a cloth's are found again from its
			// links, so a replayed tear finds them as the step did.
			if (input.Solve.TearLattice) input.System.FindPieces();
			if (read.Whole()) steps.push_back(std::move(input));
		}
		return steps;
	}

#if ENGINE_TEST_HOOKS
	namespace {
		std::filesystem::path &CaptureDirectory() {
			static std::filesystem::path directory;
			return directory;
		}
	}

	void CaptureSteps(const std::filesystem::path &directory, int every) {
		std::filesystem::create_directories(directory);
		CaptureDirectory() = directory;
		detail::CaptureHook.Arm(std::max(every, 1));
	}
#endif
}

namespace engine::deform::detail {
#if ENGINE_TEST_HOOKS
	void WriteStep(
		const ecs::Store &store,
		ecs::Entity owner,
		const ParticleSystem &system,
		const Settings &settings,
		std::span<const Collider> colliders,
		float dt
	) {
		const uint64_t tick = store.Time().Tick;
		if (tick == 0 || tick % uint64_t(CaptureHook.Value()) != 0) return;
		std::string place = std::to_string(tick);
		place.insert(0, 6 - std::min<size_t>(place.size(), 6), '0');
		std::string name(store.InstanceNameOf(owner).Text());
		std::replace(name.begin(), name.end(), '/', '_');
		// The entity too: names are not unique, and two must not share a file.
		StepWriter write(
			CaptureDirectory() / (name + "." + std::to_string(owner.Id) + "." + place + ".step")
		);
		write(dt, settings, std::vector<Collider>(colliders.begin(), colliders.end()), system);
		// Sleep is written only when a particle sleeps or may fall asleep in
		// this step: read without it, the still times start at 0 and nothing
		// sleeps in the step, as nothing did when it was captured.
		const bool roomy = settings.StretchRoom > 0.0f;
		const bool slept = roomy || !system.Asleep.empty() ||
						   (system.SleepAfter > 0.0f &&
							std::any_of(system.StillFor.begin(), system.StillFor.end(), [&](float still) {
								return still + dt >= system.SleepAfter;
							}));
		const bool capped = slept || !system.LinkCaps.empty(), dropped = capped || !system.Dropped.empty();
		if (dropped || !system.LinkDampings.empty()) write(system.LinkDampings);
		if (dropped) write(system.Dropped);
		if (capped) write(system.LinkCaps);
		if (slept) {
			write(system.SleepAfter, system.StillFor, system.Asleep, system.SleptUnder);
			write(system.SleepPieces, system.SleepShapes, system.SleepBoxes);
		}
		if (roomy) write(settings.StretchRoom);
	}
#else
	void WriteStep(
		const ecs::Store &,
		ecs::Entity,
		const ParticleSystem &,
		const Settings &,
		std::span<const Collider>,
		float
	) {}
#endif
}
