#include "UpdatesModel.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>

namespace studio {
	namespace {
		using engine::core::DeltaCount;
		using engine::core::DeltaNode;
		using engine::core::DeltaProfile;
		using engine::core::DeltaSample;
		using engine::core::DeltaSource;
		using engine::core::DeltaVerdict;
		using engine::core::DeltaView;
		using engine::core::FrameStatistic;

		// Half a pixel in a chart of a thousand.
		constexpr double NARROWEST_BAR = 0.0005;

		bool PathMatches(std::string_view path, std::string_view wanted) {
			const auto same = [](unsigned char left, unsigned char right) {
				return std::tolower(left) == std::tolower(right);
			};
			return std::search(path.begin(), path.end(), wanted.begin(), wanted.end(), same) != path.end();
		}
	}

	const char *GetUpdatesMeasureName(UpdatesMeasure measure) {
		switch (measure) {
		case UpdatesMeasure::Calls:
			return "calls";
		case UpdatesMeasure::Rows:
			return "rows";
		case UpdatesMeasure::Wasted:
			return "wasted rows";
		case UpdatesMeasure::Count:
			break;
		}
		return "?";
	}

	uint64_t MeasureUpdates(const DeltaCount &count, UpdatesMeasure measure) {
		switch (measure) {
		case UpdatesMeasure::Calls:
			return count.Hits;
		case UpdatesMeasure::Rows:
			return count.Visited;
		case UpdatesMeasure::Wasted:
			// A place may find more new than it looked at, such as rows it made.
			return count.Visited - std::min(count.Changed, count.Visited);
		case UpdatesMeasure::Count:
			break;
		}
		return 0;
	}

	float UpdatesFigures::NewShare() const {
		if (Count.Visited == 0) return -1.0f;
		return static_cast<float>(static_cast<double>(Count.Changed) / static_cast<double>(Count.Visited));
	}

	void HeldUpdates::Take(size_t frames) {
		DeltaProfile::Read(Scratch);
		Places = Scratch.Sources.size();
		Frames = frames;
		Counts.clear();
		Counts.reserve((STATISTICS + Frames) * Places);
		const auto keep = [this](const DeltaView &view) {
			DeltaProfile::Read(Scratch, view);
			for (const DeltaSource &source : Scratch.Sources)
				Counts.push_back(source.Shown);
		};
		for (size_t statistic = 0; statistic < STATISTICS; statistic++)
			keep({.Statistic = static_cast<FrameStatistic>(statistic)});
		for (size_t back = 0; back < Frames; back++)
			keep({.FramesBack = back});
	}

	void HeldUpdates::Show(DeltaSample &into, const DeltaView &view) const {
		const bool frame = view.Statistic == FrameStatistic::Raw;
		const size_t block = frame ? STATISTICS + view.FramesBack : static_cast<size_t>(view.Statistic);
		const bool kept = into.Sources.size() == Places && (!frame || view.FramesBack < Frames) &&
						  Counts.size() == (STATISTICS + Frames) * Places;
		for (size_t index = 0; index < into.Sources.size(); index++)
			into.Sources[index].Shown = kept ? Counts[block * Places + index] : DeltaCount{};
	}

	bool UpdatesModel::Refresh() {
		Unread = true;
		return Rebuild();
	}

	bool UpdatesModel::Rebuild() {
		if (!Paused && (Unread || Choices.Statistic != Built.Statistic)) {
			DeltaProfile::Read(Read, {.Statistic = Choices.Statistic});
			Stale |= Read.ClosedFrames != BuiltFrames;
		}
		Unread = false;
		Stale |= Choices != Built;
		if (Stale) {
			if (Paused)
				History.Show(
					Read,
					{.Statistic = Choices.Statistic,
					 .FramesBack = Held < Read.Frames.size() ? Read.Frames.size() - 1 - Held : 0}
				);
			BuildTree();
			BuildLayout();
			Built = Choices;
			BuiltFrames = Read.ClosedFrames;
		}
		const bool rebuilt = Stale || LinesStale;
		if (rebuilt) BuildLines();
		Stale = LinesStale = false;
		return rebuilt;
	}

	void UpdatesModel::Reset() {
		DeltaProfile::Reset();
		GoLive();
	}

	void UpdatesModel::Pause() {
		if (Paused) return;
		// The last draw's reading may be a frame old, and the frames copied must be
		// those the strip shows.
		DeltaProfile::Read(Read, {.Statistic = Choices.Statistic});
		History.Take(Read.Frames.size());
		Paused = true;
		Stale = true;
	}

	void UpdatesModel::Hold(size_t frame) {
		if (frame >= Read.Frames.size()) return;
		// Counted from the reset, because every frame that closes moves the bars.
		const uint64_t number = Read.ClosedFrames - (Read.Frames.size() - 1 - frame);
		Pause();
		const uint64_t back = Read.ClosedFrames - std::min(number, Read.ClosedFrames);
		if (Read.Frames.empty()) return;
		Held = Read.Frames.size() - 1 - static_cast<size_t>(std::min<uint64_t>(back, Read.Frames.size() - 1));
		Choices.Statistic = FrameStatistic::Raw;
		Stale = true;
	}

	void UpdatesModel::GoLive() {
		Paused = false;
		Held = NEWEST;
		Stale = Unread = true;
	}

	void UpdatesModel::SetStatistic(FrameStatistic statistic) {
		Choices.Statistic = statistic;
		Held = NEWEST;
		Stale = true;
	}

	void UpdatesModel::BuildTree() {
		Total = {};
		SuspectCount = 0;
		const bool filtered = !Choices.Filter.empty() || Choices.SuspectsOnly;
		Kept.Sources.clear();
		Kept.ClosedFrames = Read.ClosedFrames;
		for (const DeltaSource &source : Read.Sources) {
			Total += source.Shown;
			const bool suspect = engine::core::JudgeDelta(source, Read.ClosedFrames) != DeltaVerdict::None;
			SuspectCount += suspect ? 1 : 0;
			if (filtered && (suspect || !Choices.SuspectsOnly) && PathMatches(source.Name, Choices.Filter))
				Kept.Sources.push_back(source);
		}
		const DeltaSample &from = filtered ? Kept : Read;
		Tree = engine::core::BuildDeltaTree(from);

		Rows = 1;
		Facts.assign(Tree.size(), {});
		for (uint32_t index = 0; index < Tree.size(); index++) {
			const DeltaNode &node = Tree[index];
			NodeFacts &facts = Facts[index];
			facts.Value = MeasureUpdates(node.Own, Choices.Measure);
			facts.End = index + 1;
			facts.Group = node.Parent == DeltaNode::NO_PARENT ? index : Facts[node.Parent].Group;
			Rows = std::max(Rows, node.Depth + 2);
			if (!node.IsSource) continue;
			const auto source = std::lower_bound(
				from.Sources.begin(),
				from.Sources.end(),
				std::string_view(node.Path),
				[](const DeltaSource &left, std::string_view path) { return left.Name < path; }
			);
			if (source == from.Sources.end() || source->Name != node.Path) continue;
			facts.Streak = facts.OwnStreak = source->Streak;
			facts.HasRows = facts.OwnHasRows = source->HasRows;
			facts.OwnRanIn = static_cast<float>(
				static_cast<double>(source->ActiveFrames) /
				static_cast<double>(std::max<uint64_t>(Read.ClosedFrames, 1))
			);
		}
		// Children come after their parent, so from the back each is complete when it is
		// added to the one above.
		for (uint32_t index = static_cast<uint32_t>(Tree.size()); index-- > 0;) {
			if (Tree[index].Parent == DeltaNode::NO_PARENT) continue;
			const NodeFacts &facts = Facts[index];
			NodeFacts &above = Facts[Tree[index].Parent];
			above.Value += facts.Value;
			above.End = std::max(above.End, facts.End);
			above.Streak = std::max(above.Streak, facts.Streak);
			above.HasRows |= facts.HasRows;
		}
	}

	void UpdatesModel::BuildLayout() {
		Layout.clear();
		uint32_t zoomed = Choices.Zoom.empty() ? NO_NODE : Find(Choices.Zoom);
		uint64_t whole = 0;
		if (zoomed != NO_NODE) {
			whole = Facts[zoomed].Value;
		} else {
			for (uint32_t index = 0; index < Tree.size(); index = Facts[index].End)
				whole += Facts[index].Value;
		}
		if (whole == 0 && zoomed == NO_NODE) return;

		Layout.push_back({WHOLE_FRAME, 0, 0.0f, 1.0f});
		if (zoomed != NO_NODE) {
			const size_t first = Layout.size();
			for (uint32_t above = zoomed; above != NO_NODE; above = Tree[above].Parent)
				Layout.push_back({above, Tree[above].Depth + 1, 0.0f, 1.0f});
			std::reverse(Layout.begin() + static_cast<ptrdiff_t>(first), Layout.end());
			// Nothing of it ran in this frame: it stays on show, with nothing below.
			if (whole == 0) return;
		}

		// Where the next child of each node starts.
		Cursors.assign(Tree.size(), 0.0);
		double rootCursor = 0.0;
		const uint32_t end = zoomed == NO_NODE ? static_cast<uint32_t>(Tree.size()) : Facts[zoomed].End;
		for (uint32_t index = zoomed == NO_NODE ? 0 : zoomed + 1; index < end;) {
			const uint32_t parent = Tree[index].Parent;
			double &cursor = parent == NO_NODE ? rootCursor : Cursors[parent];
			const double left = cursor;
			const double width = static_cast<double>(Facts[index].Value) / static_cast<double>(whole);
			cursor += width;
			if (width < NARROWEST_BAR) {
				index = Facts[index].End;
				continue;
			}
			Cursors[index] = left;
			Layout.push_back(
				{index, Tree[index].Depth + 1, static_cast<float>(left), static_cast<float>(width)}
			);
			index++;
		}
	}

	void UpdatesModel::BuildLines() {
		Order.clear();
		if (IsTree()) {
			const bool folds = CanFold();
			for (uint32_t index = 0; index < Tree.size();) {
				Order.push_back(index);
				index = folds && IsFolded(index) ? Facts[index].End : index + 1;
			}
			return;
		}
		for (uint32_t index = 0; index < Tree.size(); index++)
			if (Tree[index].IsSource) Order.push_back(index);
		const auto figure = [this](uint32_t node) -> double {
			const UpdatesFigures figures = FiguresOf(node, true);
			switch (Choices.Order) {
			case UpdatesOrder::Calls:
				return static_cast<double>(figures.Count.Hits);
			case UpdatesOrder::Rows:
				return static_cast<double>(figures.Count.Visited);
			case UpdatesOrder::New:
				return static_cast<double>(figures.Count.Changed);
			case UpdatesOrder::NewShare:
				return static_cast<double>(figures.NewShare());
			case UpdatesOrder::RanIn:
				return static_cast<double>(figures.RanIn);
			case UpdatesOrder::Streak:
				return static_cast<double>(figures.Streak);
			case UpdatesOrder::Verdict:
				return static_cast<double>(figures.Verdict);
			case UpdatesOrder::Place:
				break;
			}
			return 0.0;
		};
		// Equal figures keep the order of the names.
		std::stable_sort(Order.begin(), Order.end(), [&](uint32_t left, uint32_t right) {
			return Choices.Ascending ? figure(left) < figure(right) : figure(right) < figure(left);
		});
	}

	uint32_t UpdatesModel::Find(std::string_view path) const {
		const auto found = std::find_if(Tree.begin(), Tree.end(), [path](const DeltaNode &node) {
			return node.Path == path;
		});
		return found == Tree.end() ? NO_NODE : static_cast<uint32_t>(std::distance(Tree.begin(), found));
	}

	std::string_view UpdatesModel::GroupOf(uint32_t node) const {
		return Tree[Facts[node].Group].Label;
	}

	UpdatesFigures UpdatesModel::FiguresOf(uint32_t node, bool own) const {
		const DeltaNode &shown = Tree[node];
		const NodeFacts &facts = Facts[node];
		return {
			.Count = own ? shown.Own : shown.Shown,
			.HasRows = own ? facts.OwnHasRows : facts.HasRows,
			.RanIn = own ? facts.OwnRanIn : shown.ActiveShare,
			.Streak = own ? facts.OwnStreak : facts.Streak,
			.Verdict = shown.Verdict,
		};
	}

	void UpdatesModel::SetFolded(uint32_t node, bool folded) {
		if (folded)
			Folded.insert(Tree[node].Path);
		else
			Folded.erase(Tree[node].Path);
		LinesStale = true;
	}

	void UpdatesModel::Select(std::string_view path) {
		SelectedPath = path;
	}

	void UpdatesModel::Reveal(std::string_view path) {
		for (size_t dot = path.find('.'); dot != std::string_view::npos; dot = path.find('.', dot + 1)) {
			const auto folded = Folded.find(path.substr(0, dot));
			if (folded == Folded.end()) continue;
			Folded.erase(folded);
			LinesStale = true;
		}
	}

	bool UpdatesModel::HoldsPath(std::string_view above, std::string_view path) {
		return above.empty() ||
			   (path.starts_with(above) && (path.size() == above.size() || path[above.size()] == '.'));
	}

	void UpdatesModel::ZoomOut() {
		const size_t dot = Choices.Zoom.rfind('.');
		Choices.Zoom.resize(dot == std::string::npos ? 0 : dot);
	}
}
