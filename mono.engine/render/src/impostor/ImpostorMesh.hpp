#pragma once

// What an impostor has to know of a mesh before it is drawn: a number for its content
// and the box that squeezes it into the atlas. Both take every vertex, so a mesh is read
// a piece at a time.
//
// @tier L12 · client

#include <engine/render/resources/MeshTable.hpp>

#include <glm/vec3.hpp>

#include <cstddef>
#include <cstdint>

namespace engine::render {
	// What squeezes a mesh into the atlas's space: its middle, and the half box
	// that puts its furthest vertex one away.
	struct ImpostorBox {
		glm::vec3 Centre{0.0f};
		glm::vec3 Half{1.0f};
	};

	// Reads a mesh, which has to stay the same until it is done.
	class ImpostorMeshReader {
	  public:
		// Looks at about `most` more vertices, or as much of the indices, and takes what it
		// looked at off `most`.
		//
		// @return Whether all of it is read.
		bool Read(const MeshTable &meshes, const MeshEntry &mesh, size_t &most);

		// Once all of it is read.
		//@{
		const ImpostorBox &Box() const {
			return Squeeze;
		}
		// One for equal meshes, whatever they are called and whoever has them: their
		// geometry, their shader channels and what each run wears. Never zero.
		uint64_t Content() const {
			return Sum;
		}
		//@}

	  private:
		void Begin(const MeshEntry &mesh);
		void Add(const void *from, size_t bytes);

		ImpostorBox Squeeze;
		size_t Vertex = 0, Index = 0;
		uint64_t Sum = 0;
		// Of the furthest vertex so far, squared.
		float Furthest = 0.0f;
		bool Begun = false;
	};
}
