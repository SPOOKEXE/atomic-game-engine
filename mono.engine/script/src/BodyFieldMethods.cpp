// See `BodyFieldMethods.hpp`.

#include "BodyFieldMethods.hpp"

#include "ArgumentScratch.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/environment/GpuBodyField.hpp>
#include <engine/script/ScriptCall.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace engine::script {
	namespace {
		using ecs::PropertyType;

		constexpr const char *BODY_FIELD_CLASS = "GpuBodyField";

		// Method names are found on every instance, so each body checks its own.
		// A client may change only fields it made itself, and a server only
		// shared ones.
		void RequireOwnField(ScriptCall &call) {
			const ecs::Store &store = call.World();
			if (!store.IsA(call.Subject(), ecs::Classes::Find(core::Name(BODY_FIELD_CLASS))))
				call.Raise("only a GpuBodyField has debris");
			const bool client = (call.Role().Client && !call.Role().Server) || store.AdoptOnly();
			const bool local = ecs::IsClientLocalInstance(store, call.Subject());
			if (client && !(local && ecs::Store::IsPredicted(call.Subject())))
				call.Raise("client scripts may only change their own local instances");
			if (!client && local) call.Raise("server scripts cannot change client-local instances");
		}

		core::Vector3 ReadVector(ScriptCall &call, size_t index, const char *method) {
			ecs::AttributeValue &value = ArgumentScratch();
			call.ReadAttribute(index, value);
			if (value.Type != PropertyType::Vector3)
				call.Raise((std::string(method) + " needs a Vector3").c_str());
			return value.Vector3;
		}

		bool Given(const ScriptCall &call, size_t index) {
			return call.Arguments() > index && !call.IsNil(index);
		}

		// A whole number from 0 to `most`, or false.
		bool ToCount(double value, double most, uint32_t &out) {
			if (!(value >= 0.0 && value <= most) || std::floor(value) != value) return false;
			out = static_cast<uint32_t>(value);
			return true;
		}

		// Hands each named option to `read`, which answers whether it knew the
		// name and the value had the right type.
		template <class Read>
		void ReadOptions(ScriptCall &call, size_t index, const char *method, Read &&read) {
			if (!Given(call, index)) return;
			std::vector<std::string> names;
			call.ReadFieldNames(index, names);
			for (const std::string &name : names)
				if (!read(name))
					call.Raise((std::string(method) + ": option '" + name +
								"' is unknown or has the wrong type")
								   .c_str());
		}

		// Reads a shape's options. False when a number is out of range.
		bool
		ReadShapeOptions(ScriptCall &call, size_t index, const char *method, scene::GpuBodyShape &shape) {
			bool valid = true;
			ReadOptions(call, index, method, [&](const std::string &name) {
				const auto read = [&](PropertyType type, void *out) {
					return call.ReadFieldProperty(index, name, type, {}, out);
				};
				if (name == "Color") return read(PropertyType::Color3, &shape.Colour);
				if (name == "Density") return read(PropertyType::Float, &shape.Density);
				if (name == "MinimumScale") return read(PropertyType::Float, &shape.MinimumScale);
				if (name == "ImpulseThreshold") return read(PropertyType::Float, &shape.ImpulseThreshold);
				double number = 0.0;
				if (!read(PropertyType::Double, &number)) return false;
				uint32_t count = 0;
				if (name == "Layer") {
					valid = ToCount(number, 31.0, count) && valid;
					shape.Layer = 1u << count;
				} else if (name == "EventMask") {
					valid = ToCount(number, 4'294'967'295.0, shape.EventMask) && valid;
				} else if (name == "Events") {
					valid = ToCount(number, scene::gpu_body_event::ALL, count) && valid;
					shape.Events = static_cast<uint8_t>(count);
				} else {
					return false;
				}
				return true;
			});
			return valid;
		}

		void SetShape(ScriptCall &call) {
			RequireOwnField(call);
			uint32_t index = 0;
			const bool indexed = ToCount(call.AsNumber(0), scene::MAX_GPU_BODY_SHAPES - 1, index);
			const std::string kind = call.AsBoundedString(1, 16);
			scene::GpuBodyShape shape;
			if (kind == "Sphere")
				shape.Kind = scene::GpuBodyShapeKind::Sphere;
			else if (kind == "Box")
				shape.Kind = scene::GpuBodyShapeKind::Box;
			else if (kind == "Capsule")
				shape.Kind = scene::GpuBodyShapeKind::Capsule;
			else if (kind != "None")
				call.Raise("SetShape needs Sphere, Box, Capsule or None");
			if (kind != "None") shape.HalfExtent = ReadVector(call, 2, "SetShape") * 0.5f;
			const bool valid = ReadShapeOptions(call, 3, "SetShape", shape);
			call.ReturnBoolean(
				indexed && valid && scene::SetGpuBodyShape(call.World(), call.Subject(), index, shape)
			);
		}

		void SetHull(ScriptCall &call) {
			RequireOwnField(call);
			uint32_t index = 0;
			const bool indexed = ToCount(call.AsNumber(0), scene::MAX_GPU_BODY_SHAPES - 1, index);
			scene::GpuBodyShape shape;
			shape.Kind = scene::GpuBodyShapeKind::Hull;
			call.ReadVectors(1, shape.Points);
			const bool valid = ReadShapeOptions(call, 2, "SetHull", shape);
			call.ReturnBoolean(
				indexed && valid &&
				scene::SetGpuBodyShape(call.World(), call.Subject(), index, std::move(shape))
			);
		}

		void Spawn(ScriptCall &call) {
			RequireOwnField(call);
			uint32_t shape = 0;
			const bool indexed = ToCount(call.AsNumber(0), scene::MAX_GPU_BODY_SHAPES - 1, shape);
			scene::GpuBodyCommand command;
			command.Shape = static_cast<uint8_t>(shape);
			command.Count = 1;
			command.Frame = call.AsCFrame(1);
			if (Given(call, 2)) command.Velocity = ReadVector(call, 2, "Spawn");
			if (Given(call, 3)) command.AngularVelocity = ReadVector(call, 3, "Spawn");
			if (Given(call, 4)) command.Lifetime = static_cast<float>(call.AsNumber(4));
			call.ReturnBoolean(indexed && scene::BurstGpuBodies(call.World(), call.Subject(), command));
		}

		void Burst(ScriptCall &call) {
			RequireOwnField(call);
			scene::GpuBodyCommand command;
			bool valid = ToCount(call.AsNumber(0), scene::MAX_GPU_BODIES, command.Count);
			command.Frame = call.AsCFrame(1);
			command.Region = ReadVector(call, 2, "Burst") * 0.5f;
			ReadOptions(call, 3, "Burst", [&](const std::string &name) {
				const auto read = [&](PropertyType type, void *out) {
					return call.ReadFieldProperty(3, name, type, {}, out);
				};
				if (name == "Velocity") return read(PropertyType::Vector3, &command.Velocity);
				if (name == "AngularVelocity") return read(PropertyType::Vector3, &command.AngularVelocity);
				if (name == "Spread") return read(PropertyType::Float, &command.Spread);
				if (name == "Lifetime") return read(PropertyType::Float, &command.Lifetime);
				double number = 0.0;
				if (!read(PropertyType::Double, &number)) return false;
				if (name == "Shape") {
					uint32_t shape = 0;
					valid = ToCount(number, scene::MAX_GPU_BODY_SHAPES - 1, shape) && valid;
					command.Shape = static_cast<uint8_t>(shape);
				} else if (name == "Seed") {
					valid = ToCount(number, 4'294'967'295.0, command.Seed) && valid;
				} else {
					return false;
				}
				return true;
			});
			call.ReturnBoolean(valid && scene::BurstGpuBodies(call.World(), call.Subject(), command));
		}

		void Impulse(ScriptCall &call) {
			RequireOwnField(call);
			const core::Vector3 centre = ReadVector(call, 0, "Impulse");
			const float radius = static_cast<float>(call.AsNumber(1));
			const float speed = static_cast<float>(call.AsNumber(2));
			call.ReturnBoolean(scene::PushGpuBodies(call.World(), call.Subject(), centre, radius, speed));
		}

		void ClearBodies(ScriptCall &call) {
			RequireOwnField(call);
			call.ReturnBoolean(scene::ClearGpuBodies(call.World(), call.Subject()));
		}
	}

	std::span<const InstanceMethod> BodyFieldInstanceMethods() {
		static constexpr InstanceMethod METHODS[] = {
			{"SetShape", SetShape, BODY_FIELD_CLASS},
			{"SetHull", SetHull, BODY_FIELD_CLASS},
			{"Spawn", Spawn, BODY_FIELD_CLASS},
			{"Burst", Burst, BODY_FIELD_CLASS},
			{"Impulse", Impulse, BODY_FIELD_CLASS},
			{"ClearBodies", ClearBodies, BODY_FIELD_CLASS},
		};
		return METHODS;
	}
}
