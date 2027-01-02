// The material graph preview: the selected `MaterialGraph` on a shape, with the
// values of the selected `Material` when that is an instance of one. Drawn by
// the Material Preview panel and beside the Material Graph panel's canvas.
//
// **Compiled for a world of its own, under a namespace of its own, rather than
// demanded from the world.** A world compiles the shaders its materials name and
// nothing else, so a graph no part uses yet would never reach the renderer through
// it - and asking the world to demand one would be editor state in the world, which
// `mono.studio/AGENTS.md` forbids. So the panel compiles the graph's document
// the way the world would (`CompileMaterialGraph`), puts the surface and the world's
// modules it includes into a world that holds nothing else, and has the shader library
// make that one's shader behind the frames, as it does for every world. It draws through
// the shared preview slot under `studio.material-preview`, like the mesh and procedural
// previews. A document that does not compile leaves the last one that did on the shape.
//
// **Two captured images, alternating**, so the picture on screen is never the
// texture being replaced while the draw data that shows it is still in flight.

#include "EditorState.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/View.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/MakeDrawInstance.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/ui/Theme.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <studio/Editor.hpp>

namespace studio {
	namespace {
		// The namespace the preview's shader and view live under.
		const engine::core::Name PREVIEW_OWNER("studio.material-preview");
		// What the shader of a graph without a name is called inside it.
		const engine::core::Name NAMELESS("studio.material-preview/graph");
		// Frames a capture waits after the last, so the draw data showing the
		// older image has retired before that image is replaced.
		constexpr uint32_t CAPTURE_SPACING = 4;
		// The picture's side, in pixels.
		constexpr uint32_t PREVIEW_SIDE = 384;
		// Radians a second the turntable turns.
		constexpr float TURN_RATE = 0.6f;

		const char *const SHAPES[] = {"Sphere", "Cube", "Plane"};

		engine::core::Name ShapeMesh(int shape) {
			static const engine::core::Name names[] = {
				engine::core::Name("studio.preview/material-sphere"),
				engine::core::Name("studio.preview/material-cube"),
				engine::core::Name("studio.preview/material-plane"),
			};
			return names[std::clamp(shape, 0, 2)];
		}
	}

	bool Editor::UpdateMaterialPreview() {
		MaterialGraphPanel &panel = State->MaterialGraph;
		if (panel.Frame == ImGui::GetFrameCount()) return MaterialPreviewGraph != engine::ecs::NULL_ENTITY;
		panel.Frame = ImGui::GetFrameCount();
		++MaterialPreviewAge;
		if (Universe == nullptr) {
			MaterialPreviewGraph = {};
			return false;
		}
		ENGINE_PROFILE_CAT("material preview graph", engine::core::ProfileCategory::Render);

		// A graph, an instance of one, or a part wearing an instance.
		const WorldId world = SelectionWorld.IsValid() ? static_cast<WorldId>(SelectionWorld) : WorldId{};
		engine::ecs::Entity graph = engine::ecs::NULL_ENTITY, material = engine::ecs::NULL_ENTITY;
		if (world.IsValid() && Selection.size() == 1)
			Universe->Enter(world, [&](engine::ecs::Store &store) {
				const engine::ecs::Entity selected = Selection.front();
				if (!store.Alive(selected)) return;
				if (store.IsA(selected, engine::scene::MaterialGraphClass())) {
					graph = selected;
					return;
				}
				material = store.Has<engine::scene::MaterialRef>(selected)
							   ? selected
							   : engine::scene::MaterialOf(store, selected);
				graph = engine::scene::MaterialGraphNamed(
					store, engine::scene::MaterialShaderOf(store, material)
				);
			});
		if (graph != engine::ecs::NULL_ENTITY) {
			if (MaterialPreviewWorld != world || MaterialPreviewGraph != graph) {
				panel.PreviewWorld = nullptr;
				panel.PreviewKey = 0;
			}
			MaterialPreviewWorld = world;
			MaterialPreviewGraph = graph;
			panel.Material = material;
		}
		// Selecting something else keeps the graph that was shown.
		if (MaterialPreviewGraph == engine::ecs::NULL_ENTITY ||
			!Universe->NameOf(MaterialPreviewWorld).IsValid()) {
			MaterialPreviewGraph = {};
			return false;
		}
		Universe->Enter(MaterialPreviewWorld, [&](engine::ecs::Store &store) {
			graph = MaterialPreviewGraph;
			const engine::scene::ShaderSource *source =
				store.Alive(graph) && store.IsA(graph, engine::scene::MaterialGraphClass())
					? store.Get<engine::scene::ShaderSource>(graph)
					: nullptr;
			if (source == nullptr) {
				MaterialPreviewGraph = {};
				return;
			}
			const engine::core::Name name = store.InstanceNameOf(graph);
			MaterialPreviewName = name;
			// The instance may have gone, or been pointed at another graph.
			if (engine::scene::MaterialShaderOf(store, panel.Material) != name) panel.Material = {};
			panel.Look = engine::scene::MaterialLook(store, panel.Material);
			panel.Permutations = engine::scene::GraphPermutationsOf(store, graph);
			panel.Instances.clear();
			for (const engine::ecs::Entity instance : panel.Permutations.Materials)
				panel.Instances.emplace_back(
					store.InstanceNameOf(instance).Text(),
					store.Get<engine::scene::MaterialRef>(instance)->Keywords.Text()
				);

			const auto *held = store.Get<engine::scene::MaterialRef>(panel.Material);
			const engine::core::Name keywords = held == nullptr ? engine::core::Name{} : held->Keywords;
			uint64_t key = store.Identity();
			for (const uint64_t part :
				 {graph.Id,
				  uint64_t(source->Revision),
				  uint64_t(name.Id()),
				  uint64_t(keywords.Id()),
				  engine::scene::ShaderModuleStamp(store)})
				key = (key ^ part) * 0x9e3779b97f4a7c15ull;
			if (key == panel.PreviewKey) return;
			panel.PreviewKey = key;
			CompileMaterialPreview(store, source->Code, keywords.Text());
		});
		if (MaterialPreviewGraph == engine::ecs::NULL_ENTITY) return false;
		PrepareMaterialPreview();
		return true;
	}

	void Editor::PrepareMaterialPreview() {
		MaterialGraphPanel &panel = State->MaterialGraph;
		panel.PreviewReady = false;
		if (panel.PreviewWorld == nullptr) return;
		(void)engine::render::PrepareWorldShaders(
			*panel.PreviewWorld, PREVIEW_OWNER, Shaders, Renderer, nullptr, false, ShaderEditsNow()
		);
		panel.PreviewReady = Renderer.HasShader(panel.PreviewShader, PREVIEW_OWNER);
		if (!panel.PreviewWritten) return;
		const auto *const made = Shaders.Find(panel.PreviewShader, PREVIEW_OWNER);
		MaterialPreviewError = made == nullptr ? std::string() : made->AttemptError;
	}

	void Editor::CompileMaterialPreview(
		engine::ecs::Store &store, const std::string &document, std::string_view keywords
	) {
		MaterialGraphPanel &panel = State->MaterialGraph;
		panel.PreviewWritten = false;
		const std::string name(MaterialPreviewName.Text());
		engine::scene::CompiledGraph compiled = engine::scene::CompileMaterialGraph(document, name);
		MaterialPreviewError = compiled.Error;
		if (!compiled.Error.empty()) return;
		if (const std::string set = engine::scene::ShaderKeywordSet(compiled.Source, keywords); !set.empty())
			compiled.Source = engine::scene::ComposeLayers(compiled.Source, {}, set).Source;
		// The world's own modules, as the world's shader library would resolve them. The engine's
		// answer to their names in any world.
		std::vector<std::pair<std::string, std::string>> modules;
		const engine::render::ShaderModuleResolver resolve =
			[&](std::string_view module) -> std::optional<std::string> {
			engine::scene::ShaderText held =
				engine::scene::ShaderModuleTextOf(store, engine::core::Name(module));
			if (!held.Found) return std::nullopt;
			if (held.Source != engine::ecs::NULL_ENTITY) modules.emplace_back(module, held.Code);
			return std::move(held.Code);
		};
		const engine::core::Name shader = name.empty() ? NAMELESS : MaterialPreviewName;
		MaterialPreviewError = engine::render::AssembleShader(shader.Text(), compiled.Source, resolve).Error;
		if (!MaterialPreviewError.empty()) return;

		if (panel.PreviewWorld == nullptr || panel.PreviewShader != shader) {
			// Another graph may have the name of the last one, whose shader goes first.
			panel.PreviewWorld = std::make_unique<engine::ecs::Store>(PREVIEW_OWNER.Text());
			(void)engine::render::PrepareWorldShaders(
				*panel.PreviewWorld, PREVIEW_OWNER, Shaders, Renderer, nullptr, false, ShaderEditsNow()
			);
			panel.PreviewShader = shader;
			engine::scene::MaterialRef material;
			material.Shader = shader;
			panel.PreviewWorld->Set(panel.PreviewWorld->Create(), material);
		}
		engine::ecs::Store &own = *panel.PreviewWorld;
		// Moving a node or writing a comment changes the document and not this.
		const auto write = [&](engine::ecs::ClassId kind, std::string_view called, const std::string &code) {
			engine::ecs::Entity script = engine::ecs::NULL_ENTITY;
			own.Each<const engine::scene::ShaderSource>([&](engine::ecs::Entity entity,
															const engine::scene::ShaderSource &) {
				if (own.IsA(entity, kind) && own.InstanceNameOf(entity).Text() == called) script = entity;
			});
			if (script == engine::ecs::NULL_ENTITY) script = own.CreateInstance(kind, called);
			if (own.Get<engine::scene::ShaderSource>(script)->Code != code)
				(void)engine::scene::SetShaderSource(own, script, code);
		};
		// One the world has no more is the engine's again, or none.
		std::vector<engine::ecs::Entity> gone;
		own.Each<const engine::scene::ShaderSource>([&](engine::ecs::Entity entity,
														const engine::scene::ShaderSource &) {
			if (own.IsA(entity, engine::scene::ShaderModuleClass()) &&
				std::ranges::find(
					modules, own.InstanceNameOf(entity).Text(), &std::pair<std::string, std::string>::first
				) == modules.end())
				gone.push_back(entity);
		});
		for (const engine::ecs::Entity entity : gone)
			own.Destroy(entity);
		for (const auto &[called, code] : modules)
			write(engine::scene::ShaderModuleClass(), called, code);
		write(engine::scene::ShaderScriptClass(), shader.Text(), compiled.Source);
		panel.PreviewWritten = true;
	}

	void Editor::DrawMaterialPreviewPicture(float side) {
		if (MaterialPreviewTurning) MaterialPreviewOrbit += TURN_RATE * ImGui::GetIO().DeltaTime;
		side = std::min(side, ImGui::GetContentRegionAvail().x);
		if (MaterialPreviewHandle != nullptr && side > 8.0f) {
			ImGui::Image(ImTextureRef(MaterialPreviewHandle), ImVec2(side, side));
			// Dragging the picture turns it.
			if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
				MaterialPreviewOrbit += ImGui::GetIO().MouseDelta.x * 0.01f;
		} else {
			ImGui::TextDisabled("Rendering...");
		}
		MaterialPreviewWanted = State->MaterialGraph.PreviewReady;
	}

	void Editor::DrawMaterialPreview() {
		// The Material Graph panel draws after this one and may ask again.
		MaterialPreviewWanted = false;
		if (!ShowMaterialPreview) return;
		if (!BeginPanel("Material Preview", &ShowMaterialPreview)) {
			ImGui::End();
			return;
		}
		if (!UpdateMaterialPreview()) {
			ImGui::TextDisabled("Select a MaterialGraph, or a Material that uses one.");
			ImGui::End();
			return;
		}
		ImGui::TextUnformatted(
			MaterialPreviewName.Text().data(),
			MaterialPreviewName.Text().data() + MaterialPreviewName.Text().size()
		);
		ImGui::SetNextItemWidth(120);
		ImGui::Combo("##shape", &MaterialPreviewShape, SHAPES, 3);
		ImGui::SameLine();
		ImGui::Checkbox("Turn", &MaterialPreviewTurning);
		if (!MaterialPreviewError.empty()) {
			ImGui::PushStyleColor(ImGuiCol_Text, engine::ui::WarningColour());
			ImGui::TextWrapped("%s", MaterialPreviewError.c_str());
			ImGui::PopStyleColor();
		}
		DrawMaterialPreviewPicture(ImGui::GetContentRegionAvail().y);
		ImGui::End();
	}

	bool Editor::RenderMaterialPreviewSlot() {
		using namespace engine;
		if (!MaterialPreviewWanted || Renderer.Backend().Device == nullptr ||
			MaterialPreviewAge < CAPTURE_SPACING) {
			return false;
		}
		ENGINE_PROFILE_CAT("material preview", core::ProfileCategory::Render);
		// The shapes, uploaded once.
		if (!MaterialPreviewMeshes) {
			const assets::BuiltinMesh shapes[] = {
				assets::BuiltinMesh::Sphere, assets::BuiltinMesh::Cube, assets::BuiltinMesh::Plane
			};
			for (int index = 0; index < 3; ++index) {
				if (!Renderer.AddMesh(ShapeMesh(index), assets::MakeBuiltin(shapes[index]))) {
					ENGINE_WARN("material preview: the renderer refused the {} mesh", SHAPES[index]);
				}
			}
			MaterialPreviewMeshes = true;
		}
		scene::DrawInstance instance = scene::MakeDrawInstance(
			{}, scene::Bounds{}, scene::Visual{}, &State->MaterialGraph.Look, nullptr, 0
		);
		instance.Mesh = ShapeMesh(MaterialPreviewShape);
		instance.HalfExtent = MaterialPreviewShape == 2 ? core::Vector3{1, 0.01f, 1} : core::Vector3{1, 1, 1};
		instance.Shader = State->MaterialGraph.PreviewShader;
		// The plane (on XZ, facing up) stands to face the camera.
		const glm::quat turn = glm::angleAxis(MaterialPreviewOrbit, glm::vec3(0, 1, 0));
		const glm::quat stand = MaterialPreviewShape == 2 ? glm::angleAxis(1.5707963f, glm::vec3(1, 0, 0))
														  : glm::quat(1, 0, 0, 0);
		instance.Frame = core::CFrame(core::Vector3{}, turn * stand);

		scene::Camera camera;
		camera.FieldOfViewRadians = 0.6109f;
		camera.NearPlane = 0.05f;
		camera.FarPlane = 50.0f;
		render::SceneTarget target;
		target.Width = target.Height = PREVIEW_SIDE;
		render::View view;
		view.Camera = camera;
		view.CameraFrame = core::CFrame::LookAt(core::Vector3{0.0f, 1.2f, 4.2f}, core::Vector3{});
		view.Instances = std::span<const scene::DrawInstance>(&instance, 1);
		view.Target = &target;
		view.Slot = PreviewSlot();
		view.WorldName = PREVIEW_OWNER;
		if (LastPostProcessShader.IsValid()) {
			Renderer.ClearPostProcessShader();
			LastPostProcessShader = {};
		}
		Renderer.Render(std::span<const render::View>(&view, 1), Overlay, nullptr, true, &Interface);

		// Into the image not on screen, then show it.
		const int next = MaterialPreviewShown == 0 ? 1 : 0;
		if (!MaterialPreviewTextures[next].IsValid()) {
			MaterialPreviewTextures[next] =
				core::Name(std::string("studio.material-preview/image") + std::to_string(next));
		}
		if (render::CaptureSceneTexture(Renderer, PreviewSlot(), MaterialPreviewTextures[next])) {
			if (void *handle = Renderer.TextureHandle(MaterialPreviewTextures[next]); handle != nullptr) {
				MaterialPreviewHandle = handle;
				MaterialPreviewShown = next;
			}
		}
		MaterialPreviewAge = 0;
		return true;
	}
}
