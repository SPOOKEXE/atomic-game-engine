#include "RenderPipelineWorkspace.hpp"

#include <engine/graph/SubgraphAssets.hpp>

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
			Captions = {};
			Status = "no pipeline is called " + NameIn(Shown());
			return false;
		}
		Basis = *document;
		// A canvas shows the ports a subgraph has now. The document keeps the older
		// wiring, which runs the same, until something here is saved.
		size_t migrated = 0;
		std::string stays;
		for (const SubgraphInstance &composite : CompositesOf(Basis)) {
			const PipelineDocument *inner = Types.Document(composite.Graph);
			if (composite.WiredFor != 0 && inner != nullptr && composite.WiredFor < VersionOf(*inner) &&
				MigrateComposite(Basis, &Drafts, composite.Path, stays))
				migrated++;
		}
		if (!LoadRenderPipelineGraph(Basis, Graph, Status, Types)) return false;
		Types.ShowBoundary(Graph);
		if (!ReadCanvas()) return false;
		Retrace();
		if (migrated > 0)
			Status = std::to_string(migrated) + (migrated == 1 ? " composite" : " composites") +
					 " brought to the version its subgraph has now";
		return true;
	}

	// Writes the canvas into `Current` and `Drafts`.
	bool RenderPipelineWorkspace::ReadCanvas() {
		PipelineDocument document;
		RenderPipelineNames names;
		if (!SaveRenderPipelineGraph(Graph, Basis, document, Status, Types, &names)) return false;
		Current = std::move(document);
		Names = std::move(names);
		Captions = RenderLayersOf(Current, Names);

		PipelineSet drafts = Opened;
		const PipelineDocument *held = Opened.Find(Shown());
		if (held == nullptr) held = BuiltinDocument(Shown());
		if (held == nullptr || Write(*held) != Write(Current)) {
			drafts.Set(Shown(), Current);
			render_pipeline::RebindCallers(drafts, Opened, Shown(), Names.Boundary);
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
		Used.clear();
		if (IsSubgraph(Current))
			for (const Name name : FrameNames(Drafts))
				for (SubgraphInstance &instance : InstancesIn(Drafts, name, *Drafts.Find(name)))
					if (instance.Graph == Shown()) Used.push_back(std::move(instance));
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
					if (step.Opened.Find(name) != nullptr || BuiltinDocument(name) != nullptr)
						Put(step.Opened, name, Drafts.Find(name));
		Types.ShowBoundary(Graph);
		ReadCanvas();
	}

	bool RenderPipelineWorkspace::ShowsBuiltin() const {
		return Drafts.Find(Shown()) == nullptr && BuiltinDocument(Shown()) != nullptr;
	}

	bool RenderPipelineWorkspace::ShowsCopy() const {
		return Drafts.Find(Shown()) != nullptr && BuiltinDocument(Shown()) != nullptr;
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
			for (const SubgraphParameter &parameter : graph.Parameters)
				text += '\n' + std::string(parameter.Spec.Name.Text()) + '=' + parameter.Spec.Default;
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
		set.Set(Shown(), document);
		Replace(std::move(set));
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
		PipelineSet set = Drafts;
		set.Set(Shown(), document);
		Replace(std::move(set));
		Status = "expanded " + NameIn(expanded);
		return true;
	}

	bool RenderPipelineWorkspace::EditLayers(const LayerChange &change, std::string done) {
		if (!ReadCanvas()) return false;
		PipelineDocument document = Current;
		std::string error;
		if (!change(document, Drafts, error)) {
			Status = std::move(error);
			return false;
		}
		PipelineExpansion expansion;
		PipelineDocumentError refused;
		if (ExpandDocument(document, &Drafts, expansion, refused) == PipelineDocumentStatus::BadLayer) {
			Status = std::move(refused.Reason);
			return false;
		}
		PipelineSet set = Drafts;
		set.Set(Shown(), std::move(document));
		Replace(std::move(set));
		Status = std::move(done);
		return true;
	}

	std::string RenderPipelineWorkspace::CanvasNode(Name node) const {
		for (const auto &[id, name] : Names.Nodes)
			if (name == node) return id;
		return {};
	}

	Name RenderPipelineWorkspace::FreeNodeName(std::string base) const {
		// A name inside a composite counts: taking it would rename that node.
		PipelineExpansion expansion;
		PipelineDocumentError ignored;
		ExpandDocument(Current, &Drafts, expansion, ignored);
		Name name(base);
		for (uint32_t suffix = 2; !CanvasNode(name).empty() || expansion.NodeSources.contains(name.Id());
			 suffix++)
			name = Name(base + "." + std::to_string(suffix));
		return name;
	}

	// Shows other documents in place of the canvas's, as one step.
	void RenderPipelineWorkspace::Replace(PipelineSet drafts) {
		Snapshot before{.Opened = Opened, .Basis = Basis, .Graph = Graph, .History = History};
		std::vector<Snapshot> past = std::move(Past);
		Drafts = std::move(drafts);
		Types.SetLibrary(Drafts);
		ShowDocument();
		past.push_back(std::move(before));
		Past = std::move(past);
		Pending = true;
	}

	std::vector<RenderPipelineWorkspace::Exposed> RenderPipelineWorkspace::Parameters() const {
		std::vector<Exposed> parameters;
		for (const Edit &edit : Current.Edits())
			if (edit.Kind == EditKind::Parameter) parameters.push_back({edit.Name, edit.Target, edit.Key});
		return parameters;
	}

	// Writes the shown subgraph with its parameters edited, and its callers with it.
	bool RenderPipelineWorkspace::SetParameters(PipelineDocument document, std::span<const Renamed> renames) {
		// First, because a line about a name that went is refused without its new one.
		RecordRenames(document, "parameter", renames);
		PipelineExpansion expansion;
		PipelineDocumentError refused;
		if (ExpandDocument(document, &Drafts, expansion, refused) == PipelineDocumentStatus::BadParameter) {
			Status = std::move(refused.Reason);
			return false;
		}
		PipelineSet set = Drafts;
		set.Set(Shown(), std::move(document));
		RenderPipelineBoundaryRenames changed;
		for (const Renamed &rename : renames)
			changed.Parameters[rename.Was.Id()] = rename.Now;
		if (!renames.empty()) render_pipeline::RebindCallers(set, Drafts, Shown(), changed);
		Replace(std::move(set));
		return true;
	}

	bool RenderPipelineWorkspace::Expose(const std::string &node, Name setting, Name name) {
		if (!ReadCanvas()) return false;
		const auto held = Names.Nodes.find(node);
		if (held == Names.Nodes.end() || !IsSubgraph(Current)) {
			Status = "only a setting inside a subgraph can be exposed";
			return false;
		}
		PipelineDocument document = Current;
		document.Record({.Kind = EditKind::Parameter, .Name = name, .Target = held->second, .Key = setting});
		if (!SetParameters(std::move(document), {})) return false;
		Status = "a composite can set " + NameIn(name) + " now";
		return true;
	}

	bool RenderPipelineWorkspace::RenameParameter(Name name, Name now) {
		if (!ReadCanvas()) return false;
		const std::vector<Exposed> parameters = Parameters();
		const auto is = [](Name wanted) {
			return [wanted](const Exposed &parameter) { return parameter.Name == wanted; };
		};
		if (!now.IsValid() || now.Text().empty() ||
			std::none_of(parameters.begin(), parameters.end(), is(name)) ||
			std::any_of(parameters.begin(), parameters.end(), is(now))) {
			Status = "a parameter needs a name no other one has";
			return false;
		}
		PipelineDocument document;
		for (Edit edit : Current.Edits()) {
			if (edit.Kind == EditKind::Parameter && edit.Name == name) edit.Name = now;
			document.Record(std::move(edit));
		}
		const Renamed rename{name, now};
		return SetParameters(std::move(document), {&rename, 1});
	}

	bool RenderPipelineWorkspace::RemoveParameter(Name name) {
		if (!ReadCanvas()) return false;
		PipelineDocument document;
		for (const Edit &edit : Current.Edits())
			if (edit.Kind != EditKind::Parameter || edit.Name != name) document.Record(edit);
		const Renamed rename{name, {}};
		return SetParameters(std::move(document), {&rename, 1});
	}

	std::vector<Name> RenderPipelineWorkspace::RevisionsOf(Name graph) const {
		std::string_view base = graph.Text();
		if (IsPublishedName(graph)) base = base.substr(0, base.rfind('@'));
		const std::string prefix = std::string(base) + '@';
		std::vector<Name> revisions;
		for (const RenderPipelineSubgraph &held : Types.Subgraphs())
			if (held.Graph == Name(base) ||
				(IsPublishedName(held.Graph) && held.Graph.Text().starts_with(prefix)))
				revisions.push_back(held.Graph);
		return revisions;
	}

	bool RenderPipelineWorkspace::RaiseVersion() {
		if (!ReadCanvas()) return false;
		if (!IsSubgraph(Current)) {
			Status = "only a subgraph has a version";
			return false;
		}
		const uint32_t version = VersionOf(Current) + 1;
		PipelineDocument document;
		document.Record({.Kind = EditKind::Version, .Number = version});
		for (const Edit &edit : Current.Edits())
			if (edit.Kind != EditKind::Version) document.Record(edit);
		PipelineSet set = Drafts;
		set.Set(Shown(), std::move(document));
		Replace(std::move(set));
		Status = NameIn(Shown()) + " is version " + std::to_string(version) + " now";
		return true;
	}

	bool RenderPipelineWorkspace::UseRevision(const std::string &node, Name graph) {
		if (!ReadCanvas()) return false;
		const auto held = Names.Nodes.find(node);
		PipelineDocument document = Current;
		std::string error = "only a subsystem has a revision";
		if (held == Names.Nodes.end() || !MigrateComposite(document, &Drafts, held->second, error, graph)) {
			Status = std::move(error);
			return false;
		}
		PipelineSet set = Drafts;
		set.Set(Shown(), std::move(document));
		Replace(std::move(set));
		Status = NameIn(held->second) + " uses " + NameIn(graph) + " now";
		return true;
	}

	RenderPipelineWorkspace::SaveResult
	RenderPipelineWorkspace::Save(PipelineSet &profiles, const PipelineAdmission &admit) {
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
		const ReplacementPlan plan = PlanReplacement(profiles, Drafts, admit);
		if (!plan) {
			Status = plan.Refused == Shown() ? plan.Reason : NameIn(plan.Refused) + ": " + plan.Reason;
			return SaveResult::Refused;
		}

		const bool copied = profiles.Find(Shown()) == nullptr && ShowsCopy();
		for (const Name name : changed)
			Put(profiles, name, Drafts.Find(name));
		Published = profiles;
		Held = false;
		Status = copied ? "copied the built-in " + NameIn(Shown()) + " into this game and saved it"
						: "saved " + std::string(Shown().Text());
		if (!plan.Touched.empty()) Status += ", which changes " + plan.Summary();
		Retrace();
		return SaveResult::Saved;
	}
}
