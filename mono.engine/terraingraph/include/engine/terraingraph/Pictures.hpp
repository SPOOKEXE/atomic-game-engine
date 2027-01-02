#pragma once

// Pictures of what a graph gives, for editors and scripts.
//
// @tier L6 · shared

#include <engine/terraingraph/Program.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace engine::terraingraph {
	// The largest side of a picture, in places.
	inline constexpr uint32_t MAXIMUM_PICTURE = 2048;

	// The square of the world that a picture shows, seen from above. Rows run along x, and the
	// first has the least z.
	struct PictureFrame {
		// Its middle, and metres from one side to the other.
		double X = 0.0, Z = 0.0, Wide = 1024.0;
		// Places along a side.
		uint32_t Side = 128;
		// For an output in space: the height it is cut at.
		double Y = 0.0;

		bool operator==(const PictureFrame &) const = default;
	};

	// The numbers of one output over a frame, and the least and most of them.
	struct Picture {
		PictureFrame Frame;
		std::vector<float> Values;
		float Low = 0.0f, High = 0.0f;
		// Of the output it shows and of nothing else.
		uint64_t Signature = 0;
		// Why there is none, or empty.
		std::string Error;
	};

	// Works one out on the thread that asks, or over the workers when `spread`.
	Picture Draw(const Program &land, size_t output, const PictureFrame &frame, bool spread = false);

	// How numbers become colours.
	enum class PictureStyle : uint8_t {
		// Black for the least number and white for the most.
		Tone,
		// Hills with light from the north-west, and height as tone.
		Relief,
		// The same, with water under zero.
		Map,
	};
	// Writes `Side * Side` pixels of red, green, blue and alpha bytes.
	void Paint(const Picture &picture, PictureStyle style, std::span<uint8_t> out);

	// Draws the nodes of an editor's graph beside its frames. All calls from one thread.
	//
	// A node keeps its last picture until a newer one is there, so nothing flashes while somebody
	// drags a number, and nothing is done for a node that nobody asks for.
	class NodePictures {
	  public:
		NodePictures();
		~NodePictures();
		NodePictures(const NodePictures &) = delete;
		NodePictures &operator=(const NodePictures &) = delete;

		// The document that the next calls are about. Nothing happens when it is the same.
		//
		// @param sources Kept until every picture made with it is done.
		void Show(std::string text, uint64_t seed, std::shared_ptr<const SourceResolver> sources);
		// Draws everything again though the document is the same, because a source has changed.
		void Refresh();
		// What is known of a node's output now, and has it drawn when that is not of this document
		// and frame. Ask each frame for what is on the screen.
		//
		// @param port Empty is its first.
		// @return Null until there is a first one.
		const Picture *Ask(std::string_view node, std::string_view port, const PictureFrame &frame);
		// Takes what is done. Once a frame.
		//
		// @return How many pictures are new.
		size_t Poll();
		// Waits for everything that was asked for, for tests and captures.
		void Finish();
		// How many are being drawn now.
		size_t Busy() const;

	  private:
		struct State;
		std::unique_ptr<State> Held;
	};
}
