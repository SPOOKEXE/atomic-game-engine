#include "ExternalEditor.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

TEST_SUITE_ID("studio.external-editor")

namespace {
	struct Scratch {
		Scratch() : Root(std::filesystem::temp_directory_path() / "atomic-studio-external-editor-test") {
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
		}

		~Scratch() {
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
		}

		std::filesystem::path Root;
	};

	void Overwrite(const std::filesystem::path &path, const std::string_view text) {
		std::ofstream output(path, std::ios::binary | std::ios::trunc);
		REQUIRE(output);
		output << text;
		output.close();
		REQUIRE(output.good());

		// Filesystems with coarse timestamps can otherwise report an unchanged
		// stamp for two writes in one test process.
		std::error_code failure;
		const auto written = std::filesystem::last_write_time(path, failure);
		REQUIRE_FALSE(failure);
		std::filesystem::last_write_time(path, written + std::chrono::seconds(2), failure);
		REQUIRE_FALSE(failure);
	}
}

#if defined(__linux__)

#endif

TEST_CASE("external edits reload until the two editors diverge, then resolve", "[studio][external-editor]") {
	SECTION("external writes reload until both editors diverge") {
		Scratch scratch;
		const std::filesystem::path path = scratch.Root / "World" / "1-Script.luau";
		studio::ExternalDocument document;
		std::string error;
		REQUIRE(studio::StageExternalDocument(path, "first", document, error));

		Overwrite(document.Path, "external");
		std::string reloaded;
		CHECK(
			studio::RefreshExternalDocument(document, "first", reloaded, error) ==
			studio::ExternalRefresh::Reloaded
		);
		CHECK(reloaded == "external");

		Overwrite(document.Path, "second external");
		CHECK(
			studio::RefreshExternalDocument(document, "studio edit", reloaded, error) ==
			studio::ExternalRefresh::Conflict
		);
		CHECK(document.Conflict);

		std::string accepted = "studio edit";
		REQUIRE(studio::AcceptExternalDocument(document, accepted, error));
		CHECK(accepted == "second external");
		CHECK_FALSE(document.Conflict);

		Overwrite(document.Path, "third external");
		CHECK(
			studio::RefreshExternalDocument(document, "studio again", reloaded, error) ==
			studio::ExternalRefresh::Conflict
		);
		REQUIRE(studio::KeepStudioDocument(document, "studio again", error));
		CHECK_FALSE(document.Conflict);
	}

	SECTION("forced external refresh reads even when timestamps match") {
		Scratch scratch;
		studio::ExternalDocument document;
		std::string error;
		REQUIRE(studio::StageExternalDocument(scratch.Root / "source.luau", "old", document, error));
		const auto originalTime = document.Written;
		Overwrite(document.Path, "external draft");
		std::filesystem::last_write_time(document.Path, originalTime);
		std::string reloaded;
		CHECK(
			studio::RefreshExternalDocument(document, "old", reloaded, error) ==
			studio::ExternalRefresh::Unchanged
		);
		CHECK(
			studio::RefreshExternalDocument(document, "old", reloaded, error, true) ==
			studio::ExternalRefresh::Reloaded
		);
		CHECK(reloaded == "external draft");
	}

	SECTION("external conflict clears when the external file returns to baseline") {
		Scratch scratch;
		studio::ExternalDocument document;
		std::string error;
		REQUIRE(studio::StageExternalDocument(scratch.Root / "source.luau", "base", document, error));
		Overwrite(document.Path, "external edit");
		std::string reloaded;
		REQUIRE(
			studio::RefreshExternalDocument(document, "studio edit", reloaded, error, true) ==
			studio::ExternalRefresh::Conflict
		);
		REQUIRE(document.Conflict);

		Overwrite(document.Path, "base");
		std::error_code timestampFailure;
		std::filesystem::last_write_time(
			document.Path, document.Written + std::chrono::seconds(2), timestampFailure
		);
		REQUIRE_FALSE(timestampFailure);
		const std::string_view current = GENERATE("base", "studio edit");
		const bool force = GENERATE(false, true);
		CHECK(
			studio::RefreshExternalDocument(document, current, reloaded, error, force) ==
			studio::ExternalRefresh::Unchanged
		);
		CHECK_FALSE(document.Conflict);
		CHECK(reloaded.empty());
		CHECK(document.Baseline == "base");
	}

	SECTION("external conflict resolves when Studio converges without a new file write") {
		Scratch scratch;
		studio::ExternalDocument document;
		std::string error;
		REQUIRE(studio::StageExternalDocument(scratch.Root / "source.luau", "base", document, error));
		const std::string external = GENERATE(std::string("external edit"), std::string{});
		Overwrite(document.Path, external);
		std::string reloaded;
		REQUIRE(
			studio::RefreshExternalDocument(document, "studio edit", reloaded, error, true) ==
			studio::ExternalRefresh::Conflict
		);
		const auto written = document.Written;
		CHECK(
			studio::RefreshExternalDocument(document, "studio edit", reloaded, error) ==
			studio::ExternalRefresh::Conflict
		);
		CHECK(document.Written == written);

		SECTION("Studio matches the external content") {
			CHECK(
				studio::RefreshExternalDocument(document, external, reloaded, error) ==
				studio::ExternalRefresh::Unchanged
			);
			CHECK(reloaded.empty());
			CHECK_FALSE(document.Conflict);
			CHECK(document.Baseline == external);
		}
		SECTION("Studio returns to baseline") {
			CHECK(
				studio::RefreshExternalDocument(document, "base", reloaded, error) ==
				studio::ExternalRefresh::Reloaded
			);
			CHECK(reloaded == external);
			CHECK_FALSE(document.Conflict);
			CHECK(document.Baseline == external);
		}
		SECTION("Studio still differs from both versions") {
			CHECK(
				studio::RefreshExternalDocument(document, "another edit", reloaded, error) ==
				studio::ExternalRefresh::Conflict
			);
			CHECK(document.Conflict);
			CHECK(document.Baseline == "base");
		}
		SECTION("a later external edit replaces the cached conflict") {
			Overwrite(document.Path, "new external edit");
			REQUIRE(
				studio::RefreshExternalDocument(document, "studio edit", reloaded, error, true) ==
				studio::ExternalRefresh::Conflict
			);
			CHECK(
				studio::RefreshExternalDocument(document, external, reloaded, error) ==
				studio::ExternalRefresh::Conflict
			);
			CHECK(
				studio::RefreshExternalDocument(document, "new external edit", reloaded, error) ==
				studio::ExternalRefresh::Unchanged
			);
			CHECK(document.Baseline == "new external edit");
			CHECK_FALSE(document.Conflict);
		}
		SECTION("resolution rereads external changes with the same timestamp") {
			Overwrite(document.Path, "new external edit");
			std::error_code timestampFailure;
			std::filesystem::last_write_time(document.Path, written, timestampFailure);
			REQUIRE_FALSE(timestampFailure);
			CHECK(
				studio::RefreshExternalDocument(document, external, reloaded, error) ==
				studio::ExternalRefresh::Conflict
			);
			CHECK(document.Baseline == "base");
			CHECK(
				studio::RefreshExternalDocument(document, "new external edit", reloaded, error) ==
				studio::ExternalRefresh::Unchanged
			);
			CHECK(document.Baseline == "new external edit");
		}
	}
}

TEST_CASE("external editor commands open at the caret", "[studio][external-editor]") {
	studio::ExternalEditorSettings settings;
	const std::filesystem::path file = "dir/My Script.luau";
	const std::string at = file.string() + ":12:5";

	settings.Kind = studio::ExternalEditorKind::System;
	CHECK(studio::ExternalEditorCommand(settings, file, 12, 5).empty());

	settings.Kind = studio::ExternalEditorKind::VisualStudioCode;
	CHECK(
		studio::ExternalEditorCommand(settings, file, 12, 5) == std::vector<std::string>{"code", "--goto", at}
	);
	// With a folder it opens as the workspace, and the file inside it.
	CHECK(
		studio::ExternalEditorCommand(settings, file, 12, 5, "workspace") ==
		std::vector<std::string>{"code", "workspace", "--goto", at}
	);

	settings.Kind = studio::ExternalEditorKind::Zed;
#if defined(__linux__)
	CHECK(studio::ExternalEditorCommand(settings, file, 12, 5).front() == "zeditor");
#endif
	settings.Executable = "/opt/zed";
	CHECK(studio::ExternalEditorCommand(settings, file, 12, 5) == std::vector<std::string>{"/opt/zed", at});

	settings.Kind = studio::ExternalEditorKind::Custom;
	settings.Executable = "nvim-qt";
	settings.Arguments = "-- \"+call cursor({line}, {column})\" {file}";
	CHECK(
		studio::ExternalEditorCommand(settings, file, 12, 5) ==
		std::vector<std::string>{"nvim-qt", "--", "+call cursor(12, 5)", file.string()}
	);

	settings.Arguments = "--folder={folder} {file}";
	CHECK(
		studio::ExternalEditorCommand(settings, file, 1, 1, "workspace") ==
		std::vector<std::string>{"nvim-qt", "--folder=workspace", file.string()}
	);

	// Lines below one are clamped rather than handed to the editor.
	settings.Arguments = "{file}:{line}";
	CHECK(
		studio::ExternalEditorCommand(settings, file, 0, 0) ==
		std::vector<std::string>{"nvim-qt", file.string() + ":1"}
	);

	settings.Executable.clear();
	CHECK(studio::ExternalEditorCommand(settings, file, 1, 1).empty());
}

TEST_CASE(
	"external documents are named safely and refuse failed reads and writes", "[studio][external-editor]"
) {
	SECTION("external editor choices have stable readable spellings") {
		for (size_t index = 0; index < studio::EXTERNAL_EDITOR_KIND_COUNT; index++) {
			const auto kind = static_cast<studio::ExternalEditorKind>(index);
			CHECK(studio::ExternalEditorKindOf(studio::Describe(kind)) == kind);
		}
		CHECK_FALSE(studio::ExternalEditorKindOf("unknown").has_value());

		studio::ExternalEditorSettings custom;
		custom.Kind = studio::ExternalEditorKind::Custom;
		std::string error;
		CHECK_FALSE(studio::LaunchExternalEditor(custom, "source.luau", error));
		CHECK_FALSE(error.empty());
	}

	SECTION("external document paths contain no authored traversal") {
		const std::filesystem::path path =
			studio::ExternalDocumentPath("root", "../World", "../../Shader", "glsl");
		CHECK(path.parent_path() == std::filesystem::path("root") / "___World");
		CHECK(path.filename() == "______Shader.glsl");
		CHECK(
			studio::ExternalDocumentPath("root", "Rings", "Door", "luau") ==
			std::filesystem::path("root/Rings/Door.luau")
		);
	}

	SECTION("external document reports buffered write failure") {
		std::error_code failure;
		if (!std::filesystem::is_character_file("/dev/full", failure)) SKIP("/dev/full is unavailable");
		std::ofstream probe("/dev/full", std::ios::binary);
		if (!probe) SKIP("/dev/full is not writable");
		probe.close();
		studio::ExternalDocument document;
		document.Path = "/dev/full";
		document.Baseline = "previous";
		document.Conflict = true;
		document.ConflictingText = "external";
		const auto written = document.Written;
		std::string error;
		CHECK_FALSE(studio::KeepStudioDocument(document, "new text", error));
		CHECK(document.Baseline == "previous");
		CHECK(document.Written == written);
		CHECK(document.Conflict);
		CHECK(document.ConflictingText == "external");
		CHECK_FALSE(error.empty());
	}

	SECTION("external document rejects a read error") {
		const std::filesystem::path path = "/proc/self/mem";
		std::ifstream probe(path, std::ios::binary);
		if (!probe) SKIP("/proc/self/mem is unavailable");
		char byte = 0;
		probe.read(&byte, 1);
		if (!probe.bad()) SKIP("/proc/self/mem does not fail at offset zero");
		std::error_code failure;
		const auto written = std::filesystem::last_write_time(path, failure);
		if (failure) SKIP("/proc/self/mem timestamp is unavailable");

		studio::ExternalDocument document;
		document.Path = path;
		document.Baseline = "baseline";
		document.Written = written + std::chrono::seconds(1);
		document.Conflict = true;
		document.ConflictingText = "external edit";
		const auto originalWritten = document.Written;
		std::string text = "studio edit";
		std::string error;
		SECTION("accept external") {
			CHECK_FALSE(studio::AcceptExternalDocument(document, text, error));
			CHECK(text == "studio edit");
		}
		SECTION("refresh") {
			std::string reloaded;
			CHECK(
				studio::RefreshExternalDocument(document, text, reloaded, error, true) ==
				studio::ExternalRefresh::Failed
			);
			CHECK(reloaded.empty());
		}
		CHECK(document.Baseline == "baseline");
		CHECK(document.Written == originalWritten);
		CHECK(document.Conflict);
		CHECK(document.ConflictingText == "external edit");
		CHECK_FALSE(error.empty());
	}

	SECTION("external documents do not overwrite other drafts") {
		Scratch scratch;
		const auto first = studio::ExternalDocumentPath(scratch.Root, "World A", "Script", "luau");
		const auto second = studio::ExternalDocumentPath(scratch.Root, "World_A", "Script", "luau");
		std::filesystem::create_directories(first.parent_path());
		Overwrite(first, "existing user file");
		studio::ExternalDocument a;
		studio::ExternalDocument b;
		studio::ExternalDocument detached;
		std::string error;
		REQUIRE(studio::StageExternalDocument(first, "first draft", a, error));
		REQUIRE(studio::StageExternalDocument(second, "second draft", b, error));
		REQUIRE(studio::StageExternalDocument(first, "detached draft", detached, error));
		CHECK(a.Path != b.Path);
		CHECK(a.Path != detached.Path);
		// A taken name is numbered rather than truncated. Both world names reduce
		// to one folder, so the second world's draft takes the next number.
		CHECK(a.Path.filename() == "Script-2.luau");
		CHECK(b.Path.filename() == "Script-3.luau");
		CHECK(detached.Path.filename() == "Script-4.luau");
		std::string text;
		REQUIRE(studio::AcceptExternalDocument(a, text, error));
		CHECK(text == "first draft");
		REQUIRE(studio::AcceptExternalDocument(b, text, error));
		CHECK(text == "second draft");
		std::ifstream existing(first);
		std::getline(existing, text);
		CHECK(text == "existing user file");
		const auto oldPath = a.Path;
		REQUIRE(studio::KeepStudioDocument(a, "updated", error));
		CHECK(a.Path == oldPath);
		REQUIRE(studio::AcceptExternalDocument(a, text, error));
		CHECK(text == "updated");

		const auto blocked = scratch.Root / "not-a-directory";
		Overwrite(blocked, "keep");
		studio::ExternalDocument failed;
		CHECK_FALSE(studio::StageExternalDocument(blocked / "source.luau", "ignored", failed, error));
		CHECK_FALSE(failed.Active());
		CHECK_FALSE(error.empty());

		const auto emptyName = scratch.Root / "missing-name" / "";
		CHECK_FALSE(studio::StageExternalDocument(emptyName, "ignored", failed, error));
		CHECK_FALSE(std::filesystem::exists(emptyName.parent_path()));
	}

	SECTION("external documents accept empty and multi-buffer content") {
		Scratch scratch;
		studio::ExternalDocument document;
		std::string error;
		REQUIRE(studio::StageExternalDocument(scratch.Root / "source.luau", "base", document, error));
		const size_t size = GENERATE(size_t{0}, size_t{8192}, size_t{8193});
		const std::string contents(size, 'x');
		Overwrite(document.Path, contents);
		std::string text = "studio edit";
		REQUIRE(studio::AcceptExternalDocument(document, text, error));
		CHECK(text == contents);
		CHECK(document.Baseline == contents);
	}

	SECTION("external document names are claimed atomically") {
		Scratch scratch;
		const auto world = scratch.Root / "World";
		std::filesystem::create_directories(world);
		Overwrite(world / "source.luau", "keep");
		constexpr size_t COUNT = 8;
		std::array<studio::ExternalDocument, COUNT> documents;
		std::array<std::string, COUNT> errors;
		std::array<bool, COUNT> staged{};
		std::array<std::thread, COUNT> threads;
		for (size_t index = 0; index < COUNT; ++index) {
			threads[index] = std::thread([&, index] {
				staged[index] = studio::StageExternalDocument(
					world / "source.luau", std::to_string(index), documents[index], errors[index]
				);
			});
		}
		for (auto &thread : threads)
			thread.join();
		for (size_t index = 0; index < COUNT; ++index) {
			REQUIRE(staged[index]);
			for (size_t other = 0; other < index; ++other)
				CHECK(documents[index].Path != documents[other].Path);
			std::string text;
			REQUIRE(studio::AcceptExternalDocument(documents[index], text, errors[index]));
			CHECK(text == std::to_string(index));
		}
		std::ifstream sentinel(world / "source.luau");
		std::string text;
		std::getline(sentinel, text);
		CHECK(text == "keep");
	}

	SECTION("releasing an external document removes its file") {
		Scratch scratch;
		studio::ExternalDocument document;
		std::string error;
		const auto path = studio::ExternalDocumentPath(scratch.Root, "World", "Script", "luau");
		REQUIRE(studio::StageExternalDocument(path, "print(1)", document, error));
		const std::filesystem::path world = document.Path.parent_path();
		REQUIRE(std::filesystem::exists(document.Path));

		studio::ReleaseExternalDocument(document);
		CHECK_FALSE(document.Active());
		// The world's folder held nothing else, so it goes as well; the root stays.
		CHECK_FALSE(std::filesystem::exists(world));
		CHECK(std::filesystem::exists(world.parent_path()));
	}
}
