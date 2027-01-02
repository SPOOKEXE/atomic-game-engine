#include "../PropertyTags.hpp"

#include <engine/core/Base64.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/environment/GpuBodyField.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace engine::scene {
	namespace {
		using ecs::Classes;
		using ecs::Components;
		using ecs::ComponentSet;
		using ecs::PropertyDescriptor;
		using ecs::PropertyType;

		// First word of every encoded field. It doubles as a format check.
		constexpr uint32_t BODY_FIELD_FORMAT = 0x31464247u;
		constexpr size_t SHAPE_BYTES = 44 + 12 * MAX_GPU_BODY_HULL_POINTS;
		constexpr size_t COMMAND_BYTES = 96;
		constexpr size_t BODY_DEFINITION_BYTES =
			32 + SHAPE_BYTES * MAX_GPU_BODY_SHAPES + COMMAND_BYTES * MAX_GPU_BODY_COMMANDS;
		constexpr size_t FIELD_BYTES = 64 + BODY_DEFINITION_BYTES;

		constexpr float MAX_BODY_SPEED = 10'000.0f;
		constexpr float MAX_BODY_SECONDS = 86'400.0f;
		constexpr float MAX_BODY_DENSITY = 100'000.0f;

		// The text form `GpuBodyDefinition` writes.
		constexpr std::string_view DEFINITION_PREFIX = "v1:";

		bool BodyMutationAllowed(const ecs::Store &store, ecs::Entity instance) {
			return !store.AdoptOnly() ||
				   (ecs::Store::IsPredicted(instance) && ecs::IsClientLocalInstance(store, instance));
		}

		// False for a value that is not a number, too.
		bool WithinRange(float value, float low, float high) {
			return value >= low && value <= high;
		}

		bool WithinRange(const core::Vector3 &value, float low, float high) {
			return WithinRange(value.X, low, high) && WithinRange(value.Y, low, high) &&
				   WithinRange(value.Z, low, high);
		}

		// Whether points span a volume, so they have a hull that can collide.
		bool SpansVolume(const std::vector<core::Vector3> &points) {
			if (points.size() < 4) return false;
			const core::Vector3 origin = points.front();
			core::Vector3 line, normal;
			float longest = 0.0f, widest = 0.0f, deepest = 0.0f;
			for (const core::Vector3 &point : points) {
				const core::Vector3 offset = point - origin;
				if (offset.Dot(offset) > longest) longest = offset.Dot(offset), line = offset;
			}
			for (const core::Vector3 &point : points) {
				const core::Vector3 across = line.Cross(point - origin);
				if (across.Dot(across) > widest) widest = across.Dot(across), normal = across;
			}
			for (const core::Vector3 &point : points)
				deepest = std::max(deepest, std::abs(normal.Dot(point - origin)));
			// The depth, in metres, off the best plane through three of them.
			return widest > 0.0f && deepest / std::sqrt(widest) >= MINIMUM_GPU_BODY_EXTENT;
		}

		bool ValidCommand(const GpuBodyCommand &command) {
			const core::CFrame &frame = command.Frame;
			const float turn = frame.QuaternionX * frame.QuaternionX + frame.QuaternionY * frame.QuaternionY +
							   frame.QuaternionZ * frame.QuaternionZ + frame.QuaternionW * frame.QuaternionW;
			return (command.Kind == GpuBodyCommandKind::Burst ||
					command.Kind == GpuBodyCommandKind::Impulse) &&
				   (command.Shape < MAX_GPU_BODY_SHAPES || command.Shape == ANY_GPU_BODY_SHAPE) &&
				   command.Count <= MAX_GPU_BODIES &&
				   (command.Kind == GpuBodyCommandKind::Impulse || command.Count > 0) &&
				   std::isfinite(command.Seconds) && WithinRange(frame.Position, -1.0e6f, 1.0e6f) &&
				   WithinRange(turn, 0.98f, 1.02f) &&
				   WithinRange(command.Region, 0.0f, MAX_GPU_BODY_FIELD_EXTENT) &&
				   WithinRange(command.Velocity, -MAX_BODY_SPEED, MAX_BODY_SPEED) &&
				   WithinRange(command.AngularVelocity, -MAX_BODY_SPEED, MAX_BODY_SPEED) &&
				   WithinRange(command.Spread, 0.0f, MAX_BODY_SPEED) &&
				   WithinRange(command.Lifetime, 0.0f, MAX_BODY_SECONDS);
		}

		void WriteVector(core::ByteWriter &writer, const core::Vector3 &value) {
			writer.WriteFloat(value.X);
			writer.WriteFloat(value.Y);
			writer.WriteFloat(value.Z);
		}

		core::Vector3 ReadVector(core::ByteReader &reader) {
			core::Vector3 value;
			value.X = reader.ReadFloat();
			value.Y = reader.ReadFloat();
			value.Z = reader.ReadFloat();
			return value;
		}

		void WriteDefinition(core::ByteWriter &writer, const GpuBodyField &field) {
			writer.WriteUInt32(BODY_FIELD_FORMAT);
			for (const GpuBodyShape &shape : field.Shapes) {
				writer.WriteUInt8(static_cast<uint8_t>(shape.Kind));
				if (shape.Kind == GpuBodyShapeKind::None) continue;
				writer.WriteUInt8(shape.Events);
				writer.WriteUInt8(static_cast<uint8_t>(shape.Points.size()));
				writer.WriteUInt32(shape.Layer);
				writer.WriteUInt32(shape.EventMask);
				writer.WriteFloat(shape.ImpulseThreshold);
				WriteVector(writer, shape.HalfExtent);
				writer.WriteFloat(shape.Density);
				writer.WriteFloat(shape.MinimumScale);
				writer.WriteFloat(shape.Colour.R);
				writer.WriteFloat(shape.Colour.G);
				writer.WriteFloat(shape.Colour.B);
				for (const core::Vector3 &point : shape.Points)
					WriteVector(writer, point);
			}
			writer.WriteUInt32(field.NextCommand);
			writer.WriteUInt32(field.ClearedBefore);
			writer.WriteUInt32(field.RefusedCommands);
			writer.WriteUInt8(static_cast<uint8_t>(field.Commands.size()));
			for (const GpuBodyCommand &command : field.Commands) {
				writer.WriteUInt8(static_cast<uint8_t>(command.Kind));
				writer.WriteUInt8(command.Shape);
				writer.WriteUInt32(command.Count);
				writer.WriteUInt32(command.Sequence);
				writer.WriteUInt32(command.Seed);
				writer.WriteDouble(command.Seconds);
				WriteVector(writer, command.Frame.Position);
				writer.WriteFloat(command.Frame.QuaternionX);
				writer.WriteFloat(command.Frame.QuaternionY);
				writer.WriteFloat(command.Frame.QuaternionZ);
				writer.WriteFloat(command.Frame.QuaternionW);
				WriteVector(writer, command.Region);
				WriteVector(writer, command.Velocity);
				WriteVector(writer, command.AngularVelocity);
				writer.WriteFloat(command.Spread);
				writer.WriteFloat(command.Lifetime);
			}
		}

		// Fills the shapes and commands. The caller still has to validate them.
		bool ReadDefinition(core::ByteReader &reader, GpuBodyField &field) {
			if (reader.ReadUInt32() != BODY_FIELD_FORMAT) return false;
			for (GpuBodyShape &shape : field.Shapes) {
				shape = {};
				shape.Kind = static_cast<GpuBodyShapeKind>(reader.ReadUInt8());
				if (reader.Failed()) return false;
				if (shape.Kind == GpuBodyShapeKind::None) continue;
				shape.Events = reader.ReadUInt8();
				const size_t points = reader.ReadUInt8();
				shape.Layer = reader.ReadUInt32();
				shape.EventMask = reader.ReadUInt32();
				shape.ImpulseThreshold = reader.ReadFloat();
				shape.HalfExtent = ReadVector(reader);
				shape.Density = reader.ReadFloat();
				shape.MinimumScale = reader.ReadFloat();
				shape.Colour.R = reader.ReadFloat();
				shape.Colour.G = reader.ReadFloat();
				shape.Colour.B = reader.ReadFloat();
				if (reader.Failed() || points > MAX_GPU_BODY_HULL_POINTS) return false;
				shape.Points.resize(points);
				for (core::Vector3 &point : shape.Points)
					point = ReadVector(reader);
			}
			field.NextCommand = reader.ReadUInt32();
			field.ClearedBefore = reader.ReadUInt32();
			field.RefusedCommands = reader.ReadUInt32();
			const size_t commands = reader.ReadUInt8();
			if (reader.Failed() || commands > MAX_GPU_BODY_COMMANDS) return false;
			field.Commands.assign(commands, {});
			for (GpuBodyCommand &command : field.Commands) {
				command.Kind = static_cast<GpuBodyCommandKind>(reader.ReadUInt8());
				command.Shape = reader.ReadUInt8();
				command.Count = reader.ReadUInt32();
				command.Sequence = reader.ReadUInt32();
				command.Seed = reader.ReadUInt32();
				command.Seconds = reader.ReadDouble();
				command.Frame.Position = ReadVector(reader);
				command.Frame.QuaternionX = reader.ReadFloat();
				command.Frame.QuaternionY = reader.ReadFloat();
				command.Frame.QuaternionZ = reader.ReadFloat();
				command.Frame.QuaternionW = reader.ReadFloat();
				command.Region = ReadVector(reader);
				command.Velocity = ReadVector(reader);
				command.AngularVelocity = ReadVector(reader);
				command.Spread = reader.ReadFloat();
				command.Lifetime = reader.ReadFloat();
			}
			return !reader.Failed();
		}

		void WriteFields(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *fields = static_cast<const GpuBodyField *>(source);
			for (size_t row = 0; row < count; row++) {
				const GpuBodyField &field = fields[row];
				WriteDefinition(writer, field);
				const uint8_t flags = static_cast<uint8_t>(
					(field.Enabled ? 1 : 0) | (field.SolidBounds ? 2 : 0) | (field.CollideWithWorld ? 4 : 0) |
					(field.CanSleep ? 8 : 0) | (field.CastShadow ? 16 : 0) | (field.FullPrecision ? 32 : 0)
				);
				writer.WriteUInt8(flags);
				writer.WriteUInt32(field.MaxBodies);
				WriteVector(writer, field.HalfExtent);
				writer.WriteFloat(field.GravityScale);
				writer.WriteFloat(field.Friction);
				writer.WriteFloat(field.Restitution);
				writer.WriteFloat(field.LinearDamping);
				writer.WriteFloat(field.AngularDamping);
				writer.WriteUInt32(field.Iterations);
			}
		}

		void ReadFields(core::ByteReader &reader, void *destination, size_t count) {
			auto *fields = static_cast<GpuBodyField *>(destination);
			for (size_t row = 0; row < count; row++) {
				GpuBodyField field;
				if (!ReadDefinition(reader, field)) {
					reader.Fail();
					return;
				}
				const uint8_t flags = reader.ReadUInt8();
				field.Enabled = (flags & 1) != 0;
				field.SolidBounds = (flags & 2) != 0;
				field.CollideWithWorld = (flags & 4) != 0;
				field.CanSleep = (flags & 8) != 0;
				field.CastShadow = (flags & 16) != 0;
				field.FullPrecision = (flags & 32) != 0;
				field.MaxBodies = reader.ReadUInt32();
				field.HalfExtent = ReadVector(reader);
				field.GravityScale = reader.ReadFloat();
				field.Friction = reader.ReadFloat();
				field.Restitution = reader.ReadFloat();
				field.LinearDamping = reader.ReadFloat();
				field.AngularDamping = reader.ReadFloat();
				field.Iterations = reader.ReadUInt32();
				if (reader.Failed() || !ValidGpuBodyField(field)) {
					reader.Fail();
					return;
				}
				fields[row] = std::move(field);
			}
		}

		// Takes the command if there is room, counting it as refused otherwise.
		bool PushCommand(ecs::Store &store, ecs::Entity instance, GpuBodyCommand command) {
			if (!BodyMutationAllowed(store, instance)) return false;
			const auto *current = store.Get<GpuBodyField>(instance);
			if (current == nullptr) return false;
			command.Seconds = store.Time().Elapsed;
			command.Sequence = current->NextCommand;
			if (command.Seed == 0) command.Seed = command.Sequence * 0x9E3779B9u | 1u;
			if (!ValidCommand(command)) return false;
			GpuBodyField next = *current;
			const bool full = next.Commands.size() >= MAX_GPU_BODY_COMMANDS;
			const bool oldestRan =
				full && !(command.Seconds - next.Commands.front().Seconds < GPU_BODY_COMMAND_SECONDS);
			if (full && !oldestRan) {
				next.RefusedCommands++;
				store.Set(instance, std::move(next));
				return false;
			}
			if (full) next.Commands.erase(next.Commands.begin());
			next.Commands.push_back(command);
			next.NextCommand++;
			store.Set(instance, std::move(next));
			return true;
		}

		// A property that is one value of the field, through a setter that may
		// refuse or bound it.
		template <class Value, auto Read, auto Write>
		PropertyDescriptor FieldProperty(std::string_view name, PropertyType type) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = type;
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ComponentSet::Intern({Components::Of<GpuBodyField>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const auto *field = store.Get<GpuBodyField>(instance);
				if (field == nullptr) return false;
				*static_cast<Value *>(out) = Read(*field);
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
				const auto *field = store.Get<GpuBodyField>(instance);
				if (field == nullptr) return false;
				GpuBodyField updated = *field;
				if (!Write(updated, *static_cast<const Value *>(value))) return false;
				if (Read(updated) == Read(*field)) return true;
				store.Set(instance, std::move(updated));
				return true;
			};
			return property;
		}

		template <auto Member, int32_t Low, int32_t High>
		PropertyDescriptor FieldCount(std::string_view name) {
			return FieldProperty<
				int32_t,
				[](const GpuBodyField &field) { return static_cast<int32_t>(field.*Member); },
				[](GpuBodyField &field, const int32_t &value) {
					field.*Member = static_cast<uint32_t>(std::clamp(value, Low, High));
					return true;
				}>(name, PropertyType::Int32);
		}

		constexpr ecs::PropertyDoc GPU_BODY_FIELD_DOCS[] = {
			{"Enabled", "Whether the field is simulated and drawn."},
			{"Bounds",
			 "Half size of the field's box in metres. Bodies that leave it are removed, or stopped at its "
			 "sides with `SolidBounds`."},
			{"SolidBounds", "Whether the sides of the bounds are walls and a floor."},
			{"MaxBodies",
			 "Most bodies alive at once, up to 1048576. Past it the oldest bodies make room for new ones."},
			{"GravityScale", "Multiplier on the world's gravity."},
			{"Friction", "Grip between bodies, and between them and the world; 0 is ice."},
			{"Restitution", "Bounce: 0 for none, 1 to lose no speed."},
			{"LinearDamping", "How fast bodies lose speed, per second."},
			{"AngularDamping", "How fast bodies lose spin, per second."},
			{"Iterations", "Solver sweeps each step, 1 to 16. More hold taller piles and cost more."},
			{"CollideWithWorld", "Whether bodies rest on colliding parts, meshes and terrain."},
			{"CanSleep", "Whether a body at rest stops being simulated until something disturbs it."},
			{"CastShadow", "Whether bodies cast shadows."},
			{"FullPrecision",
			 "Keeps positions and velocities as full floats, at twice the memory, for a field too large for "
			 "the packed form."},
			{"RefusedCommands",
			 "Spawns, bursts and impulses turned away because too many were asked for in one second."},
			{"Definition", "Saved shapes and recent commands as encoded text; not scriptable."},
		};
	}

	bool GpuBodyCommand::operator==(const GpuBodyCommand &other) const {
		return Kind == other.Kind && Shape == other.Shape && Count == other.Count &&
			   Sequence == other.Sequence && Seed == other.Seed && Seconds == other.Seconds &&
			   Frame.Position == other.Frame.Position && Frame.QuaternionX == other.Frame.QuaternionX &&
			   Frame.QuaternionY == other.Frame.QuaternionY && Frame.QuaternionZ == other.Frame.QuaternionZ &&
			   Frame.QuaternionW == other.Frame.QuaternionW && Region == other.Region &&
			   Velocity == other.Velocity && AngularVelocity == other.AngularVelocity &&
			   Spread == other.Spread && Lifetime == other.Lifetime;
	}

	bool ValidGpuBodyShape(const GpuBodyShape &shape) {
		constexpr float LOW = MINIMUM_GPU_BODY_EXTENT, HIGH = MAXIMUM_GPU_BODY_EXTENT;
		if (shape.Kind == GpuBodyShapeKind::None) return true;
		if ((shape.Events & ~gpu_body_event::ALL) != 0 ||
			!WithinRange(shape.ImpulseThreshold, 0.0f, 1.0e9f) ||
			!WithinRange(shape.Density, 0.01f, MAX_BODY_DENSITY) ||
			!WithinRange(shape.MinimumScale, 0.1f, 1.0f) || !WithinRange(shape.Colour.R, 0.0f, 1.0f) ||
			!WithinRange(shape.Colour.G, 0.0f, 1.0f) || !WithinRange(shape.Colour.B, 0.0f, 1.0f))
			return false;
		const core::Vector3 &half = shape.HalfExtent;
		switch (shape.Kind) {
		case GpuBodyShapeKind::Sphere:
			return shape.Points.empty() && WithinRange(half.X, LOW, HIGH);
		case GpuBodyShapeKind::Box:
			return shape.Points.empty() && WithinRange(half, LOW, HIGH);
		case GpuBodyShapeKind::Capsule:
			return shape.Points.empty() && WithinRange(half.X, LOW, HIGH) &&
				   WithinRange(half.Y, half.X, HIGH);
		case GpuBodyShapeKind::Hull:
			if (shape.Points.size() > MAX_GPU_BODY_HULL_POINTS) return false;
			for (const core::Vector3 &point : shape.Points)
				if (!WithinRange(point, -HIGH, HIGH)) return false;
			return SpansVolume(shape.Points);
		default:
			return false;
		}
	}

	bool ValidGpuBodyField(const GpuBodyField &field) {
		if (field.MaxBodies < 1 || field.MaxBodies > MAX_GPU_BODIES || field.Iterations < 1 ||
			field.Iterations > 16 || !WithinRange(field.HalfExtent, 0.5f, MAX_GPU_BODY_FIELD_EXTENT) ||
			!WithinRange(field.GravityScale, -100.0f, 100.0f) || !WithinRange(field.Friction, 0.0f, 10.0f) ||
			!WithinRange(field.Restitution, 0.0f, 1.0f) || !WithinRange(field.LinearDamping, 0.0f, 100.0f) ||
			!WithinRange(field.AngularDamping, 0.0f, 100.0f) || field.Commands.size() > MAX_GPU_BODY_COMMANDS)
			return false;
		if (!std::all_of(field.Shapes.begin(), field.Shapes.end(), ValidGpuBodyShape)) return false;
		// Sequences run on without a gap up to the next one.
		uint32_t expected = field.NextCommand - static_cast<uint32_t>(field.Commands.size());
		for (const GpuBodyCommand &command : field.Commands)
			if (command.Sequence != expected++ || !ValidCommand(command)) return false;
		return true;
	}

	bool SetGpuBodyShape(ecs::Store &store, ecs::Entity instance, uint32_t index, GpuBodyShape shape) {
		if (index >= MAX_GPU_BODY_SHAPES || !BodyMutationAllowed(store, instance)) return false;
		const auto *field = store.Get<GpuBodyField>(instance);
		if (shape.Kind == GpuBodyShapeKind::None) shape = {};
		if (field == nullptr || !ValidGpuBodyShape(shape)) return false;
		if (field->Shapes[index] == shape) return true;
		GpuBodyField next = *field;
		next.Shapes[index] = std::move(shape);
		store.Set(instance, std::move(next));
		return true;
	}

	bool BurstGpuBodies(ecs::Store &store, ecs::Entity instance, GpuBodyCommand command) {
		command.Kind = GpuBodyCommandKind::Burst;
		return PushCommand(store, instance, command);
	}

	bool PushGpuBodies(
		ecs::Store &store, ecs::Entity instance, const core::Vector3 &centre, float radius, float speed
	) {
		if (!(radius > 0.0f)) return false;
		GpuBodyCommand command;
		command.Kind = GpuBodyCommandKind::Impulse;
		command.Frame.Position = centre;
		command.Region = {radius, radius, radius};
		command.Velocity = {speed, 0.0f, 0.0f};
		return PushCommand(store, instance, command);
	}

	bool ClearGpuBodies(ecs::Store &store, ecs::Entity instance) {
		if (!BodyMutationAllowed(store, instance)) return false;
		const auto *field = store.Get<GpuBodyField>(instance);
		if (field == nullptr) return false;
		GpuBodyField next = *field;
		next.Commands.clear();
		// Takes a sequence of its own, so clearing twice in a row is two clears.
		next.ClearedBefore = ++next.NextCommand;
		store.Set(instance, std::move(next));
		return true;
	}

	std::string GpuBodyDefinition(const GpuBodyField &field) {
		if (!ValidGpuBodyField(field)) return {};
		core::ByteWriter writer(0, BODY_DEFINITION_BYTES);
		WriteDefinition(writer, field);
		return std::string(DEFINITION_PREFIX) + core::EncodeBase64(writer.Bytes());
	}

	bool ReadGpuBodyDefinition(std::string_view text, GpuBodyField &field) {
		if (!text.starts_with(DEFINITION_PREFIX) ||
			text.size() > DEFINITION_PREFIX.size() + (BODY_DEFINITION_BYTES + 2) / 3 * 4)
			return false;
		std::vector<std::byte> bytes;
		if (!core::DecodeBase64(text.substr(DEFINITION_PREFIX.size()), bytes)) return false;
		core::ByteReader reader(bytes);
		GpuBodyField candidate = field;
		if (!ReadDefinition(reader, candidate) || reader.Remaining() != 0 || !ValidGpuBodyField(candidate))
			return false;
		field = std::move(candidate);
		return true;
	}

	void RegisterGpuBodyFieldComponent() {
		Components::Register<GpuBodyField>("scene.GpuBodyField", WriteFields, ReadFields, FIELD_BYTES);
	}

	void RegisterGpuBodyFieldClass() {
		const ecs::ClassId id = Classes::Register(
			"GpuBodyField",
			Classes::Find(core::Name("PVInstance")),
			std::array{Components::Of<GpuBodyField>()}
		);
		using Field = GpuBodyField;
		Classes::Property<&Field::Enabled>(id, "Enabled");
		Classes::Computed(
			id,
			FieldProperty<
				core::Vector3,
				[](const Field &field) { return field.HalfExtent; },
				[](Field &field, const core::Vector3 &value) {
					field.HalfExtent = value;
					return ValidGpuBodyField(field);
				}>("Bounds", PropertyType::Vector3)
		);
		Classes::Property<&Field::SolidBounds>(id, "SolidBounds");
		Classes::Computed(
			id, FieldCount<&Field::MaxBodies, 1, static_cast<int32_t>(MAX_GPU_BODIES)>("MaxBodies")
		);
		Classes::ClampedProperty<&Field::GravityScale, -100.0f, 100.0f>(id, "GravityScale");
		Classes::ClampedProperty<&Field::Friction, 0.0f, 10.0f>(id, "Friction");
		Classes::ClampedProperty<&Field::Restitution, 0.0f, 1.0f>(id, "Restitution");
		Classes::ClampedProperty<&Field::LinearDamping, 0.0f, 100.0f>(id, "LinearDamping");
		Classes::ClampedProperty<&Field::AngularDamping, 0.0f, 100.0f>(id, "AngularDamping");
		Classes::Computed(id, FieldCount<&Field::Iterations, 1, 16>("Iterations"));
		Classes::Property<&Field::CollideWithWorld>(id, "CollideWithWorld");
		Classes::Property<&Field::CanSleep>(id, "CanSleep");
		Classes::Property<&Field::CastShadow>(id, "CastShadow");
		Classes::Property<&Field::FullPrecision>(id, "FullPrecision");

		PropertyDescriptor refused = FieldCount<&Field::RefusedCommands, 0, 0>("RefusedCommands");
		refused.Writable = false;
		refused.Writes = &ComponentSet::Intern({});
		refused.Set = [](ecs::Store &, ecs::Entity, const void *) { return false; };
		Classes::Computed(id, refused);

		PropertyDescriptor definition = FieldProperty<
			std::string,
			[](const Field &field) { return GpuBodyDefinition(field); },
			[](Field &field, const std::string &value) { return ReadGpuBodyDefinition(value, field); }>(
			"Definition", PropertyType::String
		);
		definition.Scriptable = false;
		Classes::Computed(id, definition);

		TagDeclaredProperties(id, core::Name("Bodies"));
		Classes::Document(id, GPU_BODY_FIELD_DOCS);
	}
}
