#pragma once

// The frame graph spans a script opens with `debug.profilebegin`.
//
// A span belongs to the script thread that opened it and never outlives the
// host entry it was opened in, so an unbalanced script cannot leave the frame
// graph's scope tree open.
//
// @tier L9 · shared

#include <engine/core/FrameGraph.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace engine::script {

	// The open spans of one runtime, innermost last.
	class ProfileSpans {
	  public:
		// Most spans one runtime keeps open. They live outside the VM's memory limit.
		static constexpr size_t MAXIMUM_OPEN = 256;

		// Opens a span.
		//
		// @param label The span's name, copied.
		// @param thread The script thread, by address.
		// @param depth The host entry the thread runs inside.
		// @return `false` when `MAXIMUM_OPEN` spans are open.
		bool Begin(std::string_view label, const void *thread, uint32_t depth) {
			if (Open.size() >= MAXIMUM_OPEN) return false;
			Span span{nullptr, thread, depth};
			if (core::FrameGraph::RecordsOnThisThread())
				span.Scope = std::make_unique<core::FrameGraph::CopiedScope>(
					"script.profile", label, core::ProfileCategory::Script
				);
			Open.push_back(std::move(span));
			return true;
		}

		// Closes the newest span of one thread in one host entry, and any other
		// thread's span still open inside it. Nothing open is ignored, as Roblox does.
		void End(const void *thread, uint32_t depth) {
			for (size_t index = Open.size(); index > 0 && Open[index - 1].Depth == depth; index--) {
				if (Open[index - 1].Thread != thread) continue;
				CloseTo(index - 1);
				return;
			}
		}

		// Closes every span opened at `depth` or deeper, as a host entry ends.
		void CloseFrom(uint32_t depth) {
			size_t keep = Open.size();
			while (keep > 0 && Open[keep - 1].Depth >= depth)
				keep--;
			CloseTo(keep);
		}

		// Whether no span is open.
		bool Empty() const {
			return Open.empty();
		}

	  private:
		struct Span {
			// Null when the frame graph was not recording.
			std::unique_ptr<core::FrameGraph::CopiedScope> Scope;
			const void *Thread = nullptr;
			uint32_t Depth = 0;
		};

		// Innermost first, which is the order the frame graph needs.
		void CloseTo(size_t count) {
			while (Open.size() > count)
				Open.pop_back();
		}

		std::vector<Span> Open;
	};
}
