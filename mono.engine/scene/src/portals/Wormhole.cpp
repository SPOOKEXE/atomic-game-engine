// See `engine/scene/portals/Wormhole.hpp`.

#include "../PropertyTags.hpp"
#include "../deform/EnumField.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/wormhole/Shape.hpp>
#include <engine/wormhole/Traverse.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

namespace engine::scene {

	namespace {

		const core::Name &WormholeShapeEnum() {
			static const core::Name name("WormholeShape");
			return name;
		}

		// The largest authored length, matching Depth's bound. The library caps
		// lengths at 10 km anyway; refusing here tells the script.
		constexpr float MAXIMUM_SIZE = 100000.0f;

		constexpr std::array<std::string_view, 6> SHAPE_NAMES{
			"Sphere", "Disc", "Box", "Prism", "Torus", "Cylinder"
		};

		bool FiniteFrame(const core::CFrame &frame) {
			for (const float value :
				 {frame.Position.X,
				  frame.Position.Y,
				  frame.Position.Z,
				  frame.QuaternionX,
				  frame.QuaternionY,
				  frame.QuaternionZ,
				  frame.QuaternionW}) {
				if (!std::isfinite(value)) return false;
			}
			const float norm = frame.QuaternionX * frame.QuaternionX + frame.QuaternionY * frame.QuaternionY +
							   frame.QuaternionZ * frame.QuaternionZ + frame.QuaternionW * frame.QuaternionW;
			return norm > 0.5f && norm < 1.5f;
		}

		// Whether the authored numbers describe a surface the march can walk.
		bool Valid(const Wormhole &mouth) {
			for (const float value :
				 {mouth.Size.X,
				  mouth.Size.Y,
				  mouth.Size.Z,
				  mouth.Depth,
				  mouth.Squash,
				  mouth.Softness,
				  mouth.LensRadius}) {
				if (!std::isfinite(value) || value < 0.0f) return false;
			}
			return mouth.Squash > 0.0f && static_cast<size_t>(mouth.Shape) < SHAPE_NAMES.size();
		}

		void WriteWormholes(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *mouths = static_cast<const Wormhole *>(source);
			for (size_t index = 0; index < count; ++index) {
				const Wormhole &mouth = mouths[index];
				writer.WriteUInt64(mouth.Destination.Id);
				writer.WriteName(mouth.DestinationWorld);
				writer.WriteFloat(mouth.Size.X);
				writer.WriteFloat(mouth.Size.Y);
				writer.WriteFloat(mouth.Size.Z);
				writer.WriteFloat(mouth.Depth);
				writer.WriteFloat(mouth.Squash);
				writer.WriteFloat(mouth.Softness);
				writer.WriteFloat(mouth.LensRadius);
				writer.WriteUInt8(static_cast<uint8_t>(mouth.Shape));
				writer.WriteBool(mouth.Enabled);
			}
		}

		// Refuses a row a writer could not have produced: non-finite or negative
		// lengths, a non-positive squash or an unknown shape.
		void ReadWormholes(core::ByteReader &reader, void *destination, size_t count) {
			auto *mouths = static_cast<Wormhole *>(destination);
			for (size_t index = 0; index < count; ++index) {
				Wormhole mouth;
				mouth.Destination = ecs::Entity{reader.ReadUInt64()};
				mouth.DestinationWorld = reader.ReadName();
				mouth.Size.X = reader.ReadFloat();
				mouth.Size.Y = reader.ReadFloat();
				mouth.Size.Z = reader.ReadFloat();
				mouth.Depth = reader.ReadFloat();
				mouth.Squash = reader.ReadFloat();
				mouth.Softness = reader.ReadFloat();
				mouth.LensRadius = reader.ReadFloat();
				mouth.Shape = static_cast<WormholeShape>(reader.ReadUInt8());
				mouth.Enabled = reader.ReadBool();
				if (!Valid(mouth)) reader.Fail();
				mouths[index] = mouth;
			}
		}

		// Destination: the other mouth. Refused unless it is another live
		// `Wormhole` with a place in the world; clearing it is allowed.
		ecs::PropertyDescriptor DestinationProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Destination");
			property.Type = ecs::PropertyType::Reference;
			property.Size = sizeof(ecs::Entity);
			property.Kind = ecs::PropertyKind::Field;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Wormhole>()});
			property.Writes = property.Reads;
			property.PrepareStoredReference =
				[](ecs::Store &store, ecs::Entity instance, ecs::Entity target) -> ecs::Entity * {
				if (target != ecs::NULL_ENTITY &&
					(target == instance || !store.Has<Wormhole>(target) || !store.Has<Transform>(target)))
					return nullptr;
				Wormhole *mouth = store.GetMutable<Wormhole>(instance);
				return mouth == nullptr ? nullptr : &mouth->Destination;
			};
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Wormhole *mouth = store.Get<Wormhole>(instance);
				if (mouth == nullptr) return false;
				*static_cast<ecs::Entity *>(out) = mouth->Destination;
				return true;
			};
			property.GetStoredReference = property.Get;
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const auto target = *static_cast<const ecs::Entity *>(value);
				if (target != ecs::NULL_ENTITY &&
					(target == instance || store.Get<Wormhole>(target) == nullptr ||
					 store.Get<Transform>(target) == nullptr))
					return false;
				Wormhole *mouth = store.GetMutable<Wormhole>(instance);
				if (mouth == nullptr) return false;
				mouth->Destination = target;
				return true;
			};
			return property;
		}

		// DestinationWorld: a `Name`, unvalidated. A world is looked up by name
		// when it is drawn or entered, and the destination may not exist yet.
		ecs::PropertyDescriptor DestinationWorldProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("DestinationWorld");
			property.Type = ecs::PropertyType::Name;
			property.Size = sizeof(core::Name);
			property.Kind = ecs::PropertyKind::Field;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Wormhole>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Wormhole *mouth = store.Get<Wormhole>(instance);
				if (mouth == nullptr) return false;
				*static_cast<core::Name *>(out) = mouth->DestinationWorld;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				Wormhole *mouth = store.GetMutable<Wormhole>(instance);
				if (mouth == nullptr) return false;
				mouth->DestinationWorld = *static_cast<const core::Name *>(value);
				return true;
			};
			return property;
		}

		// Size: every component positive, finite and at most MAXIMUM_SIZE, so a
		// script cannot author a shape the march cannot walk.
		ecs::PropertyDescriptor SizeProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Size");
			property.Type = ecs::PropertyType::Vector3;
			property.Size = sizeof(core::Vector3);
			property.Kind = ecs::PropertyKind::Field;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Wormhole>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Wormhole *mouth = store.Get<Wormhole>(instance);
				if (mouth == nullptr) return false;
				*static_cast<core::Vector3 *>(out) = mouth->Size;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const auto size = *static_cast<const core::Vector3 *>(value);
				for (const float component : {size.X, size.Y, size.Z})
					if (!std::isfinite(component) || component <= 0.0f || component > MAXIMUM_SIZE)
						return false;
				Wormhole *mouth = store.GetMutable<Wormhole>(instance);
				if (mouth == nullptr) return false;
				mouth->Size = size;
				return true;
			};
			return property;
		}

		// A mouth that may take part in a pair this frame. One in storage is not
		// open; see WorldMembership.hpp.
		const Wormhole *Usable(const ecs::Store &store, ecs::Entity entity, const Transform *&transform) {
			const Wormhole *mouth = store.Get<Wormhole>(entity);
			transform = store.Get<Transform>(entity);
			if (mouth == nullptr || transform == nullptr || !mouth->Enabled || !Valid(*mouth) ||
				!FiniteFrame(transform->Frame) || store.Has<OutsideWorld>(entity))
				return nullptr;
			return mouth;
		}
	}

	size_t ResolveWormholes(const ecs::Store &store, std::span<WormholeState> out) {
		if (out.empty()) return 0;
		// Reused, so a world with mouths does not allocate per frame.
		static thread_local std::vector<ecs::Entity> candidates;
		candidates.clear();
		auto &mutableStore = const_cast<ecs::Store &>(store);
		mutableStore.Each<const Wormhole>([&](ecs::Entity entity, const Wormhole &mouth) {
			if (mouth.Enabled && mouth.Destination != ecs::NULL_ENTITY && mouth.Destination != entity)
				candidates.push_back(entity);
		});
		std::sort(candidates.begin(), candidates.end(), [](ecs::Entity left, ecs::Entity right) {
			return left.Id < right.Id;
		});

		static thread_local std::vector<uint64_t> used;
		used.clear();
		const auto taken = [&](uint64_t id) { return std::find(used.begin(), used.end(), id) != used.end(); };
		size_t count = 0;
		for (const ecs::Entity entity : candidates) {
			if (count == out.size()) break;
			const Transform *nearTransform = nullptr;
			const Transform *farTransform = nullptr;
			const Wormhole *mouth = Usable(store, entity, nearTransform);
			if (mouth == nullptr || !store.Alive(mouth->Destination)) continue;
			const ecs::Entity other = mouth->Destination;
			const Wormhole *far = Usable(store, other, farTransform);
			if (far == nullptr) continue;
			if (taken(entity.Id) || taken(other.Id)) continue;
			// A cross-world pair has exactly one real mouth here, the one naming the world.
			const bool nearNames = mouth->DestinationWorld.IsValid();
			const bool farNames = far->DestinationWorld.IsValid();
			if (nearNames && farNames) continue;
			used.push_back(entity.Id);
			used.push_back(other.Id);
			const Wormhole &shaper = farNames ? *far : *mouth;
			// The one place authored numbers become the ones every reader uses.
			const wormhole::WormholeShape authored{
				.Kind = static_cast<wormhole::ShapeKind>(shaper.Shape),
				.Size = {shaper.Size.X, shaper.Size.Y, shaper.Size.Z},
				.Depth = shaper.Depth,
				.Squash = shaper.Squash,
				.Softness = shaper.Softness,
			};
			const wormhole::WormholeShape shape = wormhole::Sanitized(authored);
			out[count++] = WormholeState{
				.FrameA = nearTransform->Frame,
				.FrameB = farTransform->Frame,
				.EntityA = entity.Id,
				.EntityB = other.Id,
				.Size = {float(shape.Size.X), float(shape.Size.Y), float(shape.Size.Z)},
				.Depth = float(shape.Depth),
				.Squash = float(shape.Squash),
				.Softness = float(shape.Softness),
				.LensRadius = float(wormhole::LensBound(shape, shaper.LensRadius)),
				.Shape = shaper.Shape,
				.RemoteSide = nearNames	 ? uint8_t(1)
							  : farNames ? uint8_t(0)
										 : WORMHOLE_LOCAL_PAIR,
				.RemoteWorld = nearNames ? mouth->DestinationWorld : far->DestinationWorld,
			};
		}
		return count;
	}

	bool
	WormholeEyeOf(const WormholeRider &rider, std::span<const WormholeState> pairs, WormholeEyeState &eye) {
		for (size_t index = 0; index < pairs.size(); ++index) {
			if (pairs[index].EntityA != rider.MouthA.Id || pairs[index].EntityB != rider.MouthB.Id) continue;
			eye.Inside = true;
			eye.EntrySide = rider.EntrySide;
			eye.Pair = static_cast<uint32_t>(index);
			for (size_t axis = 0; axis < 4; ++axis)
				eye.Position[axis] = static_cast<float>(rider.Position[axis]);
			for (size_t axis = 0; axis < 12; ++axis)
				eye.Axes[axis] = static_cast<float>(rider.Axes[axis]);
			return true;
		}
		return false;
	}

	size_t ResolveWormholeRiders(
		const ecs::Store &store,
		std::span<const WormholeState> pairs,
		std::span<WormholeRiderState> riders,
		WormholeEyeState &eye
	) {
		eye = {};
		const auto pairOf = [&](const WormholeRider &rider) -> std::optional<uint32_t> {
			for (size_t index = 0; index < pairs.size(); ++index)
				if (pairs[index].EntityA == rider.MouthA.Id && pairs[index].EntityB == rider.MouthB.Id)
					return static_cast<uint32_t>(index);
			return std::nullopt;
		};
		const auto *active = store.Resource<ActiveCamera>();
		const ecs::Entity camera = active == nullptr ? ecs::NULL_ENTITY : active->Entity;
		size_t count = 0;
		auto &mutableStore = const_cast<ecs::Store &>(store);
		mutableStore.Each<const WormholeRider>([&](ecs::Entity entity, const WormholeRider &rider) {
			const std::optional<uint32_t> pair = pairOf(rider);
			if (!pair) return;
			if (rider.Kind == WormholeRiderKind::Camera) {
				if (entity == camera) (void)WormholeEyeOf(rider, pairs, eye);
				return;
			}
			if (count == riders.size()) return;
			WormholeRiderState &state = riders[count++];
			state.Entity = entity.Id;
			state.Pair = *pair;
			for (size_t index = 0; index < 4; ++index)
				state.Position[index] = static_cast<float>(rider.Position[index]);
		});
		// An observer's bodies ride on the authority: their published ridings.
		// A root drawn away from its row (a predicting client's own character,
		// `RenderPose`) is drawn where its prediction is, which the riding of
		// its row does not describe; a predicted rider of it is mirrored above.
		const auto *drawn = store.Resource<RenderPose>();
		const ecs::Entity predicted = drawn == nullptr ? ecs::NULL_ENTITY : drawn->Root;
		mutableStore.Each<const WormholeRiding>([&](ecs::Entity entity, const WormholeRiding &riding) {
			if (count == riders.size() || store.Has<WormholeRider>(entity) || entity == predicted) return;
			for (size_t index = 0; index < pairs.size(); ++index) {
				if (pairs[index].EntityA != riding.MouthA.Id || pairs[index].EntityB != riding.MouthB.Id)
					continue;
				WormholeRiderState &state = riders[count++];
				state.Entity = entity.Id;
				state.Pair = static_cast<uint32_t>(index);
				for (size_t axis = 0; axis < 4; ++axis)
					state.Position[axis] = static_cast<float>(riding.Position[axis]);
				return;
			}
		});
		return count;
	}

	namespace {
		// Largest parked collider codec output a carry admits.
		constexpr uint32_t MAXIMUM_CARRY_COLLIDER_BYTES = 4096;

		// The surface symmetry that swaps a pair's sides: XYZ through side B's
		// chart reflection and w negated. Axes are images of the entry mouth's
		// local axes, and the entry chart flips with the swap, so each axis is
		// also scaled by its own reflection sign; that keeps the trip rotation
		// and the steering map unchanged.
		void SwapSides(double position[4], double direction[4], double axes[12], WormholeShape shape) {
			const wormhole::Double3 reflect =
				wormhole::ChartReflection(static_cast<wormhole::ShapeKind>(shape));
			const double signs[3] = {reflect.X, reflect.Y, reflect.Z};
			const auto flip = [&](double *vector, double scale) {
				for (size_t index = 0; index < 3; ++index)
					vector[index] *= signs[index] * scale;
				vector[3] = -vector[3] * scale;
			};
			flip(position, 1.0);
			flip(direction, 1.0);
			for (size_t axis = 0; axis < 3; ++axis)
				flip(axes + 4 * axis, signs[axis]);
		}

		bool FiniteAll(std::span<const double> values) {
			return std::all_of(values.begin(), values.end(), [](double value) {
				return std::isfinite(value);
			});
		}

		void WriteCFrame(core::ByteWriter &writer, const core::CFrame &frame) {
			for (const float value :
				 {frame.Position.X,
				  frame.Position.Y,
				  frame.Position.Z,
				  frame.QuaternionX,
				  frame.QuaternionY,
				  frame.QuaternionZ,
				  frame.QuaternionW})
				writer.WriteFloat(value);
		}

		core::CFrame ReadCFrame(core::ByteReader &reader) {
			core::CFrame frame;
			frame.Position.X = reader.ReadFloat();
			frame.Position.Y = reader.ReadFloat();
			frame.Position.Z = reader.ReadFloat();
			frame.QuaternionX = reader.ReadFloat();
			frame.QuaternionY = reader.ReadFloat();
			frame.QuaternionZ = reader.ReadFloat();
			frame.QuaternionW = reader.ReadFloat();
			return frame;
		}

		void WriteVector(core::ByteWriter &writer, const core::Vector3 &vector) {
			writer.WriteFloat(vector.X);
			writer.WriteFloat(vector.Y);
			writer.WriteFloat(vector.Z);
		}

		core::Vector3 ReadVector(core::ByteReader &reader) {
			core::Vector3 vector;
			vector.X = reader.ReadFloat();
			vector.Y = reader.ReadFloat();
			vector.Z = reader.ReadFloat();
			return vector;
		}

		void WriteDoubles(core::ByteWriter &writer, std::span<const double> values) {
			for (const double value : values)
				writer.WriteDouble(value);
		}

		void ReadDoubles(core::ByteReader &reader, std::span<double> values) {
			for (double &value : values)
				value = reader.ReadDouble();
		}

		// Riding: entity ids, doubles and small enums, all by value.
		void WriteRidings(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *ridings = static_cast<const WormholeRiding *>(source);
			for (size_t index = 0; index < count; ++index) {
				const WormholeRiding &riding = ridings[index];
				writer.WriteUInt64(riding.MouthA.Id);
				writer.WriteUInt64(riding.MouthB.Id);
				WriteDoubles(writer, riding.Position);
				WriteDoubles(writer, riding.Direction);
				WriteDoubles(writer, riding.Axes);
				writer.WriteDouble(riding.Speed);
				writer.WriteUInt8(static_cast<uint8_t>(riding.Kind));
				writer.WriteUInt8(riding.EntrySide);
				writer.WriteUInt8(riding.AuthoritySide);
				writer.WriteBool(riding.Offered);
			}
		}

		void ReadRidings(core::ByteReader &reader, void *destination, size_t count) {
			auto *ridings = static_cast<WormholeRiding *>(destination);
			for (size_t index = 0; index < count; ++index) {
				WormholeRiding riding;
				riding.MouthA = ecs::Entity{reader.ReadUInt64()};
				riding.MouthB = ecs::Entity{reader.ReadUInt64()};
				ReadDoubles(reader, riding.Position);
				ReadDoubles(reader, riding.Direction);
				ReadDoubles(reader, riding.Axes);
				riding.Speed = reader.ReadDouble();
				const uint8_t kind = reader.ReadUInt8();
				riding.Kind = static_cast<WormholeRiderKind>(kind);
				riding.EntrySide = reader.ReadUInt8();
				riding.AuthoritySide = reader.ReadUInt8();
				riding.Offered = reader.ReadBool();
				if (kind > static_cast<uint8_t>(WormholeRiderKind::Camera) || riding.EntrySide > 1 ||
					riding.AuthoritySide > 1 || !FiniteAll(riding.Position) || !FiniteAll(riding.Direction) ||
					!FiniteAll(riding.Axes) || !std::isfinite(riding.Speed))
					reader.Fail();
				ridings[index] = riding;
			}
		}

		// The pairs of this store, resolved once per call.
		size_t Pairs(const ecs::Store &store, std::array<WormholeState, MAX_SCENE_WORMHOLES> &pairs) {
			return ResolveWormholes(store, pairs);
		}

		// A chart point to world, the way `physics` places a rider.
		core::Vector3 ChartToWorld(const WormholeState &pair, uint8_t side, const double point[3]) {
			const wormhole::Double3 reflect =
				side == 0 ? wormhole::Double3{1.0, 1.0, 1.0}
						  : wormhole::ChartReflection(static_cast<wormhole::ShapeKind>(pair.Shape));
			const core::Vector3 local{
				float(point[0] * reflect.X), float(point[1] * reflect.Y), float(point[2] * reflect.Z)
			};
			return (side == 0 ? pair.FrameA : pair.FrameB).PointToWorldSpace(local);
		}
	}

	WormholeRiding RidingOf(const WormholeRider &rider) {
		WormholeRiding riding;
		riding.MouthA = rider.MouthA;
		riding.MouthB = rider.MouthB;
		std::copy(std::begin(rider.Position), std::end(rider.Position), riding.Position);
		std::copy(std::begin(rider.Direction), std::end(rider.Direction), riding.Direction);
		std::copy(std::begin(rider.Axes), std::end(rider.Axes), riding.Axes);
		riding.Speed = rider.Speed;
		riding.Kind = rider.Kind;
		riding.EntrySide = rider.EntrySide;
		riding.AuthoritySide = rider.AuthoritySide;
		riding.Offered = rider.Offered;
		return riding;
	}

	void WriteWormholeCarry(core::ByteWriter &writer, const WormholeCarry &carry) {
		WriteDoubles(writer, carry.Position);
		WriteDoubles(writer, carry.Direction);
		WriteDoubles(writer, carry.Axes);
		writer.WriteDouble(carry.Speed);
		WriteCFrame(writer, carry.Entry);
		WriteVector(writer, carry.Size);
		writer.WriteFloat(carry.Depth);
		writer.WriteFloat(carry.Squash);
		writer.WriteFloat(carry.Softness);
		WriteVector(writer, carry.Angular);
		writer.WriteUInt32(static_cast<uint32_t>(carry.Collider.size()));
		writer.WriteRaw(carry.Collider.data(), carry.Collider.size());
		WriteCFrame(writer, carry.SourceMouth);
		writer.WriteUInt8(static_cast<uint8_t>(carry.Shape));
		writer.WriteUInt8(static_cast<uint8_t>(carry.Kind));
		writer.WriteUInt8(carry.EntrySide);
		writer.WriteUInt8(carry.AuthoritySide);
		writer.WriteBool(carry.Offered);
		writer.WriteBool(carry.WasSimulated);
		writer.WriteBool(carry.HadMotion);
	}

	bool ReadWormholeCarry(core::ByteReader &reader, WormholeCarry &out) {
		WormholeCarry carry;
		ReadDoubles(reader, carry.Position);
		ReadDoubles(reader, carry.Direction);
		ReadDoubles(reader, carry.Axes);
		carry.Speed = reader.ReadDouble();
		carry.Entry = ReadCFrame(reader);
		carry.Size = ReadVector(reader);
		carry.Depth = reader.ReadFloat();
		carry.Squash = reader.ReadFloat();
		carry.Softness = reader.ReadFloat();
		carry.Angular = ReadVector(reader);
		const uint32_t colliderBytes = reader.ReadUInt32();
		if (reader.Failed() || colliderBytes > MAXIMUM_CARRY_COLLIDER_BYTES) return false;
		carry.Collider.resize(colliderBytes);
		if (colliderBytes != 0 && !reader.ReadRaw(carry.Collider.data(), colliderBytes)) return false;
		carry.SourceMouth = ReadCFrame(reader);
		const uint8_t shape = reader.ReadUInt8();
		const uint8_t kind = reader.ReadUInt8();
		carry.EntrySide = reader.ReadUInt8();
		carry.AuthoritySide = reader.ReadUInt8();
		carry.Offered = reader.ReadBool();
		carry.WasSimulated = reader.ReadBool();
		carry.HadMotion = reader.ReadBool();
		const float lengths[] = {
			carry.Size.X, carry.Size.Y, carry.Size.Z, carry.Depth, carry.Squash, carry.Softness
		};
		if (reader.Failed() || shape >= SHAPE_NAMES.size() ||
			kind > static_cast<uint8_t>(WormholeRiderKind::Character) || carry.EntrySide > 1 ||
			carry.AuthoritySide > 1 || !FiniteAll(carry.Position) || !FiniteAll(carry.Direction) ||
			!FiniteAll(carry.Axes) || !std::isfinite(carry.Speed) || carry.Speed < 0.0 ||
			!FiniteFrame(carry.Entry) || !FiniteFrame(carry.SourceMouth) ||
			std::any_of(
				std::begin(lengths),
				std::end(lengths),
				[](float value) { return !std::isfinite(value) || value < 0.0f; }
			) ||
			!std::isfinite(carry.Angular.X) || !std::isfinite(carry.Angular.Y) ||
			!std::isfinite(carry.Angular.Z))
			return false;
		carry.Shape = static_cast<WormholeShape>(shape);
		carry.Kind = static_cast<WormholeRiderKind>(kind);
		out = std::move(carry);
		return true;
	}

	bool CaptureWormholeCarry(const ecs::Store &store, ecs::Entity entity, WormholeCarry &out) {
		const WormholeRider *rider = store.Get<WormholeRider>(entity);
		if (rider == nullptr ||
			(rider->Kind != WormholeRiderKind::Body && rider->Kind != WormholeRiderKind::Character))
			return false;
		std::array<WormholeState, MAX_SCENE_WORMHOLES> pairs;
		const size_t count = Pairs(store, pairs);
		const WormholeState *pair = nullptr;
		for (size_t index = 0; index < count; ++index)
			if (pairs[index].EntityA == rider->MouthA.Id && pairs[index].EntityB == rider->MouthB.Id)
				pair = &pairs[index];
		if (pair == nullptr || pair->RemoteSide == WORMHOLE_LOCAL_PAIR) return false;
		WormholeCarry carry;
		std::copy(std::begin(rider->Position), std::end(rider->Position), carry.Position);
		std::copy(std::begin(rider->Direction), std::end(rider->Direction), carry.Direction);
		std::copy(std::begin(rider->Axes), std::end(rider->Axes), carry.Axes);
		carry.Speed = rider->Speed;
		carry.Entry = rider->Entry;
		carry.Size = rider->Size;
		carry.Depth = rider->Depth;
		carry.Squash = rider->Squash;
		carry.Softness = rider->Softness;
		carry.Angular = rider->Angular;
		carry.Shape = rider->Shape;
		carry.Kind = rider->Kind;
		carry.EntrySide = rider->EntrySide;
		carry.AuthoritySide = rider->AuthoritySide;
		carry.Offered = rider->Offered;
		carry.WasSimulated = rider->WasSimulated;
		carry.HadMotion = rider->HadMotion;
		if (rider->HadCollider) {
			core::ByteWriter encoded;
			ecs::Components::Describe(ecs::Components::Of<Collider>()).Write(encoded, &rider->Parked, 1);
			carry.Collider.assign(encoded.Bytes().begin(), encoded.Bytes().end());
		}
		// Side 0 of a carry is the real mouth: swap when the real mouth is B.
		const uint8_t local = pair->RemoteSide == 0 ? 1 : 0;
		carry.SourceMouth = local == 0 ? pair->FrameA : pair->FrameB;
		if (local == 1) {
			SwapSides(carry.Position, carry.Direction, carry.Axes, carry.Shape);
			carry.EntrySide ^= 1;
			carry.AuthoritySide ^= 1;
		}
		out = std::move(carry);
		return true;
	}

	bool AdmitWormholeCarry(
		ecs::Store &store, ecs::Entity entity, const WormholeCarry &carry, core::Name sourceWorld
	) {
		if (!store.Alive(entity) || !sourceWorld.IsValid()) return false;
		std::array<WormholeState, MAX_SCENE_WORMHOLES> pairs;
		const size_t count = Pairs(store, pairs);
		const WormholeState *pair = nullptr;
		float nearest = 0.0f;
		for (size_t index = 0; index < count; ++index) {
			const WormholeState &candidate = pairs[index];
			if (candidate.RemoteSide == WORMHOLE_LOCAL_PAIR || candidate.RemoteWorld != sourceWorld) continue;
			const core::CFrame &standIn = candidate.RemoteSide == 0 ? candidate.FrameA : candidate.FrameB;
			const float distance = (standIn.Position - carry.SourceMouth.Position).Magnitude();
			if (pair == nullptr || distance < nearest) {
				pair = &candidate;
				nearest = distance;
			}
		}
		if (pair == nullptr) return false;
		Collider parked;
		if (!carry.Collider.empty()) {
			core::ByteReader reader(carry.Collider);
			ecs::Components::Describe(ecs::Components::Of<Collider>()).Read(reader, &parked, 1);
			if (reader.Failed()) return false;
		}
		WormholeRider rider;
		rider.MouthA = ecs::Entity{pair->EntityA};
		rider.MouthB = ecs::Entity{pair->EntityB};
		std::copy(std::begin(carry.Position), std::end(carry.Position), rider.Position);
		std::copy(std::begin(carry.Direction), std::end(carry.Direction), rider.Direction);
		std::copy(std::begin(carry.Axes), std::end(carry.Axes), rider.Axes);
		rider.Speed = carry.Speed;
		rider.Entry = carry.Entry;
		rider.Size = carry.Size;
		rider.Depth = carry.Depth;
		rider.Squash = carry.Squash;
		rider.Softness = carry.Softness;
		rider.Angular = carry.Angular;
		rider.Parked = parked;
		rider.HadCollider = !carry.Collider.empty();
		rider.Shape = carry.Shape;
		rider.Kind = carry.Kind;
		rider.EntrySide = carry.EntrySide;
		rider.AuthoritySide = carry.AuthoritySide;
		rider.Offered = carry.Offered;
		rider.WasSimulated = carry.WasSimulated;
		rider.HadMotion = carry.HadMotion;
		// Carry side 0 is the source's real mouth, which is this pair's stand-in.
		if (pair->RemoteSide == 1) {
			SwapSides(rider.Position, rider.Direction, rider.Axes, rider.Shape);
			rider.EntrySide ^= 1;
			rider.AuthoritySide ^= 1;
		}
		// Parked like a captured body: what the copy brought is held, not simulated.
		if (const Collider *collider = store.Get<Collider>(entity)) {
			if (!rider.HadCollider) rider.Parked = *collider;
			rider.HadCollider = true;
			store.Remove<Collider>(entity);
		}
		if (store.Has<Motion>(entity)) {
			rider.HadMotion = true;
			store.Remove<Motion>(entity);
		}
		if (store.Has<Simulated>(entity)) {
			rider.WasSimulated = true;
			store.Remove<Simulated>(entity);
		}
		const uint8_t side = rider.Position[3] < 0.0 ? 0 : 1;
		const core::CFrame *placed =
			store.Get<Transform>(entity) ? &store.Get<Transform>(entity)->Frame : nullptr;
		const core::CFrame frame(
			ChartToWorld(*pair, side, rider.Position), placed ? placed->Rotation() : glm::quat{1, 0, 0, 0}
		);
		store.Set(entity, Transform{frame});
		store.Set(entity, PreviousTransform{frame});
		store.Set(entity, rider);
		store.Set(entity, RidingOf(rider));
		return true;
	}

	void GatherWormholeRoutes(const ecs::Store &store, std::vector<WormholeRoute> &out) {
		std::array<WormholeState, MAX_SCENE_WORMHOLES> pairs;
		const size_t count = Pairs(store, pairs);
		for (size_t index = 0; index < count; ++index) {
			const WormholeState &pair = pairs[index];
			if (pair.RemoteSide == WORMHOLE_LOCAL_PAIR) continue;
			const bool remoteA = pair.RemoteSide == 0;
			WormholeRoute route;
			route.Mouth = ecs::Entity{remoteA ? pair.EntityB : pair.EntityA};
			route.StandIn = ecs::Entity{remoteA ? pair.EntityA : pair.EntityB};
			route.MouthFrame = remoteA ? pair.FrameB : pair.FrameA;
			route.StandInFrame = remoteA ? pair.FrameA : pair.FrameB;
			route.Reach = pair.LensRadius;
			route.DestinationWorld = pair.RemoteWorld;
			out.push_back(route);
		}
	}

	core::CFrame OwnerPoseOf(const ecs::Store &store, ecs::Entity camera) {
		const auto *placed = store.Get<Transform>(camera);
		if (placed == nullptr) return {};
		const auto *arm = store.Get<WormholeTraveller>(camera);
		const bool folded = arm != nullptr && arm->Following &&
							std::memcmp(&arm->Written, &placed->Frame, sizeof(core::CFrame)) == 0;
		return folded ? arm->Intended : placed->Frame;
	}

	core::Vector3 EarOf(const ecs::Store &store, const core::Vector3 &eye) {
		const auto *away = store.Resource<EyeWorld>();
		if (away == nullptr) return eye;
		std::vector<WormholeRoute> routes;
		GatherWormholeRoutes(store, routes);
		for (const WormholeRoute &route : routes)
			if (route.StandIn == away->StandIn) return route.MouthFrame.Position;
		return eye;
	}

	void RegisterWormholeRiderComponents() {
		// Never saved: riders, travellers and frame boxes are the authority's
		// own bookkeeping, rebuilt from the mouths and the bodies, and a rider
		// holds a parked Collider whose Name is process-local.
		ecs::Components::Register<WormholeRider>("scene.WormholeRider", nullptr, nullptr);
		// Replicated so observers and a predicting client see the throat state.
		// Saved like any value component; the authority drops a riding with no rider.
		ecs::Components::Register<WormholeRiding>("scene.WormholeRiding", WriteRidings, ReadRidings);
		ecs::Components::Register<WormholeTraveller>("scene.WormholeTraveller", nullptr, nullptr);
		ecs::Components::Register<WormholeFramePiece>("scene.WormholeFramePiece", nullptr, nullptr);
		// A resource, registered before the seal like every other type.
		ecs::Components::Register<WormholeCrossingLog>("scene.WormholeCrossingLog");
		// A resource of process-local world names, never saved.
		ecs::Components::Register<WormholeFarCasts>("scene.WormholeFarCasts", nullptr, nullptr);
		ecs::Components::Register<EyeWorld>("scene.EyeWorld", nullptr, nullptr);
	}

	void RegisterWormholeComponents() {
		// Every field is written by name or value, so no process-local id or
		// padding reaches a file.
		ecs::Components::Register<Wormhole>("scene.Wormhole", WriteWormholes, ReadWormholes);
		// Appended after the mouth, at the end of the scene list.
		RegisterWormholeRiderComponents();
	}

	void RegisterWormholeClasses(ecs::ClassId pvInstance) {
		ecs::EnumTable::Register(WormholeShapeEnum().Text(), SHAPE_NAMES);
		const ecs::ClassId wormhole =
			ecs::Classes::Register("Wormhole", pvInstance, std::array{ecs::Components::Of<Wormhole>()});
		ecs::Classes::Computed(wormhole, DestinationProperty());
		ecs::Classes::Computed(wormhole, DestinationWorldProperty());
		ecs::Classes::Computed(
			wormhole, deform_detail::EnumField<Wormhole, &Wormhole::Shape, WormholeShapeEnum>("Shape")
		);
		ecs::Classes::Computed(wormhole, SizeProperty());
		ecs::Classes::ClampedProperty<&Wormhole::Depth, 0.0f, 100000.0f>(wormhole, "Depth");
		ecs::Classes::ClampedProperty<&Wormhole::Squash, 0.25f, 3.0f>(wormhole, "Squash");
		ecs::Classes::ClampedProperty<&Wormhole::Softness, 0.0f, 100000.0f>(wormhole, "Softness");
		ecs::Classes::ClampedProperty<&Wormhole::LensRadius, 0.0f, 1000000.0f>(wormhole, "LensRadius");
		ecs::Classes::Property<&Wormhole::Enabled>(wormhole, "Enabled");
		TagDeclaredProperties(wormhole, core::Name("Rendering"));
		TagProperty(wormhole, "Shape", "Geometry");
		TagProperty(wormhole, "Size", "Geometry");
		TagProperty(wormhole, "Enabled", "Behavior");

		constexpr ecs::PropertyDoc WORMHOLE_PROPERTY_DOCS[] = {
			{"Destination",
			 "The other mouth of the pair; the mouth that names the other is side A and sets the throat."},
			{"DestinationWorld",
			 "The world the other mouth is really in, making Destination a local stand-in; empty for this "
			 "world."},
			{"Shape", "The mouth's 3D shape: Sphere, Disc, Box, Prism, Torus or Cylinder."},
			{"Size",
			 "Shape dimensions in studs; what each axis means depends on Shape, and Z is the through axis."},
			{"Depth", "Half-length of the throat, in studs, read up to 10."},
			{"Squash", "Throat cross-section scale at its middle, 0.25 to 3; below 1 pinches, above bulges."},
			{"Softness", "Smoothing radius where the throat meets each rim, in studs."},
			{"LensRadius",
			 "Radius of the lens sphere, in studs; 0 is automatic, 1.5 times the shape's bounding radius."},
			{"Enabled", "Whether the pair is drawn and can be travelled through."},
		};
		ecs::Classes::Document(wormhole, WORMHOLE_PROPERTY_DOCS);
	}
}
