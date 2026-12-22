#include <engine/script/Traceback.hpp>

#include <algorithm>

namespace engine::script {
	namespace {
		// Cuts text at a character and not inside one.
		std::string_view Cut(std::string_view text, size_t most) {
			if (text.size() <= most) return text;
			while (most > 0 && (static_cast<unsigned char>(text[most]) & 0xC0) == 0x80)
				most--;
			return text.substr(0, most);
		}

		std::string Place(const TraceStep &step) {
			std::string place = step.Source;
			if (step.Line > 0) place += ":" + std::to_string(step.Line);
			if (step.Line > 0 && step.Column > 0) place += ":" + std::to_string(step.Column);
			return place;
		}

		// Where a label is, counting only the newest of its name.
		std::optional<size_t> LabelIn(const std::vector<TraceStep> &steps, std::string_view name) {
			const auto found = std::ranges::find_if(steps, [&](const TraceStep &step) {
				return step.Kind == TraceStepKind::Label && step.Name == name;
			});
			return found != steps.end() ? std::optional<size_t>(found - steps.begin()) : std::nullopt;
		}

		std::string NoLabel(std::string_view name, const char *where) {
			return "no label '" + std::string(Cut(name, FrameLabels::MAXIMUM_NAME)) + "' in " + where;
		}

		TraceStep Gap(size_t left, uint32_t depth) {
			TraceStep gap;
			gap.Kind = TraceStepKind::Gap;
			gap.Name = std::to_string(left) + " steps left out";
			gap.Depth = depth;
			return gap;
		}
	}

	std::string_view Describe(TraceStepKind kind) {
		switch (kind) {
		case TraceStepKind::Frame:
			return "Frame";
		case TraceStepKind::Label:
			return "Label";
		case TraceStepKind::Start:
			return "Start";
		case TraceStepKind::Stop:
			return "Stop";
		case TraceStepKind::Gap:
			return "Gap";
		}
		return "Frame";
	}

	void Traceback::Say(std::string_view message) {
		Message = std::string(Cut(message, MAXIMUM_MESSAGE));
	}

	std::string Traceback::Text() const {
		std::string text;
		if (Message.has_value()) text = *Message + "\n";
		for (const TraceStep &step : Steps) {
			text.append(step.Depth * size_t{2}, ' ');
			switch (step.Kind) {
			case TraceStepKind::Frame:
				if (Style == TraceStyle::JavaScript) {
					text += "    at " + (step.Name.empty() ? "<anonymous>" : step.Name) + " (" + Place(step) +
							")";
				} else {
					text += Place(step);
					if (!step.Name.empty()) text += " function " + step.Name;
				}
				break;
			case TraceStepKind::Label:
				text += Style == TraceStyle::JavaScript
							? "    at label " + step.Name + " (" + Place(step) + ")"
							: Place(step) + " label " + step.Name;
				break;
			case TraceStepKind::Start:
				text += "--- start " + step.Name;
				break;
			case TraceStepKind::Stop:
				text += "--- stop " + step.Name;
				break;
			case TraceStepKind::Gap:
				text += "... " + step.Name;
				break;
			}
			text += '\n';
		}
		return text;
	}

	std::string Traceback::Insert(
		const Traceback &other,
		uint32_t mark,
		const std::optional<TracePlace> &at,
		const std::optional<std::string> &from,
		const std::optional<std::string> &to
	) {
		size_t below = Steps.empty() ? 0 : Steps.size() - 1;
		if (at.has_value()) {
			if (const auto *name = std::get_if<std::string>(&*at)) {
				const std::optional<size_t> found = LabelIn(Steps, *name);
				if (!found.has_value()) return NoLabel(*name, "the traceback it goes in");
				below = *found;
			} else {
				const size_t number = std::get<size_t>(*at);
				if (number < 1 || number > Steps.size())
					return "step " + std::to_string(number) + " is not in the traceback, which has " +
						   std::to_string(Steps.size());
				below = number - 1;
			}
		} else if (mark != 0) {
			// The outermost copy of a frame is the real one. The rest came with
			// something inserted.
			std::optional<size_t> found;
			for (size_t index = 0; index < Steps.size(); index++) {
				const TraceStep &step = Steps[index];
				if (step.Mark == mark && (!found.has_value() || step.Depth < Steps[*found].Depth))
					found = index;
			}
			if (found.has_value()) below = *found;
		}
		// Never inside a block's own first line.
		const uint32_t depth =
			Steps.empty() ? 0 : Steps[below].Depth + (Steps[below].Kind == TraceStepKind::Start ? 1 : 0);

		// Innermost is newest, so the steps since a label come before it.
		size_t first = 0;
		size_t last = other.Steps.size();
		if (to.has_value()) {
			const std::optional<size_t> found = LabelIn(other.Steps, *to);
			if (!found.has_value()) return NoLabel(*to, "the traceback being inserted");
			first = *found;
		}
		if (from.has_value()) {
			const std::optional<size_t> found = LabelIn(other.Steps, *from);
			if (!found.has_value()) return NoLabel(*from, "the traceback being inserted");
			last = *found + 1;
		}
		if (first >= last && first < other.Steps.size())
			return "the stop label is older than the start label";

		std::string title = "traceback";
		if (from.has_value() && to.has_value())
			title = *from + " to " + *to;
		else if (from.has_value())
			title = "since " + *from;
		else if (to.has_value())
			title = "until " + *to;
		else if (other.Message.has_value() && !other.Message->empty())
			title = std::string(
				Cut(std::string_view(*other.Message).substr(0, other.Message->find('\n')),
					FrameLabels::MAXIMUM_NAME)
			);

		std::vector<TraceStep> block(other.Steps.begin() + first, other.Steps.begin() + last);
		uint32_t base = UINT32_MAX;
		uint32_t deepest = 0;
		for (const TraceStep &step : block) {
			base = std::min(base, step.Depth);
			deepest = std::max(deepest, step.Depth);
		}
		if (block.empty()) base = 0;
		const size_t room = MAXIMUM_STEPS - std::min(MAXIMUM_STEPS, Steps.size());
		if (room < 3) return "the traceback is full";
		const size_t wanted = block.size();
		if (depth + 1 + (deepest - std::min(base, deepest)) > MAXIMUM_DEPTH)
			block.clear();
		else if (block.size() + 2 > room)
			block.resize(room - 3);
		for (TraceStep &step : block)
			step.Depth += depth + 1 - base;
		if (block.size() < wanted) {
			// The cut may leave a block open, so every one is closed by the gap.
			block.push_back(Gap(wanted - block.size(), depth + 1));
		}

		TraceStep edge;
		edge.Kind = TraceStepKind::Start;
		edge.Name = title;
		edge.Thread = wanted > 0 ? other.Steps[first].Thread : std::string();
		edge.Depth = depth;
		block.insert(block.begin(), edge);
		edge.Kind = TraceStepKind::Stop;
		block.push_back(std::move(edge));
		const auto position = Steps.begin() + std::min(below + 1, Steps.size());
		Steps.insert(position, std::make_move_iterator(block.begin()), std::make_move_iterator(block.end()));
		return {};
	}

	size_t Traceback::Bytes() const {
		// A short string keeps its text inside the step.
		const auto heap = [](const std::string &text) {
			return text.capacity() > sizeof(std::string) ? text.capacity() : size_t{0};
		};
		size_t bytes = sizeof(Traceback) + Steps.capacity() * sizeof(TraceStep);
		if (Message.has_value()) bytes += heap(*Message);
		for (const TraceStep &step : Steps)
			bytes += heap(step.Source) + heap(step.Name) + heap(step.Thread);
		return bytes;
	}

	void
	FrameLabels::Add(const void *thread, uint64_t place, uint32_t mark, std::string_view name, int32_t line) {
		const std::pair key{thread, place};
		if (Frames.size() >= MAXIMUM_FRAMES && !Frames.contains(key))
			Frames.erase(std::ranges::min_element(Frames, {}, [](const auto &entry) {
				return entry.second.Order;
			}));
		Frame &frame = Frames[key];
		if (frame.Mark != mark) frame = {mark, ++LastOrder, {}};
		const std::string_view kept = Cut(name, MAXIMUM_NAME);
		std::erase_if(frame.Labels, [&](const Label &label) { return label.Name == kept; });
		if (frame.Labels.size() >= MAXIMUM_PER_FRAME) frame.Labels.erase(frame.Labels.begin());
		std::string text(kept);
		// One label is one line.
		std::ranges::replace_if(
			text, [](char character) { return character == '\n' || character == '\r'; }, ' '
		);
		frame.Labels.push_back({std::move(text), line});
	}

	const std::vector<FrameLabels::Label> *
	FrameLabels::Of(const void *thread, uint64_t place, uint32_t mark) const {
		if (Frames.empty() || mark == 0) return nullptr;
		const auto found = Frames.find({thread, place});
		return found != Frames.end() && found->second.Mark == mark ? &found->second.Labels : nullptr;
	}

	void FrameLabels::Drop(const void *thread) {
		if (Frames.empty()) return;
		Frames.erase(Frames.lower_bound({thread, 0}), Frames.upper_bound({thread, UINT64_MAX}));
	}

	void AddFrame(Traceback &traceback, TraceStep frame, const std::vector<FrameLabels::Label> *labels) {
		traceback.Steps.push_back(std::move(frame));
		if (labels == nullptr) return;
		const size_t owner = traceback.Steps.size() - 1;
		// The newest is the nearest to where the frame is now.
		for (size_t index = labels->size(); index > 0; index--) {
			TraceStep mark;
			mark.Kind = TraceStepKind::Label;
			mark.Source = traceback.Steps[owner].Source;
			mark.Thread = traceback.Steps[owner].Thread;
			mark.Name = (*labels)[index - 1].Name;
			mark.Line = (*labels)[index - 1].Line;
			traceback.Steps.push_back(std::move(mark));
		}
	}
}
