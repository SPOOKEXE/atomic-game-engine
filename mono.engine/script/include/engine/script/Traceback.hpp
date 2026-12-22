#pragma once

// What `debug.traceback` returns, and the labels `debug.addlabel` leaves.
//
// Both languages build a `Traceback` from their own frames and wrap it in a
// value of their own. Everything else is here: the text, joining one to
// another, and the rule for where a block goes.
//
// @tier L9 · shared

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace engine::script {

	// What one line of a traceback is.
	enum class TraceStepKind : uint8_t {
		// A function that was running.
		Frame,
		// A `debug.addlabel` mark in the frame above it.
		Label,
		// The first and the last line of a block `traceback.insert` put in.
		Start,
		Stop,
		// Lines that were left out to keep the size bounded.
		Gap,
	};

	// The name a script reads for a kind.
	std::string_view Describe(TraceStepKind kind);

	// One line, innermost first.
	struct TraceStep {
		TraceStepKind Kind = TraceStepKind::Frame;
		// The script path, or `[C]` or `native` for the engine's own functions.
		std::string Source;
		// The function's name, a label's, or a block's title.
		std::string Name;
		// The thread it ran on.
		std::string Thread;
		// Zero when unknown.
		int32_t Line = 0;
		int32_t Column = 0;
		// How many blocks it is inside.
		uint32_t Depth = 0;
		// Names the live call this was, so a later insert can find its own. Zero
		// for a step that is not a frame.
		uint32_t Mark = 0;
	};

	// How a frame is written, which is each VM's own habit.
	enum class TraceStyle : uint8_t {
		// `path:line function name`
		Luau,
		// `    at name (path:line:column)`
		JavaScript,
	};

	// A step a script points at: a label's name, or a number counted from one.
	using TracePlace = std::variant<std::string, size_t>;

	// A message and the steps under it.
	class Traceback {
	  public:
		// The most steps one holds. What does not fit is a `Gap`.
		static constexpr size_t MAXIMUM_STEPS = 2000;
		// How many frames a capture keeps from the inside and from the outside.
		static constexpr size_t INNER_FRAMES = 400;
		static constexpr size_t OUTER_FRAMES = 100;
		// The most blocks inside each other.
		static constexpr uint32_t MAXIMUM_DEPTH = 16;
		// The most bytes of a message.
		static constexpr size_t MAXIMUM_MESSAGE = 16 * 1024;

		explicit Traceback(TraceStyle style = TraceStyle::Luau) : Style(style) {}

		std::optional<std::string> Message;
		std::vector<TraceStep> Steps;

		// Sets the message, cut to `MAXIMUM_MESSAGE` bytes.
		void Say(std::string_view message);

		// The whole thing as text, each step on its own line.
		std::string Text() const;

		// Copies `other` in below one step, between a start and a stop line.
		//
		// @param other The one to copy, which may be this one.
		// @param mark  The call that is inserting. The block goes below its
		//              frame, or at the end when this holds no such frame.
		// @param at    Instead, the step to put it below.
		// @param from  Copies only the steps since this label of `other`.
		// @param to    Copies only the steps up to this label of `other`.
		// @return Empty, or why nothing was inserted.
		std::string Insert(
			const Traceback &other,
			uint32_t mark,
			const std::optional<TracePlace> &at,
			const std::optional<std::string> &from,
			const std::optional<std::string> &to
		);

		// About how many bytes this holds, for the runtime's budget.
		size_t Bytes() const;

	  private:
		TraceStyle Style;
	};

	// The labels of live frames, for one runtime.
	//
	// A frame carries a mark, a number its VM clears when the call ends, so a
	// label can never be read through a later call. One place on one thread's
	// stack holds one entry, so a dead frame's labels go when the next labelled
	// call runs there, when the thread goes, or when the table is full.
	class FrameLabels {
	  public:
		// One label a script put on a frame, and the line it did so from.
		struct Label {
			std::string Name;
			int32_t Line = 0;
		};

		// The most labels one frame keeps. The oldest goes first.
		static constexpr size_t MAXIMUM_PER_FRAME = 32;
		// The most frames with labels. The oldest goes first.
		static constexpr size_t MAXIMUM_FRAMES = 1024;
		// The most bytes of a label's name.
		static constexpr size_t MAXIMUM_NAME = 120;

		// @param limit The largest mark the VM's frames can carry.
		explicit FrameLabels(uint32_t limit) : Limit(limit) {}

		// A number no recent frame carries.
		uint32_t NextMark() {
			LastMark = LastMark >= Limit ? 1 : LastMark + 1;
			return LastMark;
		}

		// Sets a label, or moves one of the same name to the current line.
		//
		// @param thread The thread, by address.
		// @param place  Where on its stack the frame is.
		// @param mark   What the frame carries.
		void Add(const void *thread, uint64_t place, uint32_t mark, std::string_view name, int32_t line);

		// A frame's labels, oldest first, or null.
		const std::vector<Label> *Of(const void *thread, uint64_t place, uint32_t mark) const;

		// Forgets a thread.
		void Drop(const void *thread);

		bool Empty() const {
			return Frames.empty();
		}

	  private:
		struct Frame {
			uint32_t Mark = 0;
			// When its first label was set.
			uint64_t Order = 0;
			std::vector<Label> Labels;
		};

		std::map<std::pair<const void *, uint64_t>, Frame> Frames;
		uint32_t Limit;
		uint32_t LastMark = 0;
		uint64_t LastOrder = 0;
	};

	// Adds one frame and its labels to a capture.
	//
	// @param labels The frame's, or null.
	void AddFrame(Traceback &traceback, TraceStep frame, const std::vector<FrameLabels::Label> *labels);
}
