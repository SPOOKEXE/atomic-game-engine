// See `ClothMethods.hpp`.

#include "ClothMethods.hpp"

#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/script/ScriptCall.hpp>

#include <cmath>
#include <string>

namespace engine::script {

	namespace {
		void RequireLattice(ScriptCall &call, const char *method) {
			if (call.World().Get<scene::ClothLattice>(call.Subject()) == nullptr)
				call.Raise((std::string(method) + " needs a ClothLattice").c_str());
		}

		uint32_t Index(ScriptCall &call, size_t argument, const char *what) {
			const double value = call.AsNumber(argument);
			if (!(value >= 0.0) || value > 65535.0 || std::floor(value) != value)
				call.Raise((std::string(what) + " must be a whole number from 0").c_str());
			return uint32_t(value);
		}

		core::Vector3 VectorArgument(ScriptCall &call, size_t argument) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadValue(argument, value, why) || value.Tag != ValueTag::Vector3)
				call.Raise(("argument " + std::to_string(argument + 1) + " must be a Vector3").c_str());
			return value.Vector;
		}

		void ReturnVector(ScriptCall &call, const core::Vector3 &vector) {
			ScriptValue value(ValueTag::Vector3);
			value.Vector = vector;
			call.ReturnValue(value);
		}
	}

	void ClothGetParticles(ScriptCall &call) {
		RequireLattice(call, "GetParticles");
		ScriptValue out(ValueTag::Array);
		if (const auto particles = deform::ParticlesOf(call.World(), call.Subject())) {
			out.Items.reserve(particles->Positions.size());
			for (const core::Vector3 &p : particles->Positions) {
				ScriptValue item(ValueTag::Vector3);
				item.Vector = p;
				out.Items.push_back(std::move(item));
			}
		}
		call.ReturnValue(out);
	}

	void ClothGetParticle(ScriptCall &call) {
		RequireLattice(call, "GetParticle");
		const uint32_t column = Index(call, 0, "column"), row = Index(call, 1, "row");
		const auto particles = deform::ParticlesOf(call.World(), call.Subject());
		if (!particles || column >= particles->Columns || row >= particles->Rows) {
			call.ReturnNil();
			return;
		}
		ReturnVector(call, particles->Positions[size_t(row) * particles->Columns + column]);
	}

	void ClothPushParticle(ScriptCall &call) {
		RequireLattice(call, "PushParticle");
		const uint32_t column = Index(call, 0, "column"), row = Index(call, 1, "row");
		call.ReturnBoolean(deform::Push(call.World(), call.Subject(), column, row, VectorArgument(call, 2)));
	}

	void ClothPlaceParticle(ScriptCall &call) {
		RequireLattice(call, "PlaceParticle");
		const uint32_t column = Index(call, 0, "column"), row = Index(call, 1, "row");
		call.ReturnBoolean(deform::Place(call.World(), call.Subject(), column, row, VectorArgument(call, 2)));
	}

	namespace {
		void RequireBody(ScriptCall &call, const char *method) {
			if (call.World().Get<scene::SoftBody>(call.Subject()) == nullptr)
				call.Raise((std::string(method) + " needs a SoftBody").c_str());
		}
	}

	void SoftBodyGetDeformedVertices(ScriptCall &call) {
		RequireBody(call, "GetDeformedVertices");
		ScriptValue out(ValueTag::Array);
		if (const auto vertices = deform::DeformedVertices(call.World(), call.Subject())) {
			for (const core::Vector3 &p : *vertices) {
				ScriptValue item(ValueTag::Vector3);
				item.Vector = p;
				out.Items.push_back(std::move(item));
			}
		}
		call.ReturnValue(out);
	}

	void SoftBodyGetDisplacements(ScriptCall &call) {
		RequireBody(call, "GetDisplacements");
		ScriptValue out(ValueTag::Array);
		if (const auto give = deform::Displacements(call.World(), call.Subject())) {
			for (const float d : *give) {
				ScriptValue item(ValueTag::Number);
				item.Number = d;
				out.Items.push_back(std::move(item));
			}
		}
		call.ReturnValue(out);
	}

	void SoftBodyPoke(ScriptCall &call) {
		RequireBody(call, "Poke");
		const core::Vector3 point = VectorArgument(call, 0);
		const float radius = float(call.AsNumber(1));
		call.ReturnNumber(double(deform::Poke(call.World(), call.Subject(), point, radius, VectorArgument(call, 2))));
	}
}
