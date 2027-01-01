#include "ImageComposer.hpp"

#include "ImageComposerGraph.hpp"

#include <engine/assets/ContentPolicy.hpp>
#include <engine/bake/ImageGraph.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/imagegraph/AngGraph.hpp>
#include <engine/ui/NodeGraphPainter.hpp>

#include <algorithm>
#include <assetc/ImageGraph.hpp>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <imgui.h>
#include <system_error>
#include <type_traits>

namespace studio {
	namespace {
		using namespace engine::imagegraph;
		constexpr size_t HISTORY = 64;
		std::string ImageComposerDiagnosticMessage(const Diagnostic &diagnostic) {
			return diagnostic.Node.empty() ? diagnostic.Message : diagnostic.Node + ": " + diagnostic.Message;
		}
		ImageComposerSnapshot Snapshot(const ImageComposerState &state) {
			return {
				state.Graph,
				state.Outputs,
				state.SelectedOutput,
				state.SourceRoot,
				state.Parameters,
				state.Bindings,
				state.Storage
			};
		}
		bool SameGraph(const engine::ang::Graph &left, const engine::ang::Graph &right) {
			const auto a = left.Nodes();
			const auto b = right.Nodes();
			if (a.size() != b.size() ||
				!std::equal(
					left.Links().begin(), left.Links().end(), right.Links().begin(), right.Links().end()
				))
				return false;
			for (size_t i = 0; i < a.size(); ++i)
				if (a[i].Id != b[i].Id || a[i].Def != b[i].Def || a[i].Params != b[i].Params ||
					a[i].Position.X != b[i].Position.X || a[i].Position.Y != b[i].Position.Y ||
					a[i].Bypassed != b[i].Bypassed || a[i].Group != b[i].Group)
					return false;
			return true;
		}
		bool Same(const ImageComposerSnapshot &left, const ImageComposerSnapshot &right) {
			if (!SameGraph(left.Graph, right.Graph) || left.SelectedOutput != right.SelectedOutput ||
				left.Outputs.size() != right.Outputs.size() || left.SourceRoot != right.SourceRoot ||
				left.Parameters.size() != right.Parameters.size() ||
				left.Bindings.size() != right.Bindings.size() || left.Storage != right.Storage)
				return false;
			for (size_t i = 0; i < left.Outputs.size(); ++i)
				if (left.Outputs[i].Name != right.Outputs[i].Name ||
					left.Outputs[i].Node != right.Outputs[i].Node ||
					left.Outputs[i].Space != right.Outputs[i].Space ||
					left.Outputs[i].Format != right.Outputs[i].Format)
					return false;
			for (size_t i = 0; i < left.Parameters.size(); ++i)
				if (left.Parameters[i].Name != right.Parameters[i].Name ||
					left.Parameters[i].Default != right.Parameters[i].Default)
					return false;
			for (size_t i = 0; i < left.Bindings.size(); ++i)
				if (left.Bindings[i].Node != right.Bindings[i].Node ||
					left.Bindings[i].Property != right.Bindings[i].Property ||
					left.Bindings[i].Input != right.Bindings[i].Input)
					return false;
			return true;
		}
		void Restore(ImageComposerState &state, const ImageComposerSnapshot &saved) {
			// Native graph copies retain document identities and incomplete editing state.
			state.Graph = saved.Graph;
			state.Outputs = saved.Outputs;
			state.Parameters = saved.Parameters;
			state.Bindings = saved.Bindings;
			state.Storage = saved.Storage;
			state.SelectedOutput = saved.SelectedOutput;
			if (state.SourceRoot != saved.SourceRoot) ReloadImageComposerSources(state);
			state.SourceRoot = saved.SourceRoot;
			ImageComposerCanvas(state).Select({});
			ImageComposerCanvas(state).GraphChanged();
			state.Attempt.clear();
		}

		bool PublishFile(
			ImageComposerState &state, const std::filesystem::path &path, std::span<const std::byte> bytes
		) {
			return assetc::PublishImageGraphTexture(
				path.has_parent_path() ? path : std::filesystem::current_path() / path, bytes, state.Error
			);
		}
		bool
		ResolveFile(const ImageComposerState &state, const Source &source, Image &out, std::string &failure) {
			return assetc::ReadImageGraphSourceFileTyped(
				state.SourceRoot,
				state.SourceRoot / ".imagegraph-source-context",
				source,
				engine::assets::ContentPolicy::Process(engine::assets::ContentVerb::Handle),
				out,
				failure
			);
		}
		std::string SourceKey(const Source &source) {
			return std::to_string(static_cast<unsigned>(source.Interpretation)) + ":" + source.Path;
		}
		std::string RevisionKey(const ImageComposerState &state) {
			std::string key;
			key.reserve(state.Attempt.size());
			const auto bits = [&](const auto &value) {
				key.append(reinterpret_cast<const char *>(&value), sizeof(value));
			};
			const auto append = [&](std::string_view text) {
				bits(text.size());
				key.append(text);
			};
			// Hashing upstream recursively repeats shared DAGs exponentially. This key visits stored data
			// once.
			bits(state.Graph.Nodes().size());
			for (const auto &node : state.Graph.Nodes()) {
				append(node.Id);
				append(node.Def);
				// Params are a sorted map, so their order is already stable.
				bits(node.Params.size());
				for (const auto &[name, value] : node.Params) {
					append(name);
					bits(value.Hash());
					if (const auto *text = value.Get<std::string>()) append(*text);
				}
			}
			bits(state.Graph.Links().size());
			for (const auto &link : state.Graph.Links()) {
				append(link.FromNode);
				append(link.FromPort);
				append(link.ToNode);
				append(link.ToPort);
			}
			append(state.SelectedOutput);
			for (const auto &output : state.Outputs) {
				append(output.Name);
				append(output.Node);
				bits(output.Space);
				bits(output.Format);
			}
			for (const auto &parameter : state.Parameters) {
				append(parameter.Name);
				bits(parameter.Default.index());
				std::visit(
					[&](const auto &value) {
						using T = std::decay_t<decltype(value)>;
						if constexpr (std::is_same_v<T, std::string>)
							append(value);
						else
							bits(value);
					},
					parameter.Default
				);
			}
			for (const auto &binding : state.Bindings) {
				append(binding.Node);
				append(binding.Property);
				append(binding.Input);
			}
			return key;
		}

		// The store is offered only when it is set and separate from the source root.
		bool StoreRootUsable(const ImageComposerState &state, const std::filesystem::path &root) {
			std::error_code error;
			return !state.StoreRoot.empty() && std::filesystem::is_directory(state.StoreRoot, error) &&
				   std::filesystem::weakly_canonical(state.StoreRoot, error) != root;
		}
		// A combo of what a source node can read under the source root: texture
		// files, and every output of each saved graph as `graph.imagegraph#output`.
		// Content-store textures follow and are copied in when picked. The open
		// project is left out, since a graph cannot call itself. The scan
		// runs only while the combo is open and stops at a few hundred entries.
		bool BrowseSources(const ImageComposerState &state, std::string_view current, std::string &chosen) {
			namespace fs = std::filesystem;
			if (!ImGui::BeginCombo("##browse", "Browse", ImGuiComboFlags_NoPreview)) return false;
			bool picked = false;
			std::error_code error;
			const auto root = fs::weakly_canonical(state.SourceRoot, error);
			const auto open = fs::weakly_canonical(fs::path(state.ProjectPath.data()), error);
			size_t listed = 0;
			const auto offer = [&](const std::string &reference, const char *label) {
				if (ImGui::Selectable(label, reference == current)) {
					chosen = reference;
					picked = true;
				}
				++listed;
			};
			for (fs::recursive_directory_iterator
					 walk(root, fs::directory_options::skip_permission_denied, error),
				 end;
				 !error && walk != end && listed < 512;
				 walk.increment(error)) {
				if (!walk->is_regular_file(error)) continue;
				std::string extension = walk->path().extension().string();
				std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) {
					return static_cast<char>(std::tolower(c));
				});
				const auto relative = walk->path().lexically_relative(root).generic_string();
				if (relative.starts_with(".")) continue;
				if (extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
					extension == ".bmp" || extension == ".gif" || extension == ".atex") {
					offer(relative, relative.c_str());
					continue;
				}
				if (extension != ".imagegraph" || walk->path() == open) continue;
				Document called;
				std::string failure;
				if (!assetc::ReadImageGraphProject(root, walk->path(), called, failure)) continue;
				for (const auto &output : called.Outputs) {
					const auto reference = relative + "#" + output.Name;
					offer(reference, ("graph  " + reference).c_str());
				}
			}
			if (!StoreRootUsable(state, root)) {
				ImGui::EndCombo();
				return picked;
			}
			ImGui::Separator();
			const auto store = fs::weakly_canonical(state.StoreRoot, error);
			for (fs::recursive_directory_iterator
					 walk(store, fs::directory_options::skip_permission_denied, error),
				 end;
				 !error && walk != end && listed < 1024;
				 walk.increment(error)) {
				if (!walk->is_regular_file(error) || walk->path().extension() != ".atex") continue;
				const auto relative = walk->path().lexically_relative(store).generic_string();
				if (relative.starts_with("__") || relative.starts_with(".")) continue;
				++listed;
				if (!ImGui::Selectable(("store  " + relative).c_str())) continue;
				// Copied, not referenced: the cooker and the preview only read under the source root.
				const auto copy = root / "store" / relative;
				fs::create_directories(copy.parent_path(), error);
				if (!error) fs::copy_file(walk->path(), copy, fs::copy_options::overwrite_existing, error);
				if (!error) {
					chosen = "store/" + relative;
					picked = true;
				}
			}
			ImGui::EndCombo();
			return picked;
		}
		// Decodes each source once and keeps it for later evaluations. The resolver borrows both
		// arguments.
		TypedSourceResolver CachedSources(ImageComposerState &state, const ImageComposerHost &host) {
			return [&](const Source &source, Image &out, std::string &failure) {
				const std::string name = SourceKey(source);
				if (const auto found = state.Sources.find(name); found != state.Sources.end()) {
					out = found->second;
					return true;
				}
				Image decoded;
				if (!(host.TypedSources ? host.TypedSources(source, decoded, failure)
					  : host.Sources	? host.Sources(source.Path, decoded, failure)
										: ResolveFile(state, source, decoded, failure)))
					return false;
				if (!decoded.IsValid() ||
					decoded.Pixels.size() > Limits::MaximumRetainedBytes - state.SourceBytes) {
					failure = "decoded source cache budget exceeded";
					return false;
				}
				const auto [held, inserted] = state.Sources.emplace(name, std::move(decoded));
				if (inserted) {
					state.SourceBytes += held->second.Pixels.size();
					state.SourceVersions[name] = ++state.SourceVersion;
				}
				out = held->second;
				return true;
			};
		}
		void Inspector(ImageComposerState &state) {
			engine::angview::View &canvas = ImageComposerCanvas(state);
			if (canvas.Selection().empty()) return;
			const std::string id = canvas.Selection().front();
			const auto *node = state.Graph.FindNode(id);
			if (node == nullptr) return;
			const auto def = ImageComposerTypes().FindNode(node->Def);
			if (def == nullptr) return;
			ImGui::Separator();
			ImGui::TextUnformatted(def->Label.c_str());
			bool immediate = false, finished = false;
			for (const auto &param : def->Params) {
				const auto binding =
					std::find_if(state.Bindings.begin(), state.Bindings.end(), [&](const Binding &item) {
						return item.Node == id && item.Property == param.Name;
					});
				if (binding != state.Bindings.end()) {
					ImGui::Text("%s: %s", param.Label.c_str(), binding->Input.c_str());
					continue;
				}
				engine::ang::Value value = ImageComposerParam(*node, param.Name);
				bool changed = false;
				ImGui::PushID(param.Name.c_str());
				ImGui::SetNextItemWidth(std::max(80.f, ImGui::GetContentRegionAvail().x - 135.f));
				if (param.Widget == "number" || param.Widget == "slider") {
					double number = value.AsNumber();
					if (param.Widget == "slider") {
						float slider = static_cast<float>(number);
						changed = ImGui::SliderFloat(
							param.Label.c_str(),
							&slider,
							static_cast<float>(param.Minimum),
							static_cast<float>(param.Maximum)
						);
						number = slider;
					} else {
						changed = ImGui::InputDouble(param.Label.c_str(), &number, 1, 10, "%.3f");
					}
					if (changed) value = engine::ang::Value(number);
				} else if (param.Widget == "toggle") {
					bool flag = value.Get<bool>() != nullptr && *value.Get<bool>();
					changed = ImGui::Checkbox(param.Label.c_str(), &flag);
					immediate = changed || immediate;
					if (changed) value = engine::ang::Value(flag);
				} else if (param.Widget == "select") {
					const std::string current =
						value.Get<std::string>() != nullptr ? *value.Get<std::string>() : "";
					if (ImGui::BeginCombo(param.Label.c_str(), current.c_str())) {
						for (const std::string &choice : param.Choices)
							if (ImGui::Selectable(choice.c_str(), current == choice)) {
								value = engine::ang::Value(choice);
								changed = immediate = true;
							}
						ImGui::EndCombo();
					}
				} else if (param.Widget == "colour") {
					const engine::ang::Vector4 tint = value.Get<engine::ang::Vector4>() != nullptr
														  ? *value.Get<engine::ang::Vector4>()
														  : engine::ang::Vector4{};
					float rgba[4]{tint.X, tint.Y, tint.Z, tint.W};
					changed = ImGui::ColorEdit4(param.Label.c_str(), rgba, ImGuiColorEditFlags_NoInputs);
					if (changed)
						value = engine::ang::Value(engine::ang::Vector4{rgba[0], rgba[1], rgba[2], rgba[3]});
				} else {
					std::array<char, 1024> text{};
					std::snprintf(
						text.data(),
						text.size(),
						"%s",
						value.Get<std::string>() != nullptr ? value.Get<std::string>()->c_str() : ""
					);
					changed = ImGui::InputText(param.Label.c_str(), text.data(), text.size());
					if (changed) value = engine::ang::Value(std::string(text.data()));
					if (node->Def == "image.source" && param.Name == "path") {
						finished = ImGui::IsItemDeactivatedAfterEdit() || finished;
						std::string chosen;
						if (BrowseSources(state, text.data(), chosen)) {
							value = engine::ang::Value(std::move(chosen));
							changed = immediate = true;
						}
					}
				}
				finished = ImGui::IsItemDeactivatedAfterEdit() || finished;
				if (changed) {
					state.Graph.Apply(engine::ang::edit::SetParam{id, param.Name, value});
					canvas.GraphChanged();
				}
				ImGui::PopID();
			}
			if (finished || immediate) CommitImageComposer(state);
			ImGui::InputText("Output name", state.OutputName.data(), state.OutputName.size());
			if (ImGui::Button("Bind selected node"))
				SetImageComposerOutput(state, state.OutputName.data(), id);
			ImGui::InputText("Input name", state.InputName.data(), state.InputName.size());
			if (ImGui::BeginCombo("Property", state.BindingProperty.c_str())) {
				for (const auto &param : def->Params) {
					if (param.Name == "interpretation") continue;
					if (ImGui::Selectable(param.Label.c_str(), state.BindingProperty == param.Name))
						state.BindingProperty = param.Name;
				}
				ImGui::EndCombo();
			}
			if (ImGui::Button("Bind named input")) {
				Diagnostic diagnostic;
				if (!BindImageComposerInput(
						state, id, state.BindingProperty, state.InputName.data(), diagnostic
					))
					state.Error = ImageComposerDiagnosticMessage(diagnostic);
			}
		}
		// The values entering a selected tone node, drawn when asked for.
		void ToneReadout(ImageComposerState &state, const ImageComposerHost &host) {
			const auto &selection = ImageComposerCanvas(state).Selection();
			if (selection.empty()) return;
			const auto *node = state.Graph.FindNode(selection.front());
			if (node == nullptr || (node->Def != "image.levels" && node->Def != "image.curves")) return;
			const std::string id = node->Id;
			const bool levels = node->Def == "image.levels";
			if (ImGui::Button("Measure input")) (void)MeasureImageComposerInput(state, host, id);
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("evaluates the input on the CPU");
			if (levels) {
				ImGui::SameLine();
				if (ImGui::Button("Fit levels")) (void)FitImageComposerLevels(state, host, id);
			}
			const auto &measured = state.Measured;
			if (measured.Node != id || measured.Attempt != RevisionKey(state) ||
				measured.SourceRevision != state.SourceRevision)
				return;
			constexpr std::array<std::pair<const char *, ImVec4>, 3> CHANNELS{
				{{"red", {1.0f, 0.35f, 0.35f, 1}},
				 {"green", {0.35f, 0.9f, 0.4f, 1}},
				 {"blue", {0.4f, 0.6f, 1.0f, 1}}}
			};
			for (size_t channel = 0; channel < CHANNELS.size(); ++channel) {
				ImGui::PushStyleColor(ImGuiCol_PlotHistogram, CHANNELS[channel].second);
				ImGui::PushID(static_cast<int>(channel));
				const auto &bins = measured.Values.Bins[channel];
				ImGui::PlotHistogram(
					"##bins",
					[](void *data, int index) {
						return static_cast<float>(static_cast<const uint32_t *>(data)[index]);
					},
					const_cast<uint32_t *>(bins.data()),
					static_cast<int>(bins.size()),
					0,
					CHANNELS[channel].first,
					0,
					FLT_MAX,
					ImVec2(std::min(ImGui::GetContentRegionAvail().x, 256.f), 32)
				);
				ImGui::PopID();
				ImGui::PopStyleColor();
			}
		}
	}

	std::string AddImageComposerNode(ImageComposerState &state, const std::string &type) {
		engine::angview::View &canvas = ImageComposerCanvas(state);
		float x = 40.0f;
		for (const auto &node : canvas.Geometry().Nodes())
			x = std::max(x, node.Bounds.Max.X + 32.0f);
		// A new id never reuses a name an output still holds, so a deleted node's
		// output stays dangling rather than silently binding the newcomer.
		std::string id = state.Graph.NewNodeId(type);
		while (std::any_of(state.Outputs.begin(), state.Outputs.end(), [&](const auto &output) {
			return output.Node == id;
		}))
			id += "-new";
		const auto def = ImageComposerTypes().FindNode(type);
		if (def == nullptr ||
			!state.Graph
				 .Apply(
					 engine::ang::edit::AddNode{
						 {.Id = id, .Def = type, .Version = def->Version, .Position = {x, 40.0f}}
					 }
				 )
				 .Ok)
			return {};
		canvas.GraphChanged();
		canvas.Select({id});
		canvas.Frame();
		CommitImageComposer(state);
		return id;
	}

	bool DrawImageComposerInput(const char *label, InputValue &value) {
		if (auto *number = std::get_if<double>(&value))
			return ImGui::InputDouble(label, number, 1, 10, "%.3f");
		if (auto *flag = std::get_if<bool>(&value)) return ImGui::Checkbox(label, flag);
		if (auto *colour = std::get_if<std::array<uint8_t, 4>>(&value)) {
			float rgba[4];
			for (size_t channel = 0; channel < 4; ++channel)
				rgba[channel] = (*colour)[channel] / 255.f;
			if (!ImGui::ColorEdit4(label, rgba, ImGuiColorEditFlags_NoInputs)) return false;
			for (size_t channel = 0; channel < 4; ++channel)
				(*colour)[channel] =
					static_cast<uint8_t>(std::lround(std::clamp(rgba[channel], 0.f, 1.f) * 255.f));
			return true;
		}
		std::array<char, 4097> text{};
		auto &string = std::get<std::string>(value);
		std::snprintf(text.data(), text.size(), "%s", string.c_str());
		if (!ImGui::InputText(label, text.data(), text.size())) return false;
		string = text.data();
		return true;
	}

	void InitialiseImageComposer(ImageComposerState &state) {
		if (state.Initialized) return;
		Document document;
		document.Nodes.push_back({"solid", Solid{256, 256, {255, 255, 255, 255}}, {}, {40, 40}});
		document.Outputs.push_back({"image", "solid"});
		Diagnostic diagnostic;
		if (!LoadImageComposerGraph(document, state.Graph, diagnostic)) {
			state.Error = ImageComposerDiagnosticMessage(diagnostic);
			return;
		}
		state.Outputs = document.Outputs;
		ConfigureImageComposerCanvas(state);
		state.Initialized = true;
		state.Last = Snapshot(state);
	}
	void ConfigureImageComposerCanvas(ImageComposerState &state) {
		// True black with white text is the Dark preset; the composer keeps it
		// rather than following the editor palette so previews read the same.
		state.Canvas = std::make_unique<engine::angview::View>(
			state.Graph, ImageComposerTypes(), engine::angview::Theme::Dark()
		);
	}
	engine::angview::View &ImageComposerCanvas(ImageComposerState &state) {
		if (state.Canvas == nullptr) ConfigureImageComposerCanvas(state);
		return *state.Canvas;
	}
	void DrawImageComposerCanvas(ImageComposerState &state) {
		engine::angview::View &canvas = ImageComposerCanvas(state);
		engine::ui::NodeGraphCanvas("##composer-canvas", canvas);
		// Edits the view made this frame are one undo point each.
		if (!canvas.TakeEdits().empty()) CommitImageComposer(state);
	}
	bool LoadImageComposerDocument(
		ImageComposerState &state, const engine::imagegraph::Document &document, Diagnostic &diagnostic
	) {
		engine::ang::Graph graph;
		if (!LoadImageComposerGraph(document, graph, diagnostic)) return false;
		state.Graph = std::move(graph);
		state.Outputs = document.Outputs;
		state.Parameters = document.Parameters;
		state.Bindings = document.Bindings;
		state.Storage = document.Storage;
		state.SelectedOutput = state.Outputs.front().Name;
		ImageComposerCanvas(state).Select({});
		ImageComposerCanvas(state).GraphChanged();
		state.Initialized = true;
		state.Past.clear();
		state.Future.clear();
		state.Last = Snapshot(state);
		return true;
	}
	void DrawImageComposerPalette(ImageComposerState &state) {
		if (ImGui::BeginTable("##palette", 2)) {
			for (const auto &type : ImageComposerTypes().Nodes()) {
				if (type->Category != "Image Composer") continue;
				ImGui::TableNextColumn();
				if (ImGui::Button(type->Label.c_str(), ImVec2(-1, 0))) AddImageComposerNode(state, type->Id);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", engine::imagegraph::KindSummary(type->Id).data());
			}
			ImGui::EndTable();
		}
		Inspector(state);
	}
	void CommitImageComposer(ImageComposerState &state) {
		auto next = Snapshot(state);
		if (Same(next, state.Last)) return;
		if (state.Initialized) state.Past.push_back(std::move(state.Last));
		state.Last = std::move(next);
		state.Future.clear();
		if (state.Past.size() > HISTORY) state.Past.erase(state.Past.begin());
	}
	bool UndoImageComposer(ImageComposerState &state) {
		CommitImageComposer(state);
		if (state.Past.empty()) return false;
		const auto previous = state.Past.back();
		Restore(state, previous);
		state.Future.push_back(std::move(state.Last));
		state.Past.pop_back();
		state.Last = previous;
		return true;
	}
	bool RedoImageComposer(ImageComposerState &state) {
		if (state.Future.empty()) return false;
		const auto next = state.Future.back();
		Restore(state, next);
		state.Past.push_back(std::move(state.Last));
		state.Future.pop_back();
		state.Last = next;
		return true;
	}
	void ReloadImageComposerSources(ImageComposerState &state) {
		state.Sources.clear();
		state.SourceVersions.clear();
		state.SourceBytes = 0;
		++state.SourceRevision;
	}
	bool RefreshImageComposer(ImageComposerState &state, const ImageComposerHost &host) {
		InitialiseImageComposer(state);
		const auto revision = RevisionKey(state);
		if (revision == state.Attempt && state.AttemptRevision == state.SourceRevision)
			return state.EvaluationError.empty();
		state.Attempt = revision;
		state.AttemptRevision = state.SourceRevision;
		state.EvaluationError.clear();
		const auto refuse = [&](std::string failure) {
			state.EvaluationError = failure;
			state.Error = std::move(failure);
			return false;
		};
		ENGINE_PROFILE_CAT("image composer evaluate", engine::core::ProfileCategory::Images);
		Document document;
		Diagnostic diagnostic;
		if (!SaveImageComposerDocument(state, document, diagnostic)) {
			return refuse(ImageComposerDiagnosticMessage(diagnostic));
		}
		Document resolved;
		if (!ResolveInputs(document, {}, resolved, diagnostic))
			return refuse(ImageComposerDiagnosticMessage(diagnostic));
		document = std::move(resolved);
		// Evict sources no longer referenced. Changing one source must not retain every prior file.
		for (auto held = state.Sources.begin(); held != state.Sources.end();) {
			const bool wanted =
				std::any_of(document.Nodes.begin(), document.Nodes.end(), [&](const auto &node) {
					const auto *source = std::get_if<Source>(&node.Value);
					return source != nullptr && SourceKey(*source) == held->first;
				});
			if (wanted) {
				++held;
				continue;
			}
			state.SourceBytes -= held->second.Pixels.size();
			state.SourceVersions.erase(held->first);
			held = state.Sources.erase(held);
		}
		const TypedSourceResolver sources = CachedSources(state, host);
		// The preview is an ImGui RGBA8 image whatever format the output declares.
		for (auto &output : document.Outputs)
			output.Format = OutputFormat::RGBA8;
		const bool meshes = std::any_of(document.Nodes.begin(), document.Nodes.end(), [](const Node &node) {
			return MeshReference(node.Value) != nullptr;
		});
		if (host.Gpu && !meshes) {
			// ImGui draws into an UNORM target. Preserve stored channels rather than applying sRGB sampling.
			for (auto &output : document.Outputs)
				if (output.Name == state.SelectedOutput) output.Space = OutputSpace::Linear;
			ImageComposerPreview preview;
			if (!host.Gpu(document, state.SelectedOutput, sources, preview, diagnostic))
				return refuse(ImageComposerDiagnosticMessage(diagnostic));
			if (preview.Width == 0 || preview.Height == 0) return refuse("GPU preview has no extent");
			state.PreviewHandle = preview.Handle;
			state.PreviewWidth = preview.Width;
			state.PreviewHeight = preview.Height;
			state.GpuPreview = true;
			++state.PreviewRevision;
			state.Error.clear();
			return true;
		}
		Plan plan;
		Image candidate;
		if (!Compile(document, plan, diagnostic) ||
			!EvaluateWith(
				document, plan, state.SelectedOutput, {sources, host.Meshes}, candidate, diagnostic
			)) {
			return refuse(ImageComposerDiagnosticMessage(diagnostic));
		}
		engine::assets::TextureData texture;
		std::string failure;
		if (!engine::bake::ImageGraphTexture(candidate, texture, failure)) {
			return refuse(failure);
		}
		void *handle = state.PreviewHandle;
		if (host.Upload && !host.Upload(texture, handle, failure)) {
			return refuse(failure);
		}
		state.Preview = std::move(candidate);
		state.PreviewTexture = std::move(texture);
		state.PreviewHandle = handle;
		state.PreviewWidth = state.Preview.Width;
		state.PreviewHeight = state.Preview.Height;
		state.GpuPreview = false;
		++state.PreviewRevision;
		state.Error.clear();
		return true;
	}
	bool
	MeasureImageComposerInput(ImageComposerState &state, const ImageComposerHost &host, std::string_view id) {
		const auto refuse = [&](std::string failure) {
			state.Error = std::move(failure);
			return false;
		};
		const auto revision = RevisionKey(state);
		if (state.Measured.Node == id && state.Measured.Attempt == revision &&
			state.Measured.SourceRevision == state.SourceRevision)
			return true;
		Document document, resolved;
		Diagnostic diagnostic;
		if (!SaveImageComposerDocument(state, document, diagnostic) ||
			!ResolveInputs(document, {}, resolved, diagnostic))
			return refuse(ImageComposerDiagnosticMessage(diagnostic));
		const auto node = std::find_if(resolved.Nodes.begin(), resolved.Nodes.end(), [&](const Node &item) {
			return item.Id == id;
		});
		if (node == resolved.Nodes.end() || node->Inputs.empty() || node->Inputs.front().empty())
			return refuse("connect an input to measure");
		Image image;
		if (!EvaluateNode(
				resolved, node->Inputs.front(), {CachedSources(state, host), host.Meshes}, image, diagnostic
			))
			return refuse(ImageComposerDiagnosticMessage(diagnostic));
		state.Measured = {std::string(id), revision, state.SourceRevision, Measure(image)};
		state.Error.clear();
		return true;
	}
	bool
	FitImageComposerLevels(ImageComposerState &state, const ImageComposerHost &host, std::string_view id) {
		const auto *node = state.Graph.FindNode(id);
		if (node == nullptr || node->Def != "image.levels" || !MeasureImageComposerInput(state, host, id))
			return false;
		const auto range = LevelsRange(state.Measured.Values);
		for (const auto &[name, value] :
			 {std::pair{"input_minimum", range[0]}, std::pair{"input_maximum", range[1]}})
			state.Graph.Apply(engine::ang::edit::SetParam{std::string(id), name, engine::ang::Value(value)});
		ImageComposerCanvas(state).GraphChanged();
		CommitImageComposer(state);
		// The input itself did not change, so the picture of it still holds.
		state.Measured.Attempt = RevisionKey(state);
		return true;
	}
	bool OpenImageComposerProject(ImageComposerState &state, const std::filesystem::path &path) {
		InitialiseImageComposer(state);
		Document document;
		engine::ang::Graph graph;
		Diagnostic diagnostic;
		const auto parent = path.has_parent_path() ? path.parent_path() : std::filesystem::current_path();
		if (!assetc::ReadImageGraphProject(parent, path, document, state.Error)) return false;
		if (!LoadImageComposerGraph(document, graph, diagnostic)) {
			state.Error = ImageComposerDiagnosticMessage(diagnostic);
			return false;
		}
		state.Graph = std::move(graph);
		state.Outputs = std::move(document.Outputs);
		state.Parameters = std::move(document.Parameters);
		state.Bindings = std::move(document.Bindings);
		state.Storage = document.Storage;
		state.SelectedOutput = state.Outputs.front().Name;
		state.SourceRoot = path.has_parent_path() ? path.parent_path() : std::filesystem::current_path();
		std::snprintf(state.ProjectPath.data(), state.ProjectPath.size(), "%s", path.string().c_str());
		ImageComposerCanvas(state).Select({});
		ImageComposerCanvas(state).GraphChanged();
		ImageComposerCanvas(state).Frame();
		state.Past.clear();
		state.Future.clear();
		state.Last = Snapshot(state);
		ReloadImageComposerSources(state);
		state.Attempt.clear();
		state.Error.clear();
		state.Notice = "Opened " + path.filename().string();
		return true;
	}
	bool SaveImageComposerProject(ImageComposerState &state, const std::filesystem::path &path) {
		Document document;
		Diagnostic diagnostic;
		std::string encoded;
		if (!SaveImageComposerDocument(state, document, diagnostic)) {
			state.Error = ImageComposerDiagnosticMessage(diagnostic);
			return false;
		}
		// Source paths remain project-relative after Save As. Refuse moves that would require escape paths.
		std::error_code error;
		const auto root =
			std::filesystem::weakly_canonical(path.has_parent_path() ? path.parent_path() : ".", error);
		if (error) {
			state.Error = "invalid project directory";
			return false;
		}
		bool changedReferences = false;
		auto rebase = [&](std::string &reference) {
			const auto original = std::filesystem::weakly_canonical(state.SourceRoot / reference, error);
			if (error) {
				state.Error = "invalid source path";
				return false;
			}
			const auto relative = original.lexically_relative(root);
			if (relative.empty() || *relative.begin() == "..") {
				state.Error = "save the project in a directory containing its source images";
				return false;
			}
			changedReferences = changedReferences || reference != relative.generic_string();
			reference = relative.generic_string();
			return true;
		};
		for (auto &node : document.Nodes)
			if (auto *source = std::get_if<Source>(&node.Value))
				if (!rebase(source->Path)) return false;
		for (auto &parameter : document.Parameters) {
			const bool sourcePath =
				std::any_of(document.Bindings.begin(), document.Bindings.end(), [&](const Binding &binding) {
					if (binding.Input != parameter.Name || binding.Property != "path") return false;
					return std::any_of(document.Nodes.begin(), document.Nodes.end(), [&](const Node &node) {
						return node.Id == binding.Node && std::holds_alternative<Source>(node.Value);
					});
				});
			if (sourcePath && !rebase(std::get<std::string>(parameter.Default))) return false;
		}
		if (!Write(document, encoded, diagnostic)) {
			state.Error = ImageComposerDiagnosticMessage(diagnostic);
			return false;
		}
		engine::ang::Graph accepted;
		if (!LoadImageComposerGraph(document, accepted, diagnostic)) {
			state.Error = ImageComposerDiagnosticMessage(diagnostic);
			return false;
		}
		if (!PublishFile(state, path, std::as_bytes(std::span(encoded)))) return false;
		const bool changedRoot = state.SourceRoot != root;
		state.SourceRoot = root;
		if (changedReferences) {
			state.Graph = std::move(accepted);
			state.Parameters = document.Parameters;
			ImageComposerCanvas(state).Select({});
			ImageComposerCanvas(state).GraphChanged();
			ReloadImageComposerSources(state);
		}
		if (changedRoot || changedReferences) CommitImageComposer(state);
		std::snprintf(state.ProjectPath.data(), state.ProjectPath.size(), "%s", path.string().c_str());
		state.Error.clear();
		state.Notice = "Saved " + path.filename().string();
		return true;
	}
	bool
	ExportImageComposer(ImageComposerState &state, const ImageComposerHost &host, std::string_view name) {
		std::string asset(name);
		if (asset.empty() || asset == "." || asset == ".." ||
			asset.find_first_of("/\\:") != std::string::npos || asset.find('\0') != std::string::npos ||
			asset.size() > 128) {
			state.Error = "asset name must be a file name";
			return false;
		}
		if (!asset.ends_with(".atex")) asset += ".atex";
		if (!RefreshImageComposer(state, host)) return false;
		if (state.GpuPreview) {
			Document document, resolved;
			Diagnostic diagnostic;
			if (!SaveImageComposerDocument(state, document, diagnostic) ||
				!ResolveInputs(document, {}, resolved, diagnostic)) {
				state.Error = ImageComposerDiagnosticMessage(diagnostic);
				return false;
			}
			const TypedSourceResolver sources = [&](const Source &source, Image &out, std::string &failure) {
				const auto held = state.Sources.find(SourceKey(source));
				if (held != state.Sources.end()) {
					out = held->second;
					return true;
				}
				return host.TypedSources ? host.TypedSources(source, out, failure)
					   : host.Sources	 ? host.Sources(source.Path, out, failure)
										 : ResolveFile(state, source, out, failure);
			};
			engine::assets::TextureData texture;
			if (!engine::bake::BakeImageGraphTyped(
					resolved, state.SelectedOutput, sources, texture, diagnostic
				)) {
				state.Error = ImageComposerDiagnosticMessage(diagnostic);
				return false;
			}
			state.PreviewTexture = std::move(texture);
		}
		engine::core::ByteWriter encoded;
		if (!engine::assets::Texture::Write(encoded, state.PreviewTexture)) {
			state.Error = "output is not an ordinary texture";
			return false;
		}
		if (host.BakedRoot.empty()) {
			state.Error = "baked content directory is unavailable";
			return false;
		}
		if (!PublishFile(state, host.BakedRoot / asset, encoded.Bytes())) return false;
		if (host.Register) host.Register(encoded.Bytes(), asset);
		state.Error.clear();
		state.Notice = "Exported " + asset;
		return true;
	}
	namespace {
		// The last live publication still matches the current edits.
		bool LivePublished(const ImageComposerState &state) {
			return !state.PublishedGraph.empty() &&
				   state.PublishedKey == RevisionKey(state) + std::to_string(state.SourceRevision);
		}
	}
	bool CanApplyLiveImageComposer(const ImageComposerState &state) {
		return !state.TargetProperty.empty() && LivePublished(state);
	}
	bool PublishLiveImageComposer(
		ImageComposerState &state, const ImageComposerHost &host, std::string_view name
	) {
		if (!host.LivePublish) {
			state.Error = "live publication is unavailable";
			return false;
		}
		Document document;
		Diagnostic diagnostic;
		if (!SaveImageComposerDocument(state, document, diagnostic)) {
			state.Error = ImageComposerDiagnosticMessage(diagnostic);
			return false;
		}
		std::string accepted, failure;
		if (!host.LivePublish(document, name, accepted, failure)) {
			state.Error = failure;
			return false;
		}
		state.PublishedGraph = std::move(accepted);
		state.PublishedKey = RevisionKey(state) + std::to_string(state.SourceRevision);
		state.Error.clear();
		state.Notice = "Published " + state.PublishedGraph;
		return true;
	}

	namespace {
		// Numeric PBR maps read raw channel values; an sRGB output would be decoded as colour.
		bool CheckSlotSpace(ImageComposerState &state, const Output &output, std::string_view slot) {
			if (!ImageComposerNumericSlot(slot) || output.Space == OutputSpace::Linear) return true;
			state.Error = std::string(slot) + " reads data: set output " + output.Name + " to Linear data";
			return false;
		}
		// Bakes one output to a texture asset and returns its static assignment.
		bool StaticAssignment(
			ImageComposerState &state,
			const ImageComposerHost &host,
			const Output &output,
			std::string asset,
			std::string_view slot,
			std::vector<ImageComposerAssignment> &out
		) {
			if (!asset.ends_with(".atex")) asset += ".atex";
			const auto selected = state.SelectedOutput;
			state.SelectedOutput = output.Name;
			const bool exported = ExportImageComposer(state, host, asset);
			state.SelectedOutput = selected;
			if (!exported) return false;
			out.push_back({engine::core::Name(slot), engine::core::Name(asset), {}, true});
			return true;
		}
	}
	bool ApplyImageComposer(ImageComposerState &state, const ImageComposerHost &host, std::string_view slot) {
		if (!host.Apply) return false;
		const auto output = std::find_if(state.Outputs.begin(), state.Outputs.end(), [&](const auto &item) {
			return item.Name == state.SelectedOutput;
		});
		if (output == state.Outputs.end()) {
			state.Error = "select a graph output";
			return false;
		}
		if (!CheckSlotSpace(state, *output, slot)) return false;
		std::vector<ImageComposerAssignment> assignments;
		if (state.StaticApply) {
			if (!StaticAssignment(state, host, *output, state.AssetName.data(), slot, assignments))
				return false;
		} else {
			if (!CanApplyLiveImageComposer(state)) {
				state.Error = "publish the live graph first";
				return false;
			}
			assignments.push_back(
				{engine::core::Name(slot),
				 engine::core::Name(state.PublishedGraph),
				 engine::core::Name(output->Name),
				 false}
			);
		}
		host.Apply(std::move(assignments));
		return true;
	}
	bool ApplyImageComposerSet(ImageComposerState &state, const ImageComposerHost &host) {
		if (!host.Apply) return false;
		if (!state.StaticApply && !LivePublished(state)) {
			state.Error = "publish the live graph first";
			return false;
		}
		std::string stem = state.AssetName.data();
		if (stem.ends_with(".atex")) stem.resize(stem.size() - 5);
		const auto matches = [&](const Output &output) {
			return std::find(host.ImageSlots.begin(), host.ImageSlots.end(), output.Name) !=
				   host.ImageSlots.end();
		};
		// Every slot is checked before any output is baked, so a refusal writes nothing.
		for (const auto &output : state.Outputs)
			if (matches(output) && !CheckSlotSpace(state, output, output.Name)) return false;
		std::vector<ImageComposerAssignment> assignments;
		for (const auto &output : state.Outputs) {
			if (!matches(output)) continue;
			if (state.StaticApply) {
				if (!StaticAssignment(
						state, host, output, stem + "_" + output.Name, output.Name, assignments
					))
					return false;
			} else
				assignments.push_back(
					{engine::core::Name(output.Name),
					 engine::core::Name(state.PublishedGraph),
					 engine::core::Name(output.Name),
					 false}
				);
		}
		if (assignments.empty()) {
			state.Error = "name outputs after the selection's image slots, such as NormalMap";
			return false;
		}
		host.Apply(std::move(assignments));
		return true;
	}

	std::string ImageComposerGraphReference(std::string_view asset, std::string_view output) {
		return "imagegraph://" + std::string(asset) + "#" + std::string(output);
	}
	std::vector<std::string> ListImageComposerGraphs(const std::filesystem::path &root) {
		std::vector<std::string> graphs;
		std::error_code error;
		for (std::filesystem::directory_iterator walk(root, error), end; !error && walk != end;
			 walk.increment(error))
			if (walk->path().extension() == ".imagegraph" && walk->is_regular_file(error) &&
				!walk->path().filename().string().starts_with("."))
				graphs.push_back(walk->path().filename().string());
		std::sort(graphs.begin(), graphs.end());
		return graphs;
	}
	bool CreateImageComposerSlotGraph(
		ImageComposerState &state,
		const std::filesystem::path &root,
		std::string_view property,
		std::string_view seed
	) {
		std::string slot;
		for (const char c : property)
			if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') slot += c;
		if (slot.empty()) slot = "Image";
		std::error_code error;
		std::filesystem::create_directories(root, error);
		std::string stem;
		for (size_t index = 1; stem.empty() && index < 10000; ++index) {
			const auto candidate = slot + "-" + std::to_string(index);
			if (!std::filesystem::exists(root / (candidate + ".imagegraph"), error)) stem = candidate;
		}
		if (stem.empty()) {
			state.Error = "no free graph name for " + slot;
			return false;
		}
		const bool numeric = ImageComposerNumericSlot(property);
		Document document;
		std::string extension = std::filesystem::path(seed).extension().string();
		std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) {
			return static_cast<char>(std::tolower(c));
		});
		const bool image = extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
						   extension == ".bmp" || extension == ".gif" || extension == ".atex";
		if (!seed.empty() && image && std::filesystem::is_regular_file(root / seed, error))
			document.Nodes.push_back(
				{"source",
				 Source{
					 std::string(seed), numeric ? SourceInterpretation::Data : SourceInterpretation::Colour
				 },
				 {},
				 {40, 40}}
			);
		else
			document.Nodes.push_back({"solid", Solid{256, 256, {255, 255, 255, 255}}, {}, {40, 40}});
		document.Outputs.push_back(
			{"image", document.Nodes.front().Id, numeric ? OutputSpace::Linear : OutputSpace::SRGB}
		);
		Diagnostic diagnostic;
		if (!LoadImageComposerDocument(state, document, diagnostic)) {
			state.Error = ImageComposerDiagnosticMessage(diagnostic);
			return false;
		}
		ReloadImageComposerSources(state);
		state.SourceRoot = root;
		if (!SaveImageComposerProject(state, root / (stem + ".imagegraph"))) return false;
		state.LinkedGraph = stem + ".aimagegraph";
		state.LinkedProperty = std::string(property);
		state.LinkPending = true;
		state.TargetProperty = std::string(property);
		state.StaticApply = false;
		std::snprintf(
			state.LiveAssetName.data(), state.LiveAssetName.size(), "%s", state.LinkedGraph.c_str()
		);
		state.Notice = "Created " + stem + ".imagegraph for " + std::string(property);
		return true;
	}
	bool SaveLinkedImageComposer(ImageComposerState &state, const ImageComposerHost &host) {
		if (!SaveImageComposerProject(state, state.ProjectPath.data())) return false;
		if (state.LinkedGraph.empty()) return true;
		if (!PublishLiveImageComposer(state, host, state.LinkedGraph)) return false;
		if (!state.LinkPending) return true;
		const auto output = std::find_if(state.Outputs.begin(), state.Outputs.end(), [&](const auto &item) {
			return item.Name == state.SelectedOutput;
		});
		if (output == state.Outputs.end()) {
			state.Error = "select a graph output";
			return false;
		}
		if (!CheckSlotSpace(state, *output, state.LinkedProperty)) return false;
		if (!host.Apply) {
			state.Error = "select the instance to link " + state.LinkedGraph + " to";
			return false;
		}
		host.Apply(
			{{engine::core::Name(state.LinkedProperty),
			  engine::core::Name(ImageComposerGraphReference(state.PublishedGraph, output->Name)),
			  {},
			  true}}
		);
		state.LinkPending = false;
		return true;
	}

	bool ImportImageComposerSelection(ImageComposerState &state, const ImageComposerHost &host) {
		std::string encoded, failure;
		if (!host.ImportSelection || !host.ImportSelection(encoded, failure)) {
			state.Error = failure.empty() ? "select one ImageGraph to import" : failure;
			return false;
		}
		Document document;
		Diagnostic diagnostic;
		if (!Read(encoded, document, diagnostic) || !LoadImageComposerDocument(state, document, diagnostic)) {
			state.Error = ImageComposerDiagnosticMessage(diagnostic);
			return false;
		}
		state.Error.clear();
		state.Notice = "Imported the selected ImageGraph";
		return true;
	}
	bool ExportImageComposerSelection(ImageComposerState &state, const ImageComposerHost &host) {
		if (!host.ExportSelection) {
			state.Error = "select one editable ImageGraph to export to";
			return false;
		}
		Document document;
		Diagnostic diagnostic;
		std::string encoded;
		if (!SaveImageComposerDocument(state, document, diagnostic) ||
			!Write(document, encoded, diagnostic)) {
			state.Error = ImageComposerDiagnosticMessage(diagnostic);
			return false;
		}
		host.ExportSelection(std::move(encoded));
		state.Error.clear();
		state.Notice = "Exported to the selected ImageGraph";
		return true;
	}

	void DrawImageComposer(ImageComposerState &state, bool &open, const ImageComposerHost &host) {
		DrawImageComposer(state, open, std::function<ImageComposerHost()>([&host] { return host; }));
	}
	void DrawImageComposer(
		ImageComposerState &state, bool &open, const std::function<ImageComposerHost()> &makeHost
	) {
		if (!open) return;
		InitialiseImageComposer(state);
		ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 1));
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 1));
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
		if (!ImGui::Begin("Image Composer", &open)) {
			ImGui::End();
			ImGui::PopStyleColor(3);
			return;
		}
		const ImageComposerHost host = makeHost();
		ImGui::SetNextItemWidth(std::max(140.f, ImGui::GetContentRegionAvail().x - 470));
		ImGui::InputText("##project", state.ProjectPath.data(), state.ProjectPath.size());
		ImGui::SameLine();
		if (ImGui::Button("Open")) OpenImageComposerProject(state, state.ProjectPath.data());
		ImGui::SameLine();
		if (ImGui::Button("Save")) SaveLinkedImageComposer(state, host);
		if (ImGui::IsItemHovered() && !state.LinkedGraph.empty())
			ImGui::SetTooltip("save and republish %s", state.LinkedGraph.c_str());
		ImGui::SameLine();
		// Saved graphs, including the ones image slots read by `imagegraph://` reference.
		if (!state.ProjectRoot.empty() &&
			ImGui::BeginCombo("##graphs", "Graphs", ImGuiComboFlags_NoPreview)) {
			const auto openGraph = std::filesystem::path(state.ProjectPath.data()).filename().string();
			for (const auto &graph : ListImageComposerGraphs(state.ProjectRoot)) {
				if (!ImGui::Selectable(graph.c_str(), graph == openGraph)) continue;
				if (!OpenImageComposerProject(state, state.ProjectRoot / graph)) continue;
				const auto asset = graph.substr(0, graph.size() - 11) + ".aimagegraph";
				std::error_code error;
				const bool published =
					!host.BakedRoot.empty() && std::filesystem::exists(host.BakedRoot / asset, error);
				state.LinkedGraph = published ? asset : std::string{};
				state.LinkedProperty.clear();
				state.LinkPending = false;
				if (published)
					std::snprintf(
						state.LiveAssetName.data(), state.LiveAssetName.size(), "%s", asset.c_str()
					);
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		if (ImGui::Button("Undo")) UndoImageComposer(state);
		ImGui::SameLine();
		if (ImGui::Button("Redo")) RedoImageComposer(state);
		ImGui::SameLine();
		if (ImGui::Button("Reload")) ReloadImageComposerSources(state);
		ImGui::SameLine();
		ImGui::BeginDisabled(!host.ImportSelection);
		if (ImGui::Button("Import")) ImportImageComposerSelection(state, host);
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("replace this graph with the selected ImageGraph's");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!host.ExportSelection);
		if (ImGui::Button("Export")) ExportImageComposerSelection(state, host);
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("write this graph into the selected ImageGraph");
		ImGui::EndDisabled();
		ImGui::Separator();
		const float sidebar = std::min(300.f, ImGui::GetContentRegionAvail().x * .42f);
		if (ImGui::BeginChild(
				"##image-canvas", ImVec2(std::max(1.f, ImGui::GetContentRegionAvail().x - sidebar - 8), 0)
			))
			DrawImageComposerCanvas(state);
		ImGui::EndChild();
		ImGui::SameLine();
		if (ImGui::BeginChild("##image-controls", ImVec2(0, 0))) {
			DrawImageComposerPalette(state);
			ToneReadout(state, host);
			if (!state.Parameters.empty()) ImGui::SeparatorText("Named inputs");
			for (size_t input = 0; input < state.Parameters.size();) {
				auto &parameter = state.Parameters[input];
				ImGui::PushID(static_cast<int>(input));
				ImGui::SetNextItemWidth(std::max(80.f, ImGui::GetContentRegionAvail().x - 100.f));
				const bool changed = DrawImageComposerInput(parameter.Name.c_str(), parameter.Default);
				if ((changed && (parameter.Default.index() == 1 || parameter.Default.index() == 2)) ||
					ImGui::IsItemDeactivatedAfterEdit())
					CommitImageComposer(state);
				if (ImGui::SmallButton("Remove input")) {
					const auto name = parameter.Name;
					std::erase_if(state.Bindings, [&](const auto &binding) { return binding.Input == name; });
					state.Parameters.erase(state.Parameters.begin() + static_cast<std::ptrdiff_t>(input));
					CommitImageComposer(state);
				} else
					++input;
				ImGui::PopID();
			}
			ImGui::Separator();
			if (ImGui::BeginCombo("Preview output", state.SelectedOutput.c_str())) {
				for (const auto &output : state.Outputs)
					if (ImGui::Selectable(output.Name.c_str(), state.SelectedOutput == output.Name)) {
						state.SelectedOutput = output.Name;
						CommitImageComposer(state);
					}
				ImGui::EndCombo();
			}
			const auto output =
				std::find_if(state.Outputs.begin(), state.Outputs.end(), [&](const auto &item) {
					return item.Name == state.SelectedOutput;
				});
			if (output != state.Outputs.end()) {
				const bool linear = output->Space == OutputSpace::Linear;
				if (ImGui::BeginCombo("Output space", linear ? "Linear data" : "sRGB colour")) {
					if (ImGui::Selectable("sRGB colour", !linear)) {
						output->Space = OutputSpace::SRGB;
						CommitImageComposer(state);
					}
					if (ImGui::Selectable("Linear data", linear)) {
						output->Space = OutputSpace::Linear;
						CommitImageComposer(state);
					}
					ImGui::EndCombo();
				}
				constexpr std::array<const char *, 3> FORMATS{"RGBA8", "R16F", "RGBA16F"};
				if (ImGui::BeginCombo("Output format", FORMATS[static_cast<size_t>(output->Format)])) {
					for (size_t format = 0; format < FORMATS.size(); ++format)
						if (ImGui::Selectable(
								FORMATS[format], static_cast<size_t>(output->Format) == format
							)) {
							output->Format = static_cast<OutputFormat>(format);
							CommitImageComposer(state);
						}
					ImGui::EndCombo();
				}
			}
			bool wide = state.Storage == Precision::Wide;
			if (ImGui::Checkbox("16-bit intermediates", &wide)) {
				state.Storage = wide ? Precision::Wide : Precision::Byte;
				CommitImageComposer(state);
			}
			(void)RefreshImageComposer(state, host);
			if (state.PreviewWidth != 0 && state.PreviewHeight != 0) {
				ImGui::Text("%u x %u", state.PreviewWidth, state.PreviewHeight);
				if (state.PreviewHandle != nullptr) {
					const float width = std::min(ImGui::GetContentRegionAvail().x, 256.f);
					ImGui::Image(
						ImTextureRef(state.PreviewHandle),
						ImVec2(width, width * state.PreviewHeight / state.PreviewWidth)
					);
				}
			}
			ImGui::InputText("Asset", state.AssetName.data(), state.AssetName.size());
			if (ImGui::Button("Export .atex")) ExportImageComposer(state, host, state.AssetName.data());
			if (host.LivePublish) {
				ImGui::InputText("Live asset", state.LiveAssetName.data(), state.LiveAssetName.size());
				if (ImGui::Button("Publish live graph"))
					PublishLiveImageComposer(state, host, state.LiveAssetName.data());
			}
			if (host.Apply) {
				ImGui::SeparatorText("Apply");
				if (ImGui::RadioButton("Static texture", state.StaticApply)) state.StaticApply = true;
				ImGui::SameLine();
				ImGui::BeginDisabled(!host.LivePublish);
				if (ImGui::RadioButton("Dynamic graph", !state.StaticApply)) state.StaticApply = false;
				ImGui::EndDisabled();
				if (ImGui::BeginCombo("Image slot", state.TargetProperty.c_str())) {
					for (const auto &slot : host.ImageSlots)
						if (ImGui::Selectable(slot.c_str(), state.TargetProperty == slot))
							state.TargetProperty = slot;
					ImGui::EndCombo();
				}
				const bool slotAvailable =
					std::find(host.ImageSlots.begin(), host.ImageSlots.end(), state.TargetProperty) !=
					host.ImageSlots.end();
				ImGui::BeginDisabled(
					!slotAvailable || (!state.StaticApply && !CanApplyLiveImageComposer(state))
				);
				if (ImGui::Button("Apply to selection"))
					ApplyImageComposer(state, host, state.TargetProperty);
				ImGui::EndDisabled();
				ImGui::SameLine();
				if (ImGui::Button("Apply PBR set")) ApplyImageComposerSet(state, host);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("each output named after a slot, such as NormalMap, goes to that slot");
			}
			if (host.Publish) {
				ImGui::SameLine();
				if (ImGui::Button("Publish assets")) host.Publish();
			}
			if (!state.Error.empty())
				ImGui::TextWrapped("%s", state.Error.c_str());
			else if (!state.Notice.empty())
				ImGui::TextWrapped("%s", state.Notice.c_str());
		}
		ImGui::EndChild();
		ImGui::End();
		ImGui::PopStyleColor(3);
	}
}
