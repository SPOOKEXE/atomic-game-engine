#include "RenderPipelineWorkspace.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace studio {

	namespace {
		using engine::core::Name;
		using namespace engine::graph;
		namespace ang = engine::ang;

		std::string NameIn(Name name) {
			return '"' + std::string(name.Text()) + '"';
		}

		std::string TextIn(const PipelineSet &set, Name name) {
			const PipelineDocument *document = set.Find(name);
			return document == nullptr ? std::string() : Write(*document);
		}

		// The names whose document differs between two sets.
		std::vector<Name> Differences(const PipelineSet &left, const PipelineSet &right) {
			std::vector<Name> names;
			if (left.Revision() == right.Revision()) return names;
			for (const Name name : left.Names())
				if (TextIn(left, name) != TextIn(right, name)) names.push_back(name);
			for (const Name name : right.Names())
				if (left.Find(name) == nullptr) names.push_back(name);
			return names;
		}

		void Put(PipelineSet &set, Name name, const PipelineDocument *document) {
			if (document == nullptr)
				set.Remove(name);
			else
				set.Set(name, *document);
		}

		std::string FlatText(const PipelineDocument &document, const PipelineSet &set) {
			PipelineExpansion expansion;
			PipelineDocumentError refused;
			return ExpandDocument(document, &set, expansion, refused) == PipelineDocumentStatus::Ok
					   ? Write(expansion.Flat)
					   : "refused " + refused.Reason;
		}
	}

	bool render_pipeline::AdmitsChange(
		const PipelineSet &before,
		const PipelineSet &after,
		const RenderPipelineWorkspace::Admission &admit,
		Name &refused,
		std::string &reason
	) {
		const std::vector<Name> changed = Differences(before, after);
		for (const Name name : after.Names()) {
			const PipelineDocument &document = *after.Find(name);
			const PipelineDocument *was = before.Find(name);
			const bool edited = std::find(changed.begin(), changed.end(), name) != changed.end();
			if (IsSubgraph(document)) {
				if (!edited || admit(document, after, reason)) continue;
			} else {
				if (was != nullptr && FlatText(document, after) == FlatText(*was, before)) continue;
				if (admit(document, after, reason)) continue;
				std::string ignored;
				if (!edited && was != nullptr && !admit(*was, before, ignored)) continue;
			}
			refused = name;
			return false;
		}
		return true;
	}

	bool RenderPipelineWorkspace::Open(const PipelineSet &profiles, Name document) {
		Published = Drafts = profiles;
		Types.SetLibrary(Drafts);
		Levels = {{.Document = document, .Composite = {}}};
		Above.clear();
		Held = false;
		return ShowDocument();
	}

	// Puts the last level's document on the canvas, with nothing to undo.
	bool RenderPipelineWorkspace::ShowDocument() {
		Past.clear();
		Future.clear();
		History.Clear();
		Opened = Drafts;
		Generations++;
		Pending = false;
		Traced.reset();
		const PipelineDocument *document = Types.Document(Shown());
		if (document == nullptr) {
			Graph = {};
			Basis = Current = {};
			Names = {};
			Status = "no pipeline is called " + NameIn(Shown());
			return false;
		}
		Basis = *document;
		if (!LoadRenderPipelineGraph(Basis, Graph, Status, Types)) return false;
		Types.ShowBoundary(Graph);
		if (!ReadCanvas()) return false;
		Retrace();
		return true;
	}

	// Writes the canvas into `Current` and `Drafts`.
	bool RenderPipelineWorkspace::ReadCanvas() {
		PipelineDocument document;
		RenderPipelineNames names;
		if (!SaveRenderPipelineGraph(Graph, Basis, document, Status, Types, &names)) return false;
		Current = std::move(document);
		Names = std::move(names);

		PipelineSet drafts = Opened;
		const PipelineDocument *held = Opened.Find(Shown());
		if (held == nullptr) held = BuiltinSubgraph(Shown());
		if (held == nullptr || Write(*held) != Write(Current)) {
			drafts.Set(Shown(), Current);
			render_pipeline::BoundaryRenames renames;
			for (const bool input : {true, false}) {
				auto &side = input ? renames.Inputs : renames.Outputs;
				for (const Edit &edit : Basis.Edits())
					if (edit.Kind == (input ? EditKind::Input : EditKind::Output)) side[edit.Name.Id()] = {};
				for (const RenderPipelineBoundaryPort &port : Ports(input))
					if (port.Loaded.IsValid()) side[port.Loaded.Id()] = port.Name;
			}
			render_pipeline::RebindCallers(drafts, Shown(), renames);
		}
		Drafts = std::move(drafts);
		const std::string before = TypesText();
		Types.SetLibrary(Drafts);
		if (TypesText() != before) {
			Types.ShowBoundary(Graph);
			Generations++;
		}
		return true;
	}

	void RenderPipelineWorkspace::Retrace() {
		const PipelineDocument *frame = Types.Document(Levels.front().Document);
		if (frame == nullptr) return;
		std::vector<Name> path;
		for (size_t level = 1; level < Levels.size(); level++)
			path.push_back(Levels[level].Composite);
		RenderPipelineTrace trace;
		std::string error;
		if (TraceRenderPipeline(*frame, path, Current, Graph, Names, Types, trace, error))
			Traced = std::move(trace);
		else
			Status = std::move(error);
	}

	bool RenderPipelineWorkspace::Follow(const PipelineSet &profiles) {
		if (profiles.Revision() == Published.Revision()) return false;
		const std::vector<Name> changed = Differences(Published, profiles);
		Published = profiles;
		if (changed.empty() || Levels.empty()) return false;

		// What a canvas holds back stays, except where the set has news.
		const std::string types = TypesText();
		for (const Name name : changed)
			Put(Drafts, name, profiles.Find(name));
		Types.SetLibrary(Drafts);
		const bool shown = std::any_of(changed.begin(), changed.end(), [&](Name name) {
			return std::any_of(Levels.begin(), Levels.end(), [&](const Level &level) {
				return level.Document == name;
			});
		});
		if (!shown && TypesText() == types) {
			for (const Name name : changed)
				Put(Opened, name, profiles.Find(name));
			for (std::vector<Snapshot> *steps : {&Past, &Future})
				for (Snapshot &step : *steps)
					for (const Name name : changed)
						Put(step.Opened, name, profiles.Find(name));
			if (!Pending && !Held && ReadCanvas()) Retrace();
			return false;
		}
		size_t kept = 0;
		for (; kept + 1 < Levels.size(); kept++) {
			const PipelineDocument *document = Types.Document(Levels[kept].Document);
			const Level &next = Levels[kept + 1];
			const auto names = [&](const PipelineDocument &above) {
				Name open;
				for (const Edit &edit : above.Edits()) {
					if (edit.Kind == EditKind::AddNode) open = edit.Name;
					if (edit.Kind == EditKind::Set && open == next.Composite &&
						edit.Key == Name(COMPOSITE_GRAPH_SETTING) && Name(edit.Value) == next.Document)
						return true;
				}
				return false;
			};
			if (document == nullptr || !names(*document)) break;
		}
		Levels.resize(kept + 1);
		Above.assign(kept, std::nullopt);
		ShowDocument();
		return true;
	}

	bool RenderPipelineWorkspace::Enter(const std::string &node) {
		const ang::NodeInstance *held = Graph.FindNode(node);
		const Name graph = held == nullptr ? Name{} : RenderCompositeGraph(held->Def);
		if (!graph.IsValid() || Types.Document(graph) == nullptr) {
			Status = "only a subsystem can be opened";
			return false;
		}
		if (Pending && !ReadCanvas()) return false;
		// The undo steps of a boundary edit belong to the composites that were bound
		// again with it, which the next visit starts from.
		const auto boundary = [](const PipelineDocument &document) {
			PipelineDocument lines;
			for (const Edit &edit : document.Edits())
				if (edit.Kind == EditKind::Input || edit.Kind == EditKind::Output) lines.Record(edit);
			return Write(lines);
		};
		Above.push_back(std::nullopt);
		if (boundary(Basis) == boundary(Current))
			Above.back() = Parked{
				.Basis = Basis,
				.Graph = Graph,
				.History = History,
				.Past = Past,
				.Future = Future,
				.Drafts = Drafts,
				.Text = TextIn(Drafts, Shown()),
				.Types = TypesText()
			};
		Levels.push_back({.Document = graph, .Composite = Names.Nodes.at(node)});
		return ShowDocument();
	}

	void RenderPipelineWorkspace::Leave(size_t level) {
		if (level + 1 >= Levels.size()) return;
		Levels.resize(level + 1);
		std::optional<Parked> parked = std::move(Above[level]);
		Above.resize(level);
		// The same canvas with its undo steps, when nothing below changed it.
		const bool same =
			parked.has_value() && parked->Text == TextIn(Drafts, Shown()) && parked->Types == TypesText();
		ShowDocument();
		if (!same) return;
		Basis = std::move(parked->Basis);
		Graph = std::move(parked->Graph);
		History = std::move(parked->History);
		Past = std::move(parked->Past);
		Future = std::move(parked->Future);
		// Undoing a step up here must not take back what was edited down there.
		for (const Name name : Differences(parked->Drafts, Drafts))
			for (std::vector<Snapshot> *steps : {&Past, &Future})
				for (Snapshot &step : *steps)
					if (step.Opened.Find(name) != nullptr || BuiltinSubgraph(name) != nullptr)
						Put(step.Opened, name, Drafts.Find(name));
		Types.ShowBoundary(Graph);
		ReadCanvas();
	}

	bool RenderPipelineWorkspace::ShowsBuiltin() const {
		return Drafts.Find(Shown()) == nullptr && BuiltinSubgraph(Shown()) != nullptr;
	}

	bool RenderPipelineWorkspace::ShowsCopy() const {
		return Drafts.Find(Shown()) != nullptr && BuiltinSubgraph(Shown()) != nullptr;
	}

	// The ports of every composite the canvas can hold, which is what a canvas drawn
	// earlier depends on.
	std::string RenderPipelineWorkspace::TypesText() const {
		std::string text;
		for (const RenderPipelineSubgraph &graph : Types.Subgraphs()) {
			text += std::string(graph.Graph.Text()) + '\n' + std::to_string(static_cast<int>(graph.Scope));
			for (const auto *ports : {&graph.Inputs, &graph.Outputs}) {
				text += '\n';
				for (const PortSpec &port : *ports)
					text += std::string(port.Name.Text()) + ' ' + Describe(port.Kind) + ' ';
			}
		}
		return text;
	}

	bool RenderPipelineWorkspace::HasBoundary() const {
		for (const ang::NodeInstance &node : Graph.Nodes())
			if (IsRenderBoundary(node.Def) != IsRenderBoundary(node.Id)) return false;
		return !IsSubgraph(Basis) ||
			   (Graph.FindNode(RENDER_INPUTS) != nullptr && Graph.FindNode(RENDER_OUTPUTS) != nullptr);
	}

	void RenderPipelineWorkspace::Edited() {
		Future.clear();
		Pending = true;
		if (Types.ShowBoundary(Graph)) Generations++;
	}

	bool RenderPipelineWorkspace::Apply(std::span<const ang::Edit> edits, bool amend) {
		ang::EditResult result = Graph.Apply(edits);
		if (!result.Ok) {
			Status = std::move(result.Error);
			return false;
		}
		if (amend)
			History.Amend(std::move(result.Record));
		else
			History.Record(std::move(result.Record));
		Edited();
		return true;
	}

	void RenderPipelineWorkspace::Record(std::vector<ang::EditRecord> records) {
		if (records.empty()) return;
		if (HasBoundary()) {
			History.Record(std::move(records));
			Edited();
			return;
		}
		for (auto record = records.rbegin(); record != records.rend(); ++record)
			Graph.Apply(std::span<const ang::Edit>(record->Inverse));
		Status = "a subgraph has one Inputs and one Outputs node; add and remove their ports instead";
		Generations++;
	}

	bool RenderPipelineWorkspace::Undo() {
		if (History.CanUndo()) {
			if (!History.Undo(Graph)) return false;
			Pending = true;
			if (Types.ShowBoundary(Graph)) Generations++;
			return true;
		}
		if (Past.empty()) return false;
		Snapshot now{.Opened = Opened, .Basis = Basis, .Graph = Graph, .History = History};
		Snapshot then = std::move(Past.back());
		Past.pop_back();
		Future.push_back(std::move(now));
		Opened = std::move(then.Opened);
		Basis = std::move(then.Basis);
		Graph = std::move(then.Graph);
		History = std::move(then.History);
		Types.SetLibrary(Opened);
		Types.ShowBoundary(Graph);
		Generations++;
		Pending = true;
		return true;
	}

	bool RenderPipelineWorkspace::Redo() {
		if (History.CanRedo()) {
			if (!History.Redo(Graph)) return false;
			Pending = true;
			if (Types.ShowBoundary(Graph)) Generations++;
			return true;
		}
		if (Future.empty()) return false;
		Snapshot now{.Opened = Opened, .Basis = Basis, .Graph = Graph, .History = History};
		Snapshot then = std::move(Future.back());
		Future.pop_back();
		Past.push_back(std::move(now));
		Opened = std::move(then.Opened);
		Basis = std::move(then.Basis);
		Graph = std::move(then.Graph);
		History = std::move(then.History);
		Types.SetLibrary(Opened);
		Types.ShowBoundary(Graph);
		Generations++;
		Pending = true;
		return true;
	}

	std::vector<RenderPipelineBoundaryPort> RenderPipelineWorkspace::Ports(bool input) const {
		const ang::NodeInstance *node = Graph.FindNode(input ? RENDER_INPUTS : RENDER_OUTPUTS);
		return node == nullptr ? std::vector<RenderPipelineBoundaryPort>{} : RenderBoundaryPorts(*node);
	}

	// Writes a side's ports as one step. Wires of `from` move to `to`, or go when
	// that is invalid.
	bool RenderPipelineWorkspace::SetPorts(
		bool input, const std::vector<RenderPipelineBoundaryPort> &ports, Name from, Name to, bool amend
	) {
		const char *node = input ? RENDER_INPUTS : RENDER_OUTPUTS;
		if (Graph.FindNode(node) == nullptr) {
			Status = "only a subgraph has ports";
			return false;
		}
		std::set<std::string> seen;
		for (const RenderPipelineBoundaryPort &port : ports) {
			if (!port.Name.IsValid() || port.Name.Text().empty()) {
				Status = "a port needs a name";
				return false;
			}
			if (!seen.emplace(port.Name.Text()).second) {
				Status =
					std::string("there is already an ") + (input ? "input " : "output ") + NameIn(port.Name);
				return false;
			}
		}
		std::vector<ang::Edit> edits;
		std::vector<ang::Edit> rewired;
		if (from.IsValid() && from != to)
			for (const ang::Link &link : Graph.Links()) {
				if ((input ? link.FromNode : link.ToNode) != node ||
					(input ? link.FromPort : link.ToPort) != from.Text())
					continue;
				edits.push_back(ang::edit::RemoveLink{link});
				ang::Link moved = link;
				(input ? moved.FromPort : moved.ToPort) = std::string(to.Text());
				if (to.IsValid()) rewired.push_back(ang::edit::AddLink{moved});
			}
		edits.push_back(SetRenderBoundaryPorts(node, ports));
		edits.insert(edits.end(), rewired.begin(), rewired.end());
		return Apply(edits, amend);
	}

	bool RenderPipelineWorkspace::AddPort(bool input, Name name) {
		std::vector<RenderPipelineBoundaryPort> ports = Ports(input);
		ports.push_back({.Name = name});
		return SetPorts(input, ports, {}, {}, false);
	}

	bool RenderPipelineWorkspace::RemovePort(bool input, Name name) {
		std::vector<RenderPipelineBoundaryPort> ports = Ports(input);
		std::erase_if(ports, [&](const RenderPipelineBoundaryPort &port) { return port.Name == name; });
		return SetPorts(input, ports, name, {}, false);
	}

	bool RenderPipelineWorkspace::ChangePort(
		bool input, Name name, const RenderPipelineBoundaryPort &port, bool amend
	) {
		std::vector<RenderPipelineBoundaryPort> ports = Ports(input);
		for (RenderPipelineBoundaryPort &held : ports)
			if (held.Name == name) {
				const Name loaded = held.Loaded;
				held = port;
				held.Loaded = loaded;
			}
		return SetPorts(input, ports, name, port.Name, amend);
	}

	bool RenderPipelineWorkspace::MakeSubsystem(std::span<const std::string> nodes, Name name) {
		if (!ReadCanvas()) return false;
		PipelineSet set = Drafts;
		PipelineDocument document;
		std::string error;
		if (!render_pipeline::MakeSubsystem(Graph, Basis, nodes, name, set, document, error)) {
			Status = std::move(error);
			return false;
		}
		Snapshot before{.Opened = Opened, .Basis = Basis, .Graph = Graph, .History = History};
		std::vector<Snapshot> past = std::move(Past);
		set.Set(Shown(), document);
		Drafts = std::move(set);
		Types.SetLibrary(Drafts);
		ShowDocument();
		past.push_back(std::move(before));
		Past = std::move(past);
		Pending = true;
		Status = "made " + NameIn(name) + " from " + std::to_string(nodes.size()) +
				 (nodes.size() == 1 ? " pass" : " passes");
		return true;
	}

	bool RenderPipelineWorkspace::Expand(const std::string &node) {
		if (!ReadCanvas()) return false;
		const auto name = Names.Nodes.find(node);
		PipelineDocument document;
		std::string error;
		if (name == Names.Nodes.end() ||
			!render_pipeline::ExpandComposite(Current, Drafts, name->second, document, error)) {
			Status = error.empty() ? "only a subsystem can be expanded" : std::move(error);
			return false;
		}
		const Name expanded = name->second;
		Snapshot before{.Opened = Opened, .Basis = Basis, .Graph = Graph, .History = History};
		std::vector<Snapshot> past = std::move(Past);
		Drafts.Set(Shown(), document);
		Types.SetLibrary(Drafts);
		ShowDocument();
		past.push_back(std::move(before));
		Past = std::move(past);
		Pending = true;
		Status = "expanded " + NameIn(expanded);
		return true;
	}

	RenderPipelineWorkspace::SaveResult
	RenderPipelineWorkspace::Save(PipelineSet &profiles, const Admission &admit) {
		Pending = false;
		Held = true;
		if (Levels.empty()) {
			Status = "no pipeline is open";
			return SaveResult::Refused;
		}
		if (!ReadCanvas()) return SaveResult::Refused;

		const std::vector<Name> changed = Differences(profiles, Drafts);
		if (changed.empty()) {
			Held = false;
			Retrace();
			return SaveResult::Unchanged;
		}
		Name refused;
		std::string reason;
		if (!render_pipeline::AdmitsChange(profiles, Drafts, admit, refused, reason)) {
			Status = refused == Shown() ? std::move(reason) : NameIn(refused) + ": " + reason;
			return SaveResult::Refused;
		}

		const bool copied = profiles.Find(Shown()) == nullptr && ShowsCopy();
		for (const Name name : changed)
			Put(profiles, name, Drafts.Find(name));
		Published = profiles;
		Held = false;
		Status = copied ? "copied the built-in " + NameIn(Shown()) + " into this game and saved it"
						: "saved " + std::string(Shown().Text());
		Retrace();
		return SaveResult::Saved;
	}
}
