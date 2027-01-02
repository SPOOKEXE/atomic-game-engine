#pragma once

// From an editable mesh to what the mesh table takes, made away from the frame
// thread and once per content.
//
// @tier L12 · client

#include "resources/MeshDerived.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/render/resources/MeshTable.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/meshes/MorphTargets.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>

namespace engine::ecs {
	class Store;
}

namespace engine::render {
	// Everything a conversion reads. The arrays are shared with the row it was copied
	// from, so making one is cheap, and an edit of the row leaves these bytes alone.
	struct EditableSource {
		scene::EditableMesh Mesh;
		std::optional<scene::EditableMeshFit> Fit;
		std::optional<scene::MorphTargets> Morphs;
	};

	// Copies the row and what lies beside it.
	EditableSource
	EditableSourceOf(const ecs::Store &store, ecs::Entity entity, const scene::EditableMesh &mesh);

	// What one conversion made. Never written after that.
	struct ConvertedMesh {
		// Whether there is something to draw.
		bool Valid = false;
		// Why not, for a mesh that has triangles.
		std::string Refusal;
		// The mesh in the full vertex format, which automatic levels are made from.
		std::shared_ptr<const assets::MeshData> Built;
		// Whether it goes to the device as `Packed`, or as `Built` with `Derived`.
		bool UsesPacked = false;
		PackedMeshData Packed;
		MeshDerived Derived;
		// How much of it goes to the device.
		size_t Bytes = 0;
	};

	// Reads nothing but its argument, so any thread may call it.
	std::shared_ptr<const ConvertedMesh> ConvertEditableMesh(const EditableSource &source);

	// One conversion that is wanted, under way or finished.
	struct EditableConversion {
		EditableSource Source;
		// Zero for one that no other mesh may use.
		uint64_t Key = 0;
		bool Started = false;
		parallel::Arrival<std::shared_ptr<const ConvertedMesh>> Finished{"editable mesh"};
	};

	// The conversions of one uploader. A server and a client played in one program have
	// the same meshes in two worlds, and the second one gets what the first one made.
	//
	// Used by one thread, which the workers never touch.
	class EditableConversions {
	  public:
		// The conversion of a source with these very bytes when somebody still holds one,
		// or a new one that is not started.
		std::shared_ptr<EditableConversion> Want(EditableSource source);

		// Runs it on a worker, unless it runs or ran already.
		void Start(const std::shared_ptr<EditableConversion> &conversion);

		// Runs all of them on every core and returns when each is finished.
		void Finish(std::span<const std::shared_ptr<EditableConversion>> conversions);

		// Moves work along where there are no workers, and lets go of what was kept for
		// `KEPT_POLLS` calls.
		void Poll();

		// Holds a finished one for the next world that wants it, the oldest leaving when
		// there are more bytes than `limit`.
		void Keep(const std::shared_ptr<EditableConversion> &conversion, size_t limit);

		// How many conversions were started since the beginning.
		size_t Made() const {
			return Count;
		}

		// About ten seconds of two worlds at sixty frames.
		static constexpr uint64_t KEPT_POLLS = 1200;

	  private:
		struct Kept {
			std::shared_ptr<EditableConversion> Conversion;
			size_t Bytes = 0;
			uint64_t Since = 0;
		};

		size_t Count = 0;
		uint64_t Polls = 0;
		std::unordered_multimap<uint64_t, std::weak_ptr<EditableConversion>> ByKey;
		// How many keys there may be before the dead ones go.
		size_t Tidy = 256;
		std::deque<Kept> Recent;
		size_t RecentBytes = 0;
		// Last, so its destructor ends every task before the rest goes.
		parallel::TaskScope Work{
			"render.editable-mesh", parallel::TaskLane::Background, core::ProfileCategory::Assets
		};
	};
}
