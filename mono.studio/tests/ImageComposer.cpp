#include "ImageComposer.hpp"

#include "AssetPublication.hpp"

#include <engine/assets/ContentPolicy.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/bake/ImageGraph.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Paths.hpp>
#include <engine/imagegraph/Reference.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <assetc/ImageGraph.hpp>
#include <chrono>
#include <fstream>
#include <imgui.h>
#include <imgui_internal.h>
#include <iterator>

TEST_SUITE_ID("studio.imagecomposer")
TEST_DEPENDS("engine.imagegraph.document")
TEST_DEPENDS("engine.imagegraph.evaluate")
TEST_DEPENDS("engine.bake.imagegraph")

namespace {
	using namespace engine::imagegraph;
	struct Directory {
		std::filesystem::path Path =
			std::filesystem::temp_directory_path() /
			("studio-imagecomposer-" +
			 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
		Directory() {
			REQUIRE(std::filesystem::create_directory(Path));
		}
		~Directory() {
			std::error_code ignored;
			std::filesystem::remove_all(Path, ignored);
		}
	};
	struct Context {
		ImGuiContext *Previous = ImGui::GetCurrentContext();
		ImGuiContext *Owned = ImGui::CreateContext();
		Context() {
			ImGui::SetCurrentContext(Owned);
			auto &io = ImGui::GetIO();
			io.IniFilename = io.LogFilename = nullptr;
			io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
			io.DisplaySize = {1200, 900};
			io.DeltaTime = 1.f / 60;
			io.Fonts->AddFontDefault();
			io.Fonts->Build();
		}
		~Context() {
			ImGui::SetCurrentContext(Owned);
			if (Owned->WithinFrameScope) ImGui::EndFrame();
			ImGui::DestroyContext(Owned);
			ImGui::SetCurrentContext(Previous);
		}
		void Frame(studio::ImageComposerState &state, const studio::ImageComposerHost &host) {
			ImGui::NewFrame();
			ImGui::SetNextWindowPos({0, 0}, ImGuiCond_Always);
			ImGui::SetNextWindowSize({1150, 850}, ImGuiCond_Always);
			bool open = true;
			studio::DrawImageComposer(state, open, host);
			ImGui::Render();
		}
	};
	void Number(engine::ang::Graph &graph, const std::string &id, const char *key, double number) {
		REQUIRE(graph.Apply(engine::ang::edit::SetParam{id, key, engine::ang::Value(number)}).Ok);
	}
	void Nudge(engine::ang::Graph &graph, const std::string &id, float dx, float dy) {
		const auto *node = graph.FindNode(id);
		REQUIRE(node != nullptr);
		REQUIRE(
			graph.Apply(engine::ang::edit::MoveNode{id, {node->Position.X + dx, node->Position.Y + dy}}).Ok
		);
	}
	std::string Add(engine::ang::Graph &graph, const char *type, float x, float y) {
		const std::string id = graph.NewNodeId(type);
		REQUIRE(graph.Apply(engine::ang::edit::AddNode{{.Id = id, .Def = type, .Position = {x, y}}}).Ok);
		return id;
	}
	void
	Connect(engine::ang::Graph &graph, const std::string &from, const std::string &to, const char *port) {
		const engine::ang::Link link{from, "Image", to, port};
		REQUIRE(engine::ang::CheckNewLink(graph, studio::ImageComposerTypes(), link).Ok);
		REQUIRE(graph.Apply(engine::ang::edit::AddLink{link}).Ok);
	}
	// Graph content as comparable text: ids, kinds, params and links.
	std::string Text(const engine::ang::Graph &graph) {
		std::string text;
		for (const auto &node : graph.Nodes()) {
			text += node.Id + ":" + node.Def + ";";
			for (const auto &[name, value] : node.Params)
				text += name + "=" + std::to_string(value.Hash()) + ",";
		}
		for (const auto &link : graph.Links())
			text += link.FromNode + ">" + link.ToNode + "." + link.ToPort + ";";
		return text;
	}
	Document Fixture() {
		Document document;
		document.Nodes = {
			{"source", Source{"source.png"}, {}, {12, 17}},
			{"solid", Solid{2, 2, {18, 34, 52, 255}}, {}, {30, 40}},
			{"resize", Resize{2, 2, Sampling::Bilinear}, {"source"}, {50, 60}},
			{"crop", Crop{-1, 0, 2, 2}, {"resize"}, {70, 80}},
			{"transform", Transform{2, 2, 1, 0, -1, 1, 90, 1, 1, Sampling::Bilinear}, {"crop"}, {90, 100}},
			{"flip", Flip{true, false}, {"transform"}, {110, 120}},
			{"blend", Blend{.5}, {"solid", "flip"}, {130, 140}}
		};
		document.Outputs = {{"result", "blend"}, {"plain", "solid"}};
		return document;
	}
}

TEST_CASE("composer evaluation caches sources and keeps the last good output", "[studio][imagecomposer]") {
	SECTION("composer cache walks a deeply shared graph once") {
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		const auto solid = state.Graph.Nodes().front().Id;
		Number(state.Graph, solid, "width", 1);
		Number(state.Graph, solid, "height", 1);
		auto prior = solid;
		for (int i = 0; i < 48; ++i) {
			const auto blend = Add(state.Graph, "image.blend", 40, 40);
			Connect(state.Graph, prior, blend, "Background");
			Connect(state.Graph, prior, blend, "Foreground");
			prior = blend;
		}
		REQUIRE(studio::SetImageComposerOutput(state, "image", prior));
		studio::ImageComposerHost host;
		size_t uploads = 0;
		host.Upload = [&](const engine::assets::TextureData &, void *&, std::string &) {
			++uploads;
			return true;
		};
		REQUIRE(studio::RefreshImageComposer(state, host));
		REQUIRE(studio::RefreshImageComposer(state, host));
		CHECK(uploads == 1);
		CHECK(state.Preview.Width == 1);
	}

	SECTION("composer source edits decode once until explicit reload") {
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		Document document;
		document.Nodes = {{"source", Source{"source.png"}, {}, {0, 0}}};
		document.Outputs = {{"image", "source"}};
		Diagnostic diagnostic;
		REQUIRE(studio::LoadImageComposerGraph(document, state.Graph, diagnostic));
		state.Outputs = document.Outputs;
		size_t reads = 0, uploads = 0;
		studio::ImageComposerHost host;
		host.Sources = [&](std::string_view, Image &image, std::string &) {
			++reads;
			image = {1, 1, {std::byte{7}, std::byte{8}, std::byte{9}, std::byte{255}}};
			return true;
		};
		host.Upload = [&](const engine::assets::TextureData &, void *&, std::string &) {
			++uploads;
			return true;
		};
		REQUIRE(studio::RefreshImageComposer(state, host));
		REQUIRE(studio::RefreshImageComposer(state, host));
		CHECK(reads == 1);
		CHECK(uploads == 1);
		Nudge(state.Graph, state.Graph.Nodes().front().Id, 0, 40);
		REQUIRE(studio::RefreshImageComposer(state, host));
		CHECK(uploads == 1);
		studio::ReloadImageComposerSources(state);
		REQUIRE(studio::RefreshImageComposer(state, host));
		CHECK(reads == 2);
		CHECK(uploads == 2);
		const auto accepted = state.Preview.Pixels;
		host.Sources = [](std::string_view, Image &, std::string &failure) {
			failure = "source unavailable";
			return false;
		};
		studio::ReloadImageComposerSources(state);
		CHECK_FALSE(studio::RefreshImageComposer(state, host));
		CHECK(state.Preview.Pixels == accepted);
		CHECK(state.Error == "source: source unavailable");
	}

	SECTION("composer save reopen and export preserve accepted data after refusals") {
		Directory directory;
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		state.SourceRoot = directory.Path;
		const auto solid = state.Graph.Nodes().front().Id;
		Number(state.Graph, solid, "width", 2);
		Number(state.Graph, solid, "height", 1);
		studio::ImageComposerHost host;
		host.BakedRoot = directory.Path / "baked";
		size_t registrations = 0;
		host.Register = [&](std::span<const std::byte> bytes, const std::string &name) {
			++registrations;
			CHECK(name == "made.atex");
			engine::core::ByteReader reader(bytes);
			engine::assets::TextureData texture;
			REQUIRE(engine::assets::Texture::Read(reader, texture));
			CHECK(texture.Width == 2);
			CHECK(texture.Height == 1);
			CHECK(texture.Pixels[3] == std::byte{255});
		};
		REQUIRE(studio::RefreshImageComposer(state, host));
		const auto project = directory.Path / "made.imagegraph";
		REQUIRE(studio::SaveImageComposerProject(state, project));
		studio::ImageComposerState reopened;
		REQUIRE(studio::OpenImageComposerProject(reopened, project));
		REQUIRE(studio::RefreshImageComposer(reopened, host));
		CHECK(reopened.Preview.Pixels == state.Preview.Pixels);
		REQUIRE(studio::ExportImageComposer(state, host, "made"));
		CHECK(registrations == 1);
		const auto canvas = Text(state.Graph);
		const auto image = state.Preview.Pixels;
		const auto broken = directory.Path / "broken.imagegraph";
		{
			std::ofstream file(broken);
			file << "{\"version\":1,\"nodes\":[]}\n";
		}
		CHECK_FALSE(studio::OpenImageComposerProject(state, broken));
		CHECK(Text(state.Graph) == canvas);
		CHECK(state.Preview.Pixels == image);
		// A file-operation diagnostic must not poison a valid cached evaluation.
		REQUIRE(studio::ExportImageComposer(state, host, "made"));
		CHECK(registrations == 2);
		CHECK_FALSE(studio::ExportImageComposer(state, host, "../escape"));
		CHECK(registrations == 2);
		Number(state.Graph, state.Graph.Nodes().front().Id, "width", 0);
		CHECK_FALSE(studio::SaveImageComposerProject(state, project));
		CHECK_FALSE(studio::ExportImageComposer(state, host, "made"));
		CHECK(registrations == 2);
		studio::ImageComposerState prior;
		REQUIRE(studio::OpenImageComposerProject(prior, project));
		REQUIRE(studio::RefreshImageComposer(prior, host));
		CHECK(prior.Preview.Width == 2);
	}

	SECTION("composer GPU adapter caches edits and retains last good output without CPU pixels") {
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		REQUIRE(state.Graph
					.Apply(
						engine::ang::edit::SetParam{
							state.Graph.Nodes().front().Id,
							"colour",
							engine::ang::Value(engine::ang::Vector4{1.f, 64.f / 255.f, 0.f, 1.f})
						}
					)
					.Ok);
		Directory directory;
		studio::ImageComposerHost host;
		host.BakedRoot = directory.Path;
		size_t calls = 0, uploads = 0;
		bool refuse = false;
		host.Gpu = [&](const Document &document,
					   std::string_view output,
					   const TypedSourceResolver &,
					   studio::ImageComposerPreview &preview,
					   Diagnostic &diagnostic) {
			++calls;
			CHECK(output == "image");
			CHECK(document.Parameters.empty());
			CHECK(document.Outputs.front().Space == OutputSpace::Linear);
			CHECK(
				std::get<Solid>(document.Nodes.front().Value).Colour ==
				(std::array<uint8_t, 4>{255, 64, 0, 255})
			);
			if (refuse) {
				diagnostic = {{}, "GPU budget refused"};
				return false;
			}
			preview = {reinterpret_cast<void *>(uintptr_t{7}), 16, 16};
			return true;
		};
		host.Upload = [&](const engine::assets::TextureData &, void *&, std::string &) {
			++uploads;
			return true;
		};
		REQUIRE(studio::RefreshImageComposer(state, host));
		CHECK_FALSE(state.Preview.IsValid());
		CHECK(state.PreviewTexture.Pixels.empty());
		CHECK(state.PreviewWidth == 16);
		Document authored;
		Diagnostic authoredDiagnostic;
		REQUIRE(studio::SaveImageComposerDocument(state, authored, authoredDiagnostic));
		CHECK(authored.Outputs.front().Space == OutputSpace::SRGB);
		CHECK(uploads == 0);
		const auto handle = state.PreviewHandle;
		Nudge(state.Graph, state.Graph.Nodes().front().Id, 33, 0);
		REQUIRE(studio::RefreshImageComposer(state, host));
		CHECK(calls == 1);
		REQUIRE(studio::ExportImageComposer(state, host, "static.atex"));
		CHECK(state.PreviewTexture.Width == 256);
		CHECK(state.PreviewTexture.Pixels[1] == std::byte{64});
		CHECK(state.PreviewTexture.Format == engine::assets::TextureFormat::RGBA8);
		CHECK(state.PreviewHandle == handle);
		CHECK(calls == 1);
		refuse = true;
		Number(state.Graph, state.Graph.Nodes().front().Id, "width", 3);
		CHECK_FALSE(studio::RefreshImageComposer(state, host));
		CHECK(state.PreviewHandle == handle);
		CHECK(state.PreviewWidth == 16);
		CHECK_FALSE(studio::ExportImageComposer(state, host, "refused.atex"));
		CHECK_FALSE(std::filesystem::exists(directory.Path / "refused.atex"));
		CHECK(calls == 2);
	}

	SECTION("composer typed GPU sources distinguish colour data and explicit reload") {
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		Document document;
		document.Nodes = {
			{"colour", Source{"same.png", SourceInterpretation::Colour}, {}, {}},
			{"data", Source{"same.png", SourceInterpretation::Data}, {}, {}}
		};
		document.Outputs = {{"image", "colour"}, {"data", "data", OutputSpace::Linear}};
		Diagnostic diagnostic;
		REQUIRE(studio::LoadImageComposerGraph(document, state.Graph, diagnostic));
		state.Outputs = document.Outputs;
		size_t decodes = 0;
		studio::ImageComposerHost host;
		host.TypedSources = [&](const Source &source, Image &image, std::string &) {
			++decodes;
			image = {
				1,
				1,
				{std::byte{128}, std::byte{128}, std::byte{128}, std::byte{255}},
				source.Interpretation == SourceInterpretation::Colour ? OutputSpace::SRGB
																	  : OutputSpace::Linear
			};
			return true;
		};
		host.Gpu = [&](const Document &resolved,
					   std::string_view output,
					   const TypedSourceResolver &sources,
					   studio::ImageComposerPreview &preview,
					   Diagnostic &) {
			Image image;
			std::string failure;
			const auto &source = std::get<Source>(resolved.Nodes[output == "image" ? 0 : 1].Value);
			REQUIRE(sources(source, image, failure));
			CHECK(image.Space == (output == "image" ? OutputSpace::SRGB : OutputSpace::Linear));
			preview = {nullptr, 1, 1};
			return true;
		};
		REQUIRE(studio::RefreshImageComposer(state, host));
		CHECK(decodes == 1);
		state.SelectedOutput = "data";
		REQUIRE(studio::RefreshImageComposer(state, host));
		CHECK(decodes == 2);
		CHECK(state.SourceVersions.size() == 2);
		state.SelectedOutput = "image";
		REQUIRE(studio::RefreshImageComposer(state, host));
		CHECK(decodes == 2);
		studio::ReloadImageComposerSources(state);
		REQUIRE(studio::RefreshImageComposer(state, host));
		CHECK(decodes == 3);
	}

	SECTION("live composer publication commits accepted graph identity only after host success") {
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		studio::ImageComposerHost host;
		host.LivePublish = [](const Document &, std::string_view name, std::string &accepted, std::string &) {
			accepted = name;
			return true;
		};
		REQUIRE(studio::PublishLiveImageComposer(state, host, "published.aimagegraph"));
		state.TargetProperty = "Image";
		CHECK(studio::CanApplyLiveImageComposer(state));
		const auto key = state.PublishedKey;
		host.LivePublish = [](const Document &, std::string_view, std::string &, std::string &failure) {
			return studio::ReadAssetPublishingKey(
					   std::string(64, '1'), studio::ContentSources::Default(), failure
			)
				.has_value();
		};
		CHECK_FALSE(studio::PublishLiveImageComposer(state, host, "replacement.aimagegraph"));
		CHECK(state.Error == "signing key does not match the configured content publisher");
		CHECK(state.PublishedGraph == "published.aimagegraph");
		CHECK(state.PublishedKey == key);
		CHECK(studio::CanApplyLiveImageComposer(state));
		studio::ReloadImageComposerSources(state);
		CHECK_FALSE(studio::CanApplyLiveImageComposer(state));
		host.LivePublish = [](const Document &, std::string_view name, std::string &accepted, std::string &) {
			accepted = name;
			return true;
		};
		REQUIRE(studio::PublishLiveImageComposer(state, host, "published.aimagegraph"));
		CHECK(state.PublishedKey != key);
	}
}

TEST_CASE(
	"composer authoring keeps node ids, layout and controls through history and reopen",
	"[studio][imagecomposer]"
) {
	SECTION("composer palette places new nodes without overlap and records them") {
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		for (int index = 0; index < 7; ++index) {
			const std::vector<engine::ang::NodeInstance> previous(
				state.Graph.Nodes().begin(), state.Graph.Nodes().end()
			);
			const auto id = studio::AddImageComposerNode(state, "image.solid");
			const auto *added = state.Graph.FindNode(id);
			REQUIRE(added != nullptr);
			const auto &geometry = studio::ImageComposerCanvas(state).Geometry();
			const auto *placed = geometry.Find(id);
			REQUIRE(placed != nullptr);
			for (const auto &node : previous) {
				if (node.Id == id) continue;
				CHECK(placed->Bounds.Min.X >= geometry.Find(node.Id)->Bounds.Max.X);
			}
			CHECK(studio::ImageComposerCanvas(state).Selection() == std::vector<std::string>{id});
		}
		const auto count = state.Graph.Nodes().size();
		REQUIRE(studio::UndoImageComposer(state));
		CHECK(state.Graph.Nodes().size() == count - 1);
		REQUIRE(studio::RedoImageComposer(state));
		CHECK(state.Graph.Nodes().size() == count);
	}

	SECTION("composer canvas roundtrips every 2D operation and named output") {
		const auto document = Fixture();
		engine::ang::Graph graph;
		Diagnostic diagnostic;
		REQUIRE(studio::LoadImageComposerGraph(document, graph, diagnostic));
		Document restored;
		REQUIRE(studio::SaveImageComposerGraph(graph, document.Outputs, restored, diagnostic));
		std::string before, after;
		REQUIRE(Write(document, before, diagnostic));
		REQUIRE(Write(restored, after, diagnostic));
		CHECK(after == before);
		const auto held = Text(graph);
		auto invalid = document;
		invalid.Nodes.back().Inputs[1] = "absent";
		CHECK_FALSE(studio::LoadImageComposerGraph(invalid, graph, diagnostic));
		CHECK(Text(graph) == held);
		REQUIRE(graph.Apply(engine::ang::edit::AddNode{{.Id = "odd", .Def = "image.unsupported"}}).Ok);
		CHECK_FALSE(studio::SaveImageComposerGraph(graph, document.Outputs, restored, diagnostic));
		CHECK_FALSE(diagnostic.Message.empty());
		std::string unchanged;
		REQUIRE(Write(restored, unchanged, diagnostic));
		CHECK(unchanged == before);
	}

	SECTION("composer node ids survive deletion, history and reopen, and never reuse a held output") {
		Directory directory;
		studio::ImageComposerState state;
		state.SourceRoot = directory.Path;
		studio::InitialiseImageComposer(state);
		const auto originalId = state.Graph.Nodes().front().Id;
		const auto copy = studio::AddImageComposerNode(state, "image.solid");
		REQUIRE_FALSE(copy.empty());
		CHECK(copy != originalId);
		Document document;
		Diagnostic diagnostic;
		REQUIRE(studio::SetImageComposerOutput(state, "copy", copy));
		REQUIRE(studio::SaveImageComposerGraph(state.Graph, state.Outputs, document, diagnostic));
		REQUIRE(document.Nodes.size() == 2);
		CHECK(document.Nodes.back().Id == copy);
		CHECK(document.Outputs.back().Node == copy);
		REQUIRE(state.Graph.Apply(engine::ang::edit::RemoveNode{originalId}).Ok);
		studio::CommitImageComposer(state);
		CHECK(state.Outputs.front().Node == "solid");
		// The output on the deleted node stays dangling rather than rebinding.
		CHECK_FALSE(studio::SaveImageComposerGraph(state.Graph, state.Outputs, document, diagnostic));
		REQUIRE(studio::SetImageComposerOutput(state, "image", copy));
		REQUIRE(studio::SaveImageComposerGraph(state.Graph, state.Outputs, document, diagnostic));
		CHECK(document.Nodes.front().Id == copy);
		REQUIRE(studio::UndoImageComposer(state));
		CHECK_FALSE(studio::SaveImageComposerGraph(state.Graph, state.Outputs, document, diagnostic));
		REQUIRE(studio::UndoImageComposer(state));
		REQUIRE(studio::SaveImageComposerGraph(state.Graph, state.Outputs, document, diagnostic));
		CHECK(document.Nodes.back().Id == copy);
		REQUIRE(studio::RedoImageComposer(state));
		REQUIRE(studio::RedoImageComposer(state));
		REQUIRE(studio::SaveImageComposerGraph(state.Graph, state.Outputs, document, diagnostic));
		const auto project = directory.Path / "copies.imagegraph";
		REQUIRE(studio::SaveImageComposerProject(state, project));
		studio::ImageComposerState reopened;
		REQUIRE(studio::OpenImageComposerProject(reopened, project));
		REQUIRE(studio::SaveImageComposerGraph(reopened.Graph, reopened.Outputs, document, diagnostic));
		CHECK(document.Nodes.front().Id == copy);
		CHECK(document.Outputs.front().Node == copy);
		CHECK(document.Outputs.back().Node == copy);
		const auto heldOutput = state.Graph.NewNodeId("image.solid");
		state.Outputs.push_back({"deleted", heldOutput});
		const auto added = studio::AddImageComposerNode(state, "image.solid");
		CHECK(added != heldOutput);
		CHECK_FALSE(studio::SaveImageComposerGraph(state.Graph, state.Outputs, document, diagnostic));
	}

	SECTION("composer real frames reuse pixels across layout edits and track undo and output selection") {
		Context context;
		studio::ImageComposerState state;
		studio::ImageComposerHost host;
		size_t uploads = 0;
		host.Upload = [&](const engine::assets::TextureData &, void *&handle, std::string &) {
			++uploads;
			handle = nullptr;
			return true;
		};
		context.Frame(state, host);
		REQUIRE(state.Preview.IsValid());
		CHECK(uploads == 1);
		context.Frame(state, host);
		CHECK(uploads == 1);
		const auto solid = state.Graph.Nodes().front().Id;
		Nudge(state.Graph, solid, 120, 0);
		studio::CommitImageComposer(state);
		context.Frame(state, host);
		CHECK(uploads == 1);
		studio::ImageComposerCanvas(state).Select({solid});
		Number(state.Graph, solid, "width", 2);
		Number(state.Graph, solid, "height", 1);
		studio::CommitImageComposer(state);
		context.Frame(state, host);
		CHECK(state.Preview.Width == 2);
		CHECK(state.Preview.Height == 1);
		CHECK(uploads == 2);
		REQUIRE(studio::UndoImageComposer(state));
		context.Frame(state, host);
		CHECK(state.Preview.Width == 256);
		REQUIRE(studio::RedoImageComposer(state));
		context.Frame(state, host);
		CHECK(state.Preview.Width == 2);
		const auto flip = Add(state.Graph, "image.flip", 400, 40);
		Connect(state.Graph, solid, flip, "Image");
		REQUIRE(studio::SetImageComposerOutput(state, "flipped", flip));
		context.Frame(state, host);
		CHECK(state.SelectedOutput == "flipped");
		CHECK(state.Error.empty());
		const auto accepted = state.Preview.Pixels;
		Number(state.Graph, solid, "width", 0);
		studio::CommitImageComposer(state);
		context.Frame(state, host);
		CHECK_FALSE(state.Error.empty());
		CHECK(state.Preview.Pixels == accepted);
		const auto count = uploads;
		context.Frame(state, host);
		CHECK(uploads == count);
		const auto *window = ImGui::FindWindowByName("Image Composer");
		REQUIRE(window != nullptr);
		CHECK(window->WasActive);
	}

	SECTION("composer palette inserts a filtered node from the keyboard") {
		Context context;
		studio::ImageComposerState state;
		studio::ImageComposerHost host;
		context.Frame(state, host);
		auto &io = ImGui::GetIO();
		io.AddMousePosEvent(300, 650);
		context.Frame(state, host);
		// Right-click on empty canvas opens the palette. Tab would too, but ImGui also
		// moves keyboard focus into the project path box with it.
		io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
		context.Frame(state, host);
		io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
		context.Frame(state, host);
		REQUIRE(studio::ImageComposerCanvas(state).AddPalette().Open);
		for (const char character : std::string("flip")) {
			io.AddInputCharacter(static_cast<unsigned int>(character));
			context.Frame(state, host);
		}
		CHECK(
			studio::ImageComposerCanvas(state).AddPalette().Matches == std::vector<std::string>{"image.flip"}
		);
		io.AddKeyEvent(ImGuiKey_Enter, true);
		context.Frame(state, host);
		io.AddKeyEvent(ImGuiKey_Enter, false);
		context.Frame(state, host);
		REQUIRE(state.Graph.Nodes().size() == 2);
		CHECK(state.Graph.Nodes().back().Def == "image.flip");
		// The insertion is an undo point.
		REQUIRE(studio::UndoImageComposer(state));
		CHECK(state.Graph.Nodes().size() == 1);
	}

	SECTION("composer named controls roundtrip defaults bindings and undo") {
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		const auto solid = state.Graph.Nodes().front().Id;
		Diagnostic diagnostic;
		REQUIRE(studio::BindImageComposerInput(state, solid, "width", "size", diagnostic));
		REQUIRE(studio::BindImageComposerInput(state, solid, "height", "size", diagnostic));
		REQUIRE(studio::BindImageComposerInput(state, solid, "colour", "tint", diagnostic));
		const auto bindings = state.Bindings.size();
		CHECK_FALSE(studio::BindImageComposerInput(state, solid, "colour", "size", diagnostic));
		CHECK(state.Bindings.size() == bindings);
		CHECK_FALSE(studio::BindImageComposerInput(state, solid, "width", "bad/name", diagnostic));
		Document document;
		REQUIRE(studio::SaveImageComposerDocument(state, document, diagnostic));
		CHECK(document.Parameters.size() == 2);
		CHECK(document.Bindings.size() == 3);
		state.Parameters[0].Default = 2.;
		state.Parameters[1].Default = std::array<uint8_t, 4>{2, 30, 100, 255};
		studio::CommitImageComposer(state);
		studio::ImageComposerHost host;
		REQUIRE(studio::RefreshImageComposer(state, host));
		CHECK(state.Preview.Width == 2);
		CHECK(state.Preview.Pixels.front() == std::byte{2});
		REQUIRE(studio::UndoImageComposer(state));
		CHECK(std::get<double>(state.Parameters[0].Default) == 256.);
		REQUIRE(studio::RedoImageComposer(state));
		CHECK(std::get<double>(state.Parameters[0].Default) == 2.);
		Directory directory;
		REQUIRE(studio::SaveImageComposerProject(state, directory.Path / "named.imagegraph"));
		studio::ImageComposerState reopened;
		REQUIRE(studio::OpenImageComposerProject(reopened, directory.Path / "named.imagegraph"));
		REQUIRE(studio::SaveImageComposerDocument(reopened, document, diagnostic));
		CHECK(document.Parameters.size() == 2);
		CHECK(document.Bindings.size() == 3);
		REQUIRE(studio::RefreshImageComposer(reopened, host));
		CHECK(reopened.Preview.Pixels == state.Preview.Pixels);
		Context context;
		context.Frame(reopened, host);
	}

	SECTION("source and toggle controls preserve binding defaults across Save As") {
		Directory directory;
		const auto nested = directory.Path / "nested";
		REQUIRE(std::filesystem::create_directory(nested));
		std::ofstream(directory.Path / "input.png") << "path rebase fixture";
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		state.SourceRoot = directory.Path;
		Document document;
		document.Nodes = {
			{"source", Source{"input.png", SourceInterpretation::Data}, {}, {}},
			{"flip", Flip{true, false}, {"source"}, {}}
		};
		document.Outputs = {{"image", "flip", OutputSpace::Linear}};
		Diagnostic diagnostic;
		REQUIRE(studio::LoadImageComposerGraph(document, state.Graph, diagnostic));
		state.Outputs = document.Outputs;
		const auto source = state.Graph.Nodes()[0].Id;
		const auto flip = state.Graph.Nodes()[1].Id;
		REQUIRE(studio::BindImageComposerInput(state, source, "path", "source", diagnostic));
		REQUIRE(studio::BindImageComposerInput(state, flip, "horizontal", "reverse", diagnostic));
		CHECK(std::get<bool>(state.Parameters[1].Default));
		CHECK_FALSE(studio::SaveImageComposerProject(state, nested / "escape.imagegraph"));
		CHECK(std::get<std::string>(state.Parameters[0].Default) == "input.png");
		state.SourceRoot = nested;
		REQUIRE(state.Graph
					.Apply(engine::ang::edit::SetParam{source, "path", engine::ang::Value("sub/input.png")})
					.Ok);
		state.Parameters[0].Default = std::string("sub/input.png");
		REQUIRE(studio::SaveImageComposerProject(state, directory.Path / "rebased.imagegraph"));
		CHECK(std::get<std::string>(state.Parameters[0].Default) == "nested/sub/input.png");
		studio::ImageComposerState reopened;
		REQUIRE(studio::OpenImageComposerProject(reopened, directory.Path / "rebased.imagegraph"));
		REQUIRE(studio::SaveImageComposerDocument(reopened, document, diagnostic));
		CHECK(std::get<Source>(document.Nodes[0].Value).Interpretation == SourceInterpretation::Data);
		CHECK(document.Outputs[0].Space == OutputSpace::Linear);
		CHECK(std::get<std::string>(document.Parameters[0].Default) == "nested/sub/input.png");
		CHECK(std::get<bool>(document.Parameters[1].Default));
	}
}

namespace {
	// Every node kind the composer offers. A kind added to the registry without
	// a row here fails the coverage check below, so new nodes get exercised.
	constexpr std::array<std::string_view, 30> EVERY_KIND{
		"image.source",	   "image.solid",		  "image.resize",	"image.crop",
		"image.transform", "image.flip",		  "image.blend",	"image.noise",
		"image.voronoi",   "image.gradient",	  "image.wave",		"image.ramp",
		"image.levels",	   "image.math",		  "image.channels", "image.invert",
		"image.blur",	   "image.normal",		  "image.warp",		"image.mesh_attribute",
		"image.lookup",	   "image.mesh_capsules", "image.mesh_map", "image.project",
		"image.curves",	   "image.normal_blend",  "image.reduce",	"image.scatter",
		"image.phasor",	   "image.polar"
	};
	constexpr double SIDE = 16;

	// Adds a node through the composer and shrinks its extent so the sweep stays cheap.
	std::string Place(studio::ImageComposerState &state, std::string_view kind) {
		const auto id = studio::AddImageComposerNode(state, std::string(kind));
		REQUIRE_FALSE(id.empty());
		const auto def = studio::ImageComposerTypes().FindNode(kind);
		REQUIRE(def != nullptr);
		for (const auto &param : def->Params)
			if ((param.Name == "width" || param.Name == "height") && param.Default.Get<double>() != nullptr)
				Number(state.Graph, id, param.Name.c_str(), SIDE);
		if (kind == "image.source")
			REQUIRE(state.Graph
						.Apply(engine::ang::edit::SetParam{id, "path", engine::ang::Value("source.atex")})
						.Ok);
		return id;
	}

	// A 16 by 16 source texture with a gradient in red and green, so every
	// filter has something to move.
	void WriteSource(const std::filesystem::path &path) {
		Image image;
		image.Width = image.Height = static_cast<uint32_t>(SIDE);
		image.Pixels.resize(image.Width * image.Height * 4);
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x) {
				const auto at = (y * image.Width + x) * 4;
				image.Pixels[at] = std::byte(x * 16);
				image.Pixels[at + 1] = std::byte(y * 16);
				image.Pixels[at + 2] = std::byte(128);
				image.Pixels[at + 3] = std::byte(255);
			}
		engine::assets::TextureData texture;
		std::string failure;
		REQUIRE(engine::bake::ImageGraphTexture(image, texture, failure));
		engine::core::ByteWriter encoded;
		REQUIRE(engine::assets::Texture::Write(encoded, texture));
		std::ofstream file(path, std::ios::binary);
		file.write(
			reinterpret_cast<const char *>(encoded.Bytes().data()), std::streamsize(encoded.Bytes().size())
		);
		REQUIRE(file.good());
	}

	// One quad over the whole UV square, with an x attribute running left to right.
	bool QuadMesh(const MeshAttribute &, MeshAttributeData &out, std::string &) {
		out.UVs = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
		out.Positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
		out.Values = {{0, 0, 0, 1}, {1, 0, 0, 1}, {1, 1, 0, 1}, {0, 1, 0, 1}};
		out.Indices = {0, 1, 2, 0, 2, 3};
		return true;
	}
}

TEST_CASE("fitting levels stretches the measured input as one undo point", "[studio][imagecomposer]") {
	studio::ImageComposerState state;
	studio::InitialiseImageComposer(state);
	Document document;
	document.Nodes = {
		{"ramp", Gradient{64, 1}, {}, {0, 0}},
		{"dim", Levels{0, 1, 0.2, 0.6}, {"ramp"}, {0, 0}},
		{"fit", Levels{}, {"dim"}, {0, 0}},
		{"alone", Levels{}, {"dim"}, {0, 0}}
	};
	document.Outputs = {{"image", "fit", OutputSpace::Linear}};
	Diagnostic diagnostic;
	REQUIRE(studio::LoadImageComposerDocument(state, document, diagnostic));
	const studio::ImageComposerHost host;
	REQUIRE(studio::MeasureImageComposerInput(state, host, "fit"));
	CHECK(state.Measured.Node == "fit");
	CHECK(state.Measured.Values.Pixels == 64);
	REQUIRE(studio::FitImageComposerLevels(state, host, "fit"));
	REQUIRE(studio::RefreshImageComposer(state, host));
	const auto red = [&](size_t x) { return std::to_integer<int>(state.Preview.Pixels[x * 4]); };
	CHECK(red(0) <= 2);
	CHECK(red(63) >= 253);
	CHECK_FALSE(studio::FitImageComposerLevels(state, host, "ramp"));
	CHECK_FALSE(studio::MeasureImageComposerInput(state, host, "ramp"));
	CHECK(state.Error == "connect an input to measure");
	REQUIRE(studio::UndoImageComposer(state));
	REQUIRE(studio::RefreshImageComposer(state, host));
	CHECK(red(0) > 40);
	CHECK_FALSE(studio::UndoImageComposer(state));
}

TEST_CASE("every composer node evaluates in the materials hall graphs", "[studio][imagecomposer]") {
	SECTION("the materials hall's galaxy graph opens and evaluates in the composer") {
		const auto script =
			engine::core::Paths::Base().parent_path() / "assets/examples/Materials/Materials.luau";
		std::ifstream file(script);
		REQUIRE(file.good());
		const std::string text{std::istreambuf_iterator<char>(file), {}};
		const std::string_view opening = "local GALAXY = [==[";
		const auto begin = text.find(opening);
		REQUIRE(begin != std::string::npos);
		const auto end = text.find("]==]", begin);
		REQUIRE(end != std::string::npos);
		Document document;
		engine::imagegraph::Diagnostic diagnostic;
		REQUIRE(
			engine::imagegraph::Read(
				text.substr(begin + opening.size(), end - begin - opening.size()), document, diagnostic
			)
		);
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		INFO(diagnostic.Message);
		REQUIRE(studio::LoadImageComposerDocument(state, document, diagnostic));
		CHECK(state.Outputs.size() == 4);
		CHECK(state.Parameters.size() == 4);
		studio::ImageComposerHost host;
		for (const auto &output : document.Outputs) {
			state.SelectedOutput = output.Name;
			INFO(output.Name << ": " << state.Error);
			REQUIRE(studio::RefreshImageComposer(state, host));
			CHECK(state.Preview.Width == 512);
			CHECK(state.Preview.Height == 512);
		}
	}

	SECTION("every composer node kind is covered by the node sweep") {
		std::vector<std::string> offered;
		for (const auto &type : studio::ImageComposerTypes().Nodes())
			if (type->Category == "Image Composer") offered.push_back(type->Id);
		for (const auto &kind : offered) {
			INFO(kind);
			CHECK(std::find(EVERY_KIND.begin(), EVERY_KIND.end(), kind) != EVERY_KIND.end());
		}
		CHECK(offered.size() == EVERY_KIND.size());
	}

	SECTION("every composer node evaluates, matches the engine and survives save and reopen") {
		Directory directory;
		WriteSource(directory.Path / "source.atex");
		studio::ImageComposerHost host;
		host.Meshes = QuadMesh;
		for (const auto kind : EVERY_KIND) {
			for (const bool optional : {false, true}) {
				const std::string label = std::string(kind) + (optional ? " with optional inputs" : "");
				INFO(label);
				studio::ImageComposerState state;
				studio::InitialiseImageComposer(state);
				state.SourceRoot = directory.Path;
				const auto def = studio::ImageComposerTypes().FindNode(kind);
				REQUIRE(def != nullptr);
				const auto node = Place(state, kind);
				// Each input gets its own feeder: a varied noise field, or a gradient
				// for a Vector port so lookups and warps read real coordinates.
				uint32_t seed = 1;
				for (const auto &port : def->Inputs) {
					if (port.Optional && !optional) continue;
					const bool vector = port.Name == "Vector";
					const auto feeder = Place(state, vector ? "image.gradient" : "image.noise");
					if (!vector) Number(state.Graph, feeder, "seed", seed++);
					Connect(state.Graph, feeder, node, port.Name.c_str());
				}
				REQUIRE(studio::SetImageComposerOutput(state, "result", node));
				if (!studio::RefreshImageComposer(state, host)) FAIL(state.Error);
				const Image composed = state.Preview;
				REQUIRE(composed.IsValid());
				CHECK(composed.Width > 0);

				// The composer must give the engine's own bytes for the saved document.
				Document document, resolved;
				Diagnostic diagnostic;
				REQUIRE(studio::SaveImageComposerDocument(state, document, diagnostic));
				REQUIRE(ResolveInputs(document, {}, resolved, diagnostic));
				Plan plan;
				REQUIRE(Compile(resolved, plan, diagnostic));
				const TypedSourceResolver sources =
					[&](const Source &source, Image &out, std::string &failure) {
						return assetc::ReadImageGraphSourceFileTyped(
							directory.Path,
							directory.Path / "unsaved.imagegraph",
							source,
							engine::assets::ContentPolicy::Process(engine::assets::ContentVerb::Handle),
							out,
							failure
						);
					};
				Image direct;
				INFO(diagnostic.Message);
				REQUIRE(EvaluateWith(resolved, plan, "result", {sources, host.Meshes}, direct, diagnostic));
				CHECK(direct.Pixels == composed.Pixels);

				// A constant result is a node doing nothing; only solid fills and an
				// empty capsule tile are meant to be flat.
				if (kind != "image.solid" && kind != "image.mesh_capsules") {
					bool varied = false;
					for (size_t at = 4; at < composed.Pixels.size() && !varied; ++at)
						varied = composed.Pixels[at] != composed.Pixels[at % 4];
					CHECK(varied);
				}

				const auto project = directory.Path / "sweep.imagegraph";
				REQUIRE(studio::SaveImageComposerProject(state, project));
				studio::ImageComposerState reopened;
				REQUIRE(studio::OpenImageComposerProject(reopened, project));
				reopened.SelectedOutput = "result";
				if (!studio::RefreshImageComposer(reopened, host)) FAIL(reopened.Error);
				CHECK(reopened.Preview.Pixels == composed.Pixels);
			}
		}
	}

	SECTION("the materials hall's rune tablet uses the node kinds and evaluates in the composer") {
		const auto script =
			engine::core::Paths::Base().parent_path() / "assets/examples/Materials/Materials.luau";
		std::ifstream file(script);
		REQUIRE(file.good());
		std::string text{std::istreambuf_iterator<char>(file), {}};
		const std::string_view opening = "local RUNE_TABLET = [==[";
		const auto begin = text.find(opening);
		REQUIRE(begin != std::string::npos);
		const auto end = text.find("]==]", begin);
		REQUIRE(end != std::string::npos);
		// The script fills in its world's rune image and tablet mesh; here a file
		// and the quad resolver stand in for them.
		std::string encoded = text.substr(begin + opening.size(), end - begin - opening.size());
		for (const auto &[placeholder, value] :
			 {std::pair<std::string, std::string>{"@RUNE@", "rune.atex"}, {"@MESH@", "editable-mesh://1"}})
			for (auto at = encoded.find(placeholder); at != std::string::npos; at = encoded.find(placeholder))
				encoded.replace(at, placeholder.size(), value);
		Document document;
		Diagnostic diagnostic;
		INFO(diagnostic.Message);
		REQUIRE(Read(encoded, document, diagnostic));
		for (const auto kind : EVERY_KIND) {
			// A tablet has nothing strewn over it, no ridges and no rays. The graphs of
			// builtin_demos/shared/assets/image/ground and builtin_demos/Reef/assets/image show these.
			if (kind == "image.scatter" || kind == "image.phasor" || kind == "image.polar") continue;
			INFO(kind);
			CHECK(std::any_of(document.Nodes.begin(), document.Nodes.end(), [&](const Node &node) {
				return Kind(node.Value) == kind;
			}));
		}

		Directory directory;
		WriteSource(directory.Path / "rune.atex");
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		state.SourceRoot = directory.Path;
		REQUIRE(studio::LoadImageComposerDocument(state, document, diagnostic));
		studio::ImageComposerHost host;
		host.Meshes = QuadMesh;
		REQUIRE(document.Outputs.size() == 4);
		for (const auto &output : document.Outputs) {
			INFO(output.Name);
			state.SelectedOutput = output.Name;
			if (!studio::RefreshImageComposer(state, host)) FAIL(state.Error);
			CHECK(state.Preview.Width == 256);
			CHECK(state.Preview.Height == 256);
		}
		// The spin input turns the rune's centre, so the colour output, the first,
		// changes.
		state.SelectedOutput = document.Outputs.front().Name;
		REQUIRE(studio::RefreshImageComposer(state, host));
		const auto still = state.Preview.Pixels;
		auto spin = std::find_if(state.Parameters.begin(), state.Parameters.end(), [](const auto &parameter) {
			return parameter.Name == "spin";
		});
		REQUIRE(spin != state.Parameters.end());
		spin->Default = 45.0;
		studio::CommitImageComposer(state);
		REQUIRE(studio::RefreshImageComposer(state, host));
		CHECK(state.Preview.Pixels != still);
	}
}

TEST_CASE("composer graphs exchange with image slots, PBR sets and ImageGraphs", "[studio][imagecomposer]") {
	SECTION("a PBR set bakes each output named after a slot into that slot") {
		Directory directory;
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		state.SourceRoot = directory.Path;
		const auto solid = state.Graph.Nodes().front().Id;
		Number(state.Graph, solid, "width", 2);
		Number(state.Graph, solid, "height", 2);
		REQUIRE(studio::SetImageComposerOutput(state, "ColorMap", solid));
		REQUIRE(studio::SetImageComposerOutput(state, "NormalMap", solid));
		REQUIRE(studio::SetImageComposerOutput(state, "unrelated", solid));
		studio::ImageComposerHost host;
		host.BakedRoot = directory.Path / "baked";
		std::vector<std::string> registered;
		host.Register = [&](std::span<const std::byte>, const std::string &name) {
			registered.push_back(name);
		};
		host.ImageSlots = {"ColorMap", "NormalMap", "RoughnessMap"};
		std::vector<studio::ImageComposerAssignment> applied;
		host.Apply = [&](std::vector<studio::ImageComposerAssignment> assignments) {
			applied = std::move(assignments);
		};
		state.StaticApply = true;
		std::snprintf(state.AssetName.data(), state.AssetName.size(), "%s", "brick.atex");
		// NormalMap holds data, so an sRGB output is refused before anything is baked.
		CHECK_FALSE(studio::ApplyImageComposerSet(state, host));
		CHECK(state.Error.find("Linear") != std::string::npos);
		CHECK(applied.empty());
		for (auto &output : state.Outputs)
			if (output.Name == "NormalMap") output.Space = engine::imagegraph::OutputSpace::Linear;
		const auto selected = state.SelectedOutput;
		REQUIRE(studio::ApplyImageComposerSet(state, host));
		CHECK(state.SelectedOutput == selected);
		REQUIRE(applied.size() == 2);
		CHECK(applied[0].Property == engine::core::Name("ColorMap"));
		CHECK(applied[0].Graph == engine::core::Name("brick_ColorMap.atex"));
		CHECK(applied[0].Static);
		CHECK(applied[1].Graph == engine::core::Name("brick_NormalMap.atex"));
		CHECK(registered == std::vector<std::string>{"brick_ColorMap.atex", "brick_NormalMap.atex"});
		// Dynamic mode needs a current live publication.
		state.StaticApply = false;
		CHECK_FALSE(studio::ApplyImageComposerSet(state, host));
	}

	SECTION("the composer imports from and exports to a selected ImageGraph") {
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		studio::ImageComposerHost host;
		CHECK_FALSE(studio::ImportImageComposerSelection(state, host));
		CHECK_FALSE(studio::ExportImageComposerSelection(state, host));

		// Export writes what the composer would save.
		std::string exported;
		host.ExportSelection = [&](std::string document) { exported = std::move(document); };
		REQUIRE(studio::ExportImageComposerSelection(state, host));
		Document written;
		Diagnostic diagnostic;
		REQUIRE(Read(exported, written, diagnostic));
		REQUIRE(written.Nodes.size() == state.Graph.Nodes().size());

		// Import replaces the canvas with the instance's document.
		Document other = Fixture();
		other.Nodes.erase(other.Nodes.begin(), other.Nodes.begin() + 1);
		other.Nodes = {other.Nodes.front()};
		other.Outputs = {{"plain", other.Nodes.front().Id}};
		std::string encoded;
		REQUIRE(Write(other, encoded, diagnostic));
		host.ImportSelection = [&](std::string &document, std::string &) {
			document = encoded;
			return true;
		};
		REQUIRE(studio::ImportImageComposerSelection(state, host));
		CHECK(state.Outputs.size() == 1);
		CHECK(state.Outputs.front().Name == "plain");
		host.ImportSelection = [](std::string &document, std::string &) {
			document = "{broken";
			return true;
		};
		CHECK_FALSE(studio::ImportImageComposerSelection(state, host));
		CHECK(state.Outputs.front().Name == "plain");
	}

	SECTION("an image slot's graph icon makes a saved graph whose reference becomes the slot value") {
		Directory directory;
		std::ofstream(directory.Path / "brick.png") << "seed fixture";
		studio::ImageComposerState state;
		studio::InitialiseImageComposer(state);
		REQUIRE(studio::CreateImageComposerSlotGraph(state, directory.Path, "NormalMap", "brick.png"));
		CHECK(std::filesystem::is_regular_file(directory.Path / "NormalMap-1.imagegraph"));
		CHECK(state.LinkedGraph == "NormalMap-1.aimagegraph");
		CHECK(state.LinkPending);
		// A numeric slot reads its seed as data and outputs linear values.
		Document document;
		Diagnostic diagnostic;
		REQUIRE(studio::SaveImageComposerDocument(state, document, diagnostic));
		const auto *source = std::get_if<Source>(&document.Nodes.front().Value);
		REQUIRE(source != nullptr);
		CHECK(source->Path == "brick.png");
		CHECK(source->Interpretation == SourceInterpretation::Data);
		CHECK(document.Outputs.front().Space == OutputSpace::Linear);

		std::vector<std::string> published;
		std::vector<studio::ImageComposerAssignment> applied;
		studio::ImageComposerHost host;
		host.LivePublish =
			[&](const Document &, std::string_view name, std::string &accepted, std::string &) {
				published.emplace_back(name);
				accepted = name;
				return true;
			};
		host.Apply = [&](std::vector<studio::ImageComposerAssignment> assignments) {
			applied.insert(applied.end(), assignments.begin(), assignments.end());
		};
		REQUIRE(studio::SaveLinkedImageComposer(state, host));
		REQUIRE(applied.size() == 1);
		CHECK(applied[0].Static);
		CHECK(applied[0].Property.Text() == "NormalMap");
		CHECK(applied[0].Graph.Text() == "imagegraph://NormalMap-1.aimagegraph#image");
		Reference reference;
		REQUIRE(ParseReference(applied[0].Graph.Text(), reference));
		CHECK(reference.Kind == ReferenceKind::Asset);
		// Later saves republish in place and leave the slot alone.
		REQUIRE(studio::SaveLinkedImageComposer(state, host));
		CHECK(published == std::vector<std::string>{"NormalMap-1.aimagegraph", "NormalMap-1.aimagegraph"});
		CHECK(applied.size() == 1);

		// No seed file: a solid graph under the next free name, listed beside the first.
		REQUIRE(studio::CreateImageComposerSlotGraph(state, directory.Path, "Image", ""));
		CHECK(state.LinkedGraph == "Image-1.aimagegraph");
		REQUIRE(studio::CreateImageComposerSlotGraph(state, directory.Path, "NormalMap", ""));
		CHECK(state.LinkedGraph == "NormalMap-2.aimagegraph");
		CHECK(
			studio::ListImageComposerGraphs(directory.Path) ==
			std::vector<std::string>{"Image-1.imagegraph", "NormalMap-1.imagegraph", "NormalMap-2.imagegraph"}
		);
	}
}

TEST_CASE(
	"a hidden composer asks its host for nothing and a still one evaluates once", "[studio][imagecomposer]"
) {
	Context context;
	studio::ImageComposerState state;
	size_t asked = 0, evaluated = 0;
	const std::function<studio::ImageComposerHost()> make = [&] {
		++asked;
		studio::ImageComposerHost host;
		host.Gpu = [&](const Document &,
					   std::string_view,
					   const TypedSourceResolver &,
					   studio::ImageComposerPreview &preview,
					   Diagnostic &) {
			++evaluated;
			preview.Width = preview.Height = 1;
			return true;
		};
		return host;
	};
	const auto frame = [&](bool shown) {
		ImGui::NewFrame();
		ImGui::SetNextWindowPos({0, 0}, ImGuiCond_Always);
		ImGui::SetNextWindowSize({1150, 850}, ImGuiCond_Always);
		ImGui::SetNextWindowCollapsed(!shown, ImGuiCond_Always);
		bool open = true;
		studio::DrawImageComposer(state, open, make);
		ImGui::Render();
	};
	for (int count = 0; count < 5; ++count)
		frame(false);
	CHECK(asked == 0);
	CHECK(evaluated == 0);
	for (int count = 0; count < 5; ++count)
		frame(true);
	const size_t shown = asked;
	CHECK(shown > 0);
	CHECK(evaluated == 1);
	for (int count = 0; count < 5; ++count)
		frame(false);
	CHECK(asked == shown);
	CHECK(evaluated == 1);
}
