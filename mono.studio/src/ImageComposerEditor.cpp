#include "AssetPublication.hpp"
#include "EditorState.hpp"
#include "ImageComposer.hpp"

#include <engine/assets/ContentPolicy.hpp>
#include <engine/assets/LocalStore.hpp>
#include <engine/bake/ImageGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/imagegraph/Reference.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/compute/ImageGraph.hpp>
#include <engine/render/compute/ImageGraphMeshes.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/ImageGraph.hpp>

#include <algorithm>
#include <assetc/ImageGraph.hpp>
#include <chrono>
#include <cstdio>
#include <imgui.h>
#include <studio/Assets.hpp>
#include <studio/Editor.hpp>
#include <studio/PropertySelection.hpp>
#include <thread>
#include <unordered_set>

namespace studio {
	void Editor::ReleaseImageComposerPreview() {
		ComposerApply = {};
		ImageGraphInputEdits.clear();
		if (ImageComposer == nullptr) return;
		if (ImageComposer->PreviewOwner.IsValid()) Renderer.DropContentOwner(ImageComposer->PreviewOwner);
		ImageComposer->UploadedSources.clear();
		ImageComposer->PreviewHandle = nullptr;
		ImageComposer->PreviewWidth = ImageComposer->PreviewHeight = 0;
		ImageComposer->Attempt.clear();
		ReloadImageComposerSources(*ImageComposer);
	}
	void Editor::OpenImageComposerFor(std::string_view property, std::string_view value) {
		ShowImageComposer = true;
		ComposerOpen.emplace(std::string(property), std::string(value));
		ImGui::SetWindowFocus("Image Composer");
	}
	bool Editor::TakeImageComposerOpen() {
		if (!ComposerOpen || ImageComposer == nullptr) return false;
		const auto [property, value] = std::move(*ComposerOpen);
		ComposerOpen.reset();
		auto &state = *ImageComposer;
		InitialiseImageComposer(state);
		state.TargetProperty = property;
		state.LinkedGraph.clear();
		state.LinkedProperty.clear();
		state.LinkPending = false;
		engine::imagegraph::Reference reference;
		if (!engine::imagegraph::ParseReference(value, reference)) {
			// A texture (or nothing): a new saved graph that reads it, linked to the slot.
			return CreateImageComposerSlotGraph(state, state.ProjectRoot, property, value);
		}
		state.StaticApply = false;
		std::string graph = reference.Name;
		std::string document;
		if (reference.Kind == engine::imagegraph::ReferenceKind::Instance && Universe &&
			SelectionWorld.IsValid())
			Universe->Enter(SelectionWorld, [&](engine::ecs::Store &store) {
				store.Each<const engine::scene::ImageGraph>([&](engine::ecs::Entity,
																const engine::scene::ImageGraph &item) {
					if (item.InstanceKey.Text() != reference.Name) return;
					graph = std::string(item.Graph.Text());
					document = item.Document;
				});
			});
		// A script-authored graph carries its own document; edits stay in the
		// Composer until saved as a project or published.
		if (!document.empty()) {
			engine::imagegraph::Document parsed;
			engine::imagegraph::Diagnostic diagnostic;
			if (!engine::imagegraph::Read(document, parsed, diagnostic) ||
				!LoadImageComposerDocument(state, parsed, diagnostic)) {
				state.Error = diagnostic.Message;
				return false;
			}
			state.SelectedOutput = reference.Output;
			state.Notice = "Editing script graph " + reference.Name + " for " + property;
			return false;
		}
		if (!graph.ends_with(".aimagegraph")) {
			state.Error = "no saved graph behind " + value;
			return false;
		}
		// Published `a/b.aimagegraph` was cooked from the raw project `a/b.imagegraph`.
		const auto project =
			state.ProjectRoot /
			(graph.substr(0, graph.size() - std::string_view(".aimagegraph").size()) + ".imagegraph");
		std::error_code error;
		if (!std::filesystem::is_regular_file(project, error)) {
			state.Error = "no saved project " + project.filename().string() + " for " + graph;
			return false;
		}
		std::snprintf(state.ProjectPath.data(), state.ProjectPath.size(), "%s", project.string().c_str());
		std::snprintf(state.LiveAssetName.data(), state.LiveAssetName.size(), "%s", graph.c_str());
		if (!OpenImageComposerProject(state, project)) return false;
		state.SelectedOutput = reference.Output;
		// An asset reference reads the graph itself, so Save republishes it in place.
		if (reference.Kind == engine::imagegraph::ReferenceKind::Asset) {
			state.LinkedGraph = graph;
			state.LinkedProperty = property;
		}
		state.Notice = "Editing " + project.filename().string() + " for " + property;
		return false;
	}
	void Editor::DrawImageComposer() {
		if (!ShowImageComposer) return;
		if (ImageComposer == nullptr) {
			const auto paths = engine::assets::DefaultLocalPaths();
			ImageComposer = std::make_unique<ImageComposerState>();
			ImageComposer->SourceRoot = paths.Raw;
			ImageComposer->ProjectRoot = paths.Raw;
			ImageComposer->StoreRoot = paths.Baked;
			std::snprintf(
				ImageComposer->ProjectPath.data(),
				ImageComposer->ProjectPath.size(),
				"%s",
				(paths.Raw / "composer.imagegraph").string().c_str()
			);
			ImageComposer->PreviewOwner = engine::core::Name(
				"studio.composer/" + std::to_string(reinterpret_cast<uintptr_t>(ImageComposer.get()))
			);
			ImageComposer->PreviewNames = {
				engine::core::Name("studio.composer/graph"), engine::core::Name("studio.composer/output")
			};
		}
		const bool linkNew = TakeImageComposerOpen();
		const WorldId sourceWorld = SelectionWorld.IsValid() ? static_cast<WorldId>(SelectionWorld) : Active;
		const auto sourceOwner =
			Universe && sourceWorld.IsValid() ? Universe->NameOf(sourceWorld) : engine::core::Name{};
		// What the panel works with. Asked for only when something of the panel is on screen: a tab
		// behind another one costs its place in the dock and no more.
		const auto makeHost = [&] {
			const auto paths = engine::assets::DefaultLocalPaths();
			// Pixels of an editable image are not in the graph, so a preview that reads one is made again
			// when any of them changes.
			const auto &authored = ImageComposer->Graph.Nodes();
			const bool readsImages = std::any_of(authored.begin(), authored.end(), [](const auto &node) {
				if (node.Def != "image.source") return false;
				const auto path = node.Params.find("path");
				const auto *text =
					path == node.Params.end() ? nullptr : path->second.template Get<std::string>();
				return text != nullptr && engine::imagegraph::IsEditableImageReference(*text);
			});
			if (readsImages) {
				uint64_t version = 0;
				if (Universe && sourceWorld.IsValid())
					Universe->Enter(sourceWorld, [&](engine::ecs::Store &store) {
						store.Observe<engine::scene::EditableImage>();
						version = store.ComponentChangeVersion<engine::scene::EditableImage>();
					});
				if (ImageComposer->LocalSourceWorld != sourceOwner ||
					ImageComposer->LocalSourceVersion != version) {
					ImageComposer->LocalSourceWorld = sourceOwner;
					ImageComposer->LocalSourceVersion = version;
					ReloadImageComposerSources(*ImageComposer);
				}
			}
			ImageComposerHost host;
			host.BakedRoot = paths.Baked;
			if (Universe && sourceWorld.IsValid())
				host.Meshes = [this, sourceWorld](
								  const engine::imagegraph::MeshAttribute &node,
								  engine::imagegraph::MeshAttributeData &out,
								  std::string &failure
							  ) {
					bool copied = false;
					Universe->Enter(sourceWorld, [&](engine::ecs::Store &store) {
						copied = engine::render::EditableMeshResolver(store)(node, out, failure);
					});
					return copied;
				};
			if (Renderer.Backend().Device != nullptr)
				host.Gpu = [this, sourceOwner](
							   const engine::imagegraph::Document &document,
							   std::string_view output,
							   const engine::imagegraph::TypedSourceResolver &sources,
							   ImageComposerPreview &preview,
							   engine::imagegraph::Diagnostic &diagnostic
						   ) {
					using namespace engine;
					ENGINE_PROFILE_CAT("image composer GPU preview", core::ProfileCategory::Images);
					auto &state = *ImageComposer;
					imagegraph::Plan plan;
					if (!imagegraph::Compile(document, plan, diagnostic)) return false;
					const auto selected =
						std::find_if(document.Outputs.begin(), document.Outputs.end(), [&](const auto &item) {
							return item.Name == output;
						});
					if (selected == document.Outputs.end()) {
						diagnostic = {{}, "select a graph output"};
						return false;
					}
					std::vector<bool> needed(document.Nodes.size(), false);
					needed[plan.Outputs[static_cast<size_t>(selected - document.Outputs.begin())]] = true;
					for (auto index = plan.Order.rbegin(); index != plan.Order.rend(); ++index)
						if (needed[*index])
							for (const auto input : plan.Inputs[*index])
								needed[input] = true;
					std::unordered_set<std::string> wanted;
					for (size_t index = 0; index < document.Nodes.size(); ++index)
						if (needed[index])
							if (const auto *source =
									std::get_if<imagegraph::Source>(&document.Nodes[index].Value))
								wanted.insert(
									std::to_string(static_cast<unsigned>(source->Interpretation)) + ":" +
									source->Path
								);
					std::vector<render::ImageGraphSourceBinding> bindings;
					std::unordered_set<std::string> bound;
					for (size_t index = 0; index < document.Nodes.size(); ++index) {
						const auto *source = std::get_if<imagegraph::Source>(&document.Nodes[index].Value);
						if (source == nullptr) continue;
						const auto key = std::to_string(static_cast<unsigned>(source->Interpretation)) + ":" +
										 source->Path;
						if (!bound.insert(key).second) continue;
						if (imagegraph::IsEditableImageReference(source->Path)) {
							bindings.push_back(
								{source->Path, core::Name(source->Path), sourceOwner, source->Interpretation}
							);
							continue;
						}
						if (!wanted.contains(key)) {
							bindings.push_back(
								{source->Path,
								 core::Name(source->Path),
								 state.PreviewOwner,
								 source->Interpretation}
							);
							continue;
						}

						imagegraph::Image image;
						std::string failure;
						if (!sources(*source, image, failure)) {
							diagnostic = {document.Nodes[index].Id, failure};
							return false;
						}
						auto held = std::find_if(
							state.UploadedSources.begin(),
							state.UploadedSources.end(),
							[&](const auto &entry) { return entry.Key == key; }
						);
						if (held == state.UploadedSources.end())
							held = std::find_if(
								state.UploadedSources.begin(),
								state.UploadedSources.end(),
								[&](const auto &entry) { return !wanted.contains(entry.Key); }
							);
						if (held == state.UploadedSources.end()) {
							if (state.UploadedSources.size() >= imagegraph::Limits::MaximumNodes) {
								diagnostic = {{}, "source texture budget exceeded"};
								return false;
							}
							state.UploadedSources.push_back(
								{{},
								 core::Name(
									 "studio.composer/source-" + std::to_string(state.UploadedSources.size())
								 ),
								 0}
							);
							held = std::prev(state.UploadedSources.end());
						}
						const auto version = state.SourceVersions.at(key);
						if (held->Key != key || held->Version != version) {
							assets::TextureData texture;
							if (!bake::ImageGraphTexture(image, texture, failure) ||
								!Renderer.AddTexture(held->Texture, texture, state.PreviewOwner)) {
								diagnostic = {
									document.Nodes[index].Id,
									failure.empty() ? "source upload failed" : failure
								};
								return false;
							}
							held->Key = key;
							held->Version = version;
						}
						bindings.push_back(
							{source->Path, held->Texture, state.PreviewOwner, source->Interpretation}
						);
					}
					if (!engine::render::SetImageGraph(
							Renderer,
							state.PreviewOwner,
							state.PreviewNames[0],
							document,
							bindings,
							diagnostic
						))
						return false;
					const auto evaluate = [&] {
						return engine::render::EvaluateImageGraph(
							Renderer,
							state.PreviewOwner,
							state.PreviewNames[0],
							output,
							state.PreviewNames[1],
							diagnostic
						);
					};
					auto evaluation = evaluate();
					// A preview is one request, so a sliced evaluation is waited out, briefly.
					const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
					while (evaluation == render::ImageGraphEvaluation::Pending &&
						   std::chrono::steady_clock::now() < deadline) {
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
						evaluation = evaluate();
					}
					if (evaluation == render::ImageGraphEvaluation::Pending) {
						diagnostic = {{}, "GPU preview did not finish in time"};
						return false;
					}
					if (evaluation == render::ImageGraphEvaluation::Refused) return false;
					preview.Handle = Renderer.TextureHandle(state.PreviewNames[1], state.PreviewOwner);
					if (preview.Handle == nullptr ||
						!Renderer.TextureSize(
							state.PreviewNames[1], preview.Width, preview.Height, state.PreviewOwner
						)) {
						diagnostic = {{}, "GPU output is unavailable"};
						return false;
					}
					for (auto &source : state.UploadedSources)
						if (!wanted.contains(source.Key)) {
							(void)Renderer.DropTexture(source.Texture, state.PreviewOwner);
							source.Key.clear();
							source.Version = 0;
						}
					if (evaluation == render::ImageGraphEvaluation::Updated) ++VisualResourceRevision;
					return true;
				};
			host.Register = [this](std::span<const std::byte> bytes, const std::string &name) {
				RegisterBakedAsset(bytes, name);
				RefreshStoreContents();
			};
			host.LivePublish = [this, paths](
								   const engine::imagegraph::Document &document,
								   std::string_view name,
								   std::string &accepted,
								   std::string &failure
							   ) {
				if (AssetSigningKey[0] == '\0') {
					ShowAssets = true;
					failure = "enter a signing key in Assets before publishing";
					return false;
				}
				if (!ReadAssetPublishingKey(AssetSigningKey, Content, failure)) return false;
				engine::bake::CookedImageGraph cooked;
				const auto &state = *ImageComposer;
				const auto project = state.SourceRoot / ".imagegraph-source-context";
				if (!assetc::CookImageGraphProject(
						state.SourceRoot,
						project,
						document,
						name,
						engine::assets::ContentPolicy::Process(engine::assets::ContentVerb::Handle),
						cooked,
						failure
					) ||
					!assetc::PublishCookedImageGraph(paths.Baked, cooked, failure))
					return false;
				if (!PublishAssets(AssetSigningKey)) {
					failure = AssetStatus;
					return false;
				}
				for (const auto &source : cooked.Sources) {
					engine::core::ByteWriter encoded;
					if (engine::assets::Texture::Write(encoded, source.Texture))
						RegisterBakedAsset(encoded.Bytes(), source.Name);
				}
				RebuildContentClients();
				accepted = cooked.Name;
				return true;
			};
			if (Universe != nullptr && SelectionWorld.IsValid() &&
				AuthorityOf(SelectionWorld) == EditAuthority::Authoritative) {
				Universe->Enter(SelectionWorld, [&](engine::ecs::Store &store) {
					host.ImageSlots = ImageComposerSlots(store, Selection);
				});
				host.Apply = [this](std::vector<ImageComposerAssignment> assignments) {
					ComposerApply = {SelectionWorld, Selection, std::move(assignments)};
				};
			}
			// Import and export work on exactly one selected ImageGraph.
			Entity selectedGraph{};
			bool graphEditable = false;
			if (Universe != nullptr && SelectionWorld.IsValid() && Selection.size() == 1)
				Universe->Enter(SelectionWorld, [&](engine::ecs::Store &store) {
					if (store.Get<engine::scene::ImageGraph>(Selection.front()) != nullptr)
						selectedGraph = Selection.front();
				});
			graphEditable = selectedGraph && AuthorityOf(SelectionWorld) == EditAuthority::Authoritative;
			if (selectedGraph) {
				host.ImportSelection = [this, selectedGraph](std::string &document, std::string &failure) {
					bool found = false;
					Universe->Enter(SelectionWorld, [&](engine::ecs::Store &store) {
						if (const auto *graph = store.Get<engine::scene::ImageGraph>(selectedGraph)) {
							document = graph->Document;
							found = true;
						}
					});
					if (!found || document.empty()) {
						failure = "the selected ImageGraph has no script document";
						return false;
					}
					return true;
				};
			}
			if (graphEditable)
				host.ExportSelection = [this, selectedGraph](std::string document) {
					ComposerExport =
						PendingComposerExport{SelectionWorld, selectedGraph, std::move(document)};
				};
			host.Publish = [this] {
				if (AssetSigningKey[0] != '\0')
					PublishAssets(AssetSigningKey);
				else {
					ShowAssets = true;
					ImGui::SetWindowFocus("Assets");
				}
			};
			return host;
		};
		// A new slot graph publishes once and links; a refusal (no signing key) leaves Save to retry.
		if (linkNew) (void)SaveLinkedImageComposer(*ImageComposer, makeHost());
		if (ShowImageComposer && TakePanelClose("Image Composer")) ShowImageComposer = false;
		studio::DrawImageComposer(*ImageComposer, ShowImageComposer, makeHost);
	}
}
