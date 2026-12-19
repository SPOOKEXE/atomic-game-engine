// See `ClothMethods.hpp`.

#include "ClothMethods.hpp"

#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/deform/StrandSystem.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/script/ScriptCall.hpp>

#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <vector>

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

	namespace {
		ScriptValue VectorList(std::span<const core::Vector3> vectors) {
			ScriptValue out(ValueTag::Array);
			out.Items.reserve(vectors.size());
			for (const core::Vector3 &v : vectors) {
				ScriptValue item(ValueTag::Vector3);
				item.Vector = v;
				out.Items.push_back(std::move(item));
			}
			return out;
		}

		void RequireStrand(ScriptCall &call, const char *method) {
			if (call.World().Get<scene::ClothStrand>(call.Subject()) == nullptr)
				call.Raise((std::string(method) + " needs a ClothStrand").c_str());
		}
	}

	void StrandSetPoints(ScriptCall &call) {
		RequireStrand(call, "SetPoints");
		ScriptValue list;
		CodecStatus why = CodecStatus::Ok;
		if (!call.ReadValue(0, list, why) || (list.Tag != ValueTag::Array && list.Tag != ValueTag::Map) ||
			!list.Entries.empty())
			call.Raise("SetPoints: points must be a list of Vector3s");
		if (list.Items.size() > scene::STRAND_CAPACITY) call.Raise("SetPoints: at most 64 points");
		std::vector<core::Vector3> points;
		for (const ScriptValue &item : list.Items) {
			if (item.Tag != ValueTag::Vector3) call.Raise("SetPoints: points must be a list of Vector3s");
			points.push_back(item.Vector);
		}
		(void)scene::SetStrandPoints(call.World(), call.Subject(), points);
		call.ReturnNil();
	}

	void StrandGetPoints(ScriptCall &call) {
		RequireStrand(call, "GetPoints");
		call.ReturnValue(VectorList(scene::StrandPointsOf(call.World(), call.Subject())));
	}

	void ClothGetParticles(ScriptCall &call) {
		if (call.World().Get<scene::ClothStrand>(call.Subject())) {
			const auto particles = deform::StrandParticlesOf(call.World(), call.Subject());
			call.ReturnValue(VectorList(particles ? *particles : std::span<const core::Vector3>()));
			return;
		}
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

	void ClothGetParticleUVs(ScriptCall &call) {
		RequireLattice(call, "GetParticleUVs");
		ScriptValue out(ValueTag::Array);
		const std::vector<core::Vector2> uvs = deform::ParticleUVsOf(call.World(), call.Subject());
		out.Items.reserve(uvs.size());
		for (const core::Vector2 &uv : uvs) {
			ScriptValue item(ValueTag::Vector3);
			item.Vector = core::Vector3(uv.X, uv.Y, 0.0f);
			out.Items.push_back(std::move(item));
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
		bool IsBody(const ecs::Store &world, ecs::Entity e) {
			return world.Get<scene::SoftBody>(e) != nullptr || world.Get<scene::MeshSoftBody>(e) != nullptr ||
				   world.Get<scene::MeshCloth>(e) != nullptr || world.Get<scene::SoftTissue>(e) != nullptr;
		}

		void RequireBody(ScriptCall &call, const char *method) {
			if (!IsBody(call.World(), call.Subject()))
				call.Raise((std::string(method) + " needs a SoftBody, MeshSoftBody or MeshCloth").c_str());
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
		call.ReturnNumber(
			double(deform::Poke(call.World(), call.Subject(), point, radius, VectorArgument(call, 2)))
		);
	}

	namespace {
		ScriptValue Number(double value) {
			ScriptValue out(ValueTag::Number);
			out.Number = value;
			return out;
		}

		void ReturnOptionalVector(ScriptCall &call, const std::optional<core::Vector3> &vector) {
			if (vector)
				ReturnVector(call, *vector);
			else
				call.ReturnNil();
		}

		uint32_t Vertex(ScriptCall &call, size_t argument) {
			const double value = call.AsNumber(argument);
			if (!(value >= 0.0) || value > 4294967295.0 || std::floor(value) != value)
				call.Raise("vertex must be a whole number from 0");
			return uint32_t(value);
		}
	}

	void ClothGetParticleVelocity(ScriptCall &call) {
		RequireLattice(call, "GetParticleVelocity");
		const uint32_t column = Index(call, 0, "column"), row = Index(call, 1, "row");
		ReturnOptionalVector(call, deform::ParticleVelocity(call.World(), call.Subject(), column, row));
	}

	void ClothFindNearestParticle(ScriptCall &call) {
		RequireLattice(call, "FindNearestParticle");
		const auto nearest =
			deform::FindNearestParticle(call.World(), call.Subject(), VectorArgument(call, 0));
		if (!nearest) {
			call.ReturnNil();
			return;
		}
		ScriptValue out(ValueTag::Map);
		out.Entries.emplace_back("Column", Number(nearest->Column));
		out.Entries.emplace_back("Row", Number(nearest->Row));
		out.Entries.emplace_back("Distance", Number(nearest->Distance));
		call.ReturnValue(out);
	}

	void ClothPinParticle(ScriptCall &call) {
		RequireLattice(call, "PinParticle");
		const uint32_t column = Index(call, 0, "column"), row = Index(call, 1, "row");
		call.ReturnBoolean(
			deform::Pin(call.World(), call.Subject(), column, row, call.OptionalBoolean(2, true))
		);
	}

	void SoftBodyFindNearestVertex(ScriptCall &call) {
		RequireBody(call, "FindNearestVertex");
		const auto nearest = deform::FindNearestVertex(call.World(), call.Subject(), VectorArgument(call, 0));
		if (!nearest) {
			call.ReturnNil();
			return;
		}
		ScriptValue out(ValueTag::Map);
		out.Entries.emplace_back("Vertex", Number(nearest->Vertex));
		out.Entries.emplace_back("Distance", Number(nearest->Distance));
		call.ReturnValue(out);
	}

	void SoftBodyGetVertexVelocity(ScriptCall &call) {
		RequireBody(call, "GetVertexVelocity");
		ReturnOptionalVector(call, deform::VertexVelocity(call.World(), call.Subject(), Vertex(call, 0)));
	}

	void SoftBodyPlaceVertex(ScriptCall &call) {
		RequireBody(call, "PlaceVertex");
		const uint32_t vertex = Vertex(call, 0);
		call.ReturnBoolean(
			deform::PlaceVertex(call.World(), call.Subject(), vertex, VectorArgument(call, 1))
		);
	}

	void SoftBodyPinVertex(ScriptCall &call) {
		RequireBody(call, "PinVertex");
		const uint32_t vertex = Vertex(call, 0);
		call.ReturnBoolean(
			deform::PinVertex(call.World(), call.Subject(), vertex, call.OptionalBoolean(1, true))
		);
	}

	void SoftBodyGetVolumeRatio(ScriptCall &call) {
		RequireBody(call, "GetVolumeRatio");
		if (const auto ratio = deform::VolumeRatio(call.World(), call.Subject()))
			call.ReturnNumber(*ratio);
		else
			call.ReturnNil();
	}

	void TissueGetLatticeNodes(ScriptCall &call) {
		if (call.World().Get<scene::SoftTissue>(call.Subject()) == nullptr)
			call.Raise("GetLatticeNodes needs a SoftTissue");
		const double region = call.AsNumber(0);
		ScriptValue out(ValueTag::Array);
		if (region >= 0.0)
			if (const auto nodes = deform::TissueLatticeNodes(call.World(), call.Subject(), size_t(region)))
				for (const core::Vector3 &p : *nodes) {
					ScriptValue item(ValueTag::Vector3);
					item.Vector = p;
					out.Items.push_back(std::move(item));
				}
		call.ReturnValue(out);
	}

	void TissueSetRestOffsets(ScriptCall &call) {
		if (call.World().Get<scene::SoftTissue>(call.Subject()) == nullptr)
			call.Raise("SetRestOffsets needs a SoftTissue");
		const double region = call.AsNumber(0);
		const core::Vector3 direction = VectorArgument(call, 1);
		ScriptValue list;
		CodecStatus why;
		if (!call.ReadValue(2, list, why) || list.Tag != ValueTag::Array)
			call.Raise("SetRestOffsets needs a list of Vector3 offsets");
		std::vector<core::Vector3> offsets;
		for (const ScriptValue &item : list.Items) {
			if (item.Tag != ValueTag::Vector3) call.Raise("SetRestOffsets needs a list of Vector3 offsets");
			offsets.push_back(item.Vector);
		}
		call.ReturnBoolean(
			region >= 0.0 && deform::SetTissueRestOffsets(
								 call.World(), call.Subject(), size_t(region), direction, std::move(offsets)
							 )
		);
	}

	void DeformGetTornCount(ScriptCall &call) {
		ecs::Store &world = call.World();
		if (world.Get<scene::ClothLattice>(call.Subject()))
			call.ReturnNumber(double(deform::TornLinks(world, call.Subject())));
		else if (world.Get<scene::ClothStrand>(call.Subject()))
			call.ReturnNumber(double(deform::TornSegments(world, call.Subject())));
		else if (IsBody(world, call.Subject()))
			call.ReturnNumber(double(deform::TornEdges(world, call.Subject())));
		else
			call.Raise("GetTornCount needs a ClothLattice, ClothStrand, SoftBody or MeshSoftBody");
	}

	void DeformMend(ScriptCall &call) {
		ecs::Store &world = call.World();
		if (world.Get<scene::ClothLattice>(call.Subject()))
			call.ReturnNumber(double(deform::Mend(world, call.Subject())));
		else if (IsBody(world, call.Subject()))
			call.ReturnNumber(double(deform::MendSoftBody(world, call.Subject())));
		else
			call.Raise("Mend needs a ClothLattice, SoftBody or MeshSoftBody");
	}

	void ClothGetPieces(ScriptCall &call) {
		if (call.World().Get<scene::ClothGroup>(call.Subject()) == nullptr)
			call.Raise("GetPieces needs a ClothGroup");
		ScriptValue out(ValueTag::Array);
		for (const deform::ClothPiece &piece : deform::PiecesOf(call.World(), call.Subject())) {
			ScriptValue entry(ValueTag::Map);
			ScriptValue held(piece.Held ? ValueTag::True : ValueTag::False);
			held.Boolean = piece.Held;
			entry.Entries.emplace_back("Id", Number(piece.Id));
			entry.Entries.emplace_back("Held", std::move(held));
			entry.Entries.emplace_back("Particles", Number(double(piece.Particles)));
			entry.Entries.emplace_back("Stretch", Number(piece.Stretch));
			out.Items.push_back(std::move(entry));
		}
		call.ReturnValue(out);
	}

	void ClothGetParticlePieces(ScriptCall &call) {
		RequireLattice(call, "GetParticlePieces");
		ScriptValue out(ValueTag::Array);
		if (const auto particles = deform::ParticlesOf(call.World(), call.Subject()))
			for (const uint32_t piece : particles->Pieces)
				out.Items.push_back(Number(piece == deform::NO_PIECE ? -1.0 : double(piece)));
		call.ReturnValue(out);
	}

	void ClothDropPiece(ScriptCall &call) {
		if (call.World().Get<scene::ClothGroup>(call.Subject()) == nullptr)
			call.Raise("DropPiece needs a ClothGroup");
		const double id = call.AsNumber(0);
		// Not a whole number a particle could be named by: no piece's id.
		if (!(id >= 0.0) || id >= double(deform::NO_PIECE) || std::floor(id) != id) {
			call.ReturnBoolean(false);
			return;
		}
		call.ReturnBoolean(deform::DropPiece(call.World(), call.Subject(), uint32_t(id)));
	}

	void ClothGetStretch(ScriptCall &call) {
		RequireLattice(call, "GetStretch");
		ScriptValue out(ValueTag::Array);
		for (const float share : deform::StretchOf(call.World(), call.Subject()))
			out.Items.push_back(Number(share));
		call.ReturnValue(out);
	}

	void DeformReset(ScriptCall &call) {
		ecs::Store &world = call.World();
		if (world.Get<scene::ClothLattice>(call.Subject()) || world.Get<scene::ClothGroup>(call.Subject()))
			call.ReturnBoolean(deform::ResetCloth(world, call.Subject()));
		else if (world.Get<scene::ClothStrand>(call.Subject()))
			call.ReturnBoolean(deform::ResetStrands(world, call.Subject()));
		else if (IsBody(world, call.Subject()))
			call.ReturnBoolean(deform::ResetSoftBody(world, call.Subject()));
		else
			call.Raise("Reset needs a ClothGroup, ClothLattice, ClothStrand, SoftBody or MeshSoftBody");
	}
}
