// Cloth from both languages: a script builds a group, a lattice and an anchor,
// the world steps it, and the lattice's methods read and move its particles.

#include <engine/deform/ClothSystem.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scripthost.cloth")
TEST_DEPENDS("engine.deform.clothsystem")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	std::string Answer(Language language, const std::string &build, const std::string &read) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("cloth");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		if (!runtime->Run(build.c_str())) return "error: " + std::string(runtime->LastError());
		for (int i = 0; i < 30; ++i)
			engine::deform::StepCloth(store, 1.0f / 60.0f, false);
		if (!runtime->Run(read.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}
}

TEST_CASE("both languages build cloth and read its particles", "[scripting][cloth]") {
	const std::string luau = Answer(
		Language::Luau,
		R"(
		local group = Instance.new("ClothGroup")
		group.CollideWithParts = false
		group.ShowStress = true
		group.Parent = workspace
		local lattice = Instance.new("ClothLattice")
		lattice.Columns = 4
		lattice.Rows = 3
		lattice.CFrame = CFrame.new(0, 10, 0)
		lattice.Name = "Sheet"
		lattice.Parent = group
		local anchor = Instance.new("ClothAnchor")
		anchor.Edge = Enum.ClothEdge.Top
		anchor.Parent = lattice
	)",
		R"(
		local lattice = workspace:FindFirstChild("Sheet", true)
		local top = lattice:GetParticle(0, 2)
		local bottom = lattice:GetParticle(0, 0)
		local placed = lattice:PlaceParticle(1, 0, Vector3.new(7, 7, 7))
		local stress = lattice.Parent.ShowStress
		lattice.Parent.ShowStress = false
		workspace.Name = `{#lattice:GetParticles()} {math.round(top.Y)} {bottom.Y < 8} {placed} {lattice:GetParticle(1, 0).X} {lattice:GetParticle(9, 9) == nil} {stress} {lattice.Parent.ShowStress}`
	)"
	);
	const std::string javascript = Answer(
		Language::JavaScript,
		R"(
		const group = Instance.new("ClothGroup");
		group.CollideWithParts = false;
		group.ShowStress = true;
		group.Parent = workspace;
		const lattice = Instance.new("ClothLattice");
		lattice.Columns = 4;
		lattice.Rows = 3;
		lattice.CFrame = CFrame.new(0, 10, 0);
		lattice.Name = "Sheet";
		lattice.Parent = group;
		const anchor = Instance.new("ClothAnchor");
		anchor.Edge = Enum.ClothEdge.Top;
		anchor.Parent = lattice;
	)",
		R"(
		const sheet = workspace.FindFirstChild("Sheet", true);
		const top = sheet.GetParticle(0, 2);
		const bottom = sheet.GetParticle(0, 0);
		const placed = sheet.PlaceParticle(1, 0, Vector3.new(7, 7, 7));
		const stress = sheet.Parent.ShowStress;
		sheet.Parent.ShowStress = false;
		workspace.Name = `${sheet.GetParticles().length} ${Math.round(top.Y)} ${bottom.Y < 8} ${placed} ${sheet.GetParticle(1, 0).X} ${sheet.GetParticle(9, 9) == null} ${stress} ${sheet.Parent.ShowStress}`;
	)"
	);
	// ShowStress set from each language, read back and cleared.
	CHECK(luau == "12 12 true true 7 true true false");
	CHECK(javascript == luau);
}

namespace {
	// The distinct piece ids in `labels`, joined by commas.
	std::string IdsOf(std::span<const uint32_t> labels) {
		std::vector<uint32_t> ids(labels.begin(), labels.end());
		std::sort(ids.begin(), ids.end());
		ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
		std::string out;
		for (const uint32_t id : ids)
			out += (out.empty() ? "" : ",") + std::to_string(id);
		return out;
	}

	// What a script read in each phase, and C++'s own reading of the Net
	// group's sheet once it tore.
	struct PieceRun {
		std::array<std::string, 2> Reads;
		std::string Ids;
		std::string PieceList;
		bool StretchAgrees = false;
	};

	// The deform case `a lattice pulled past TearStretch tears, and Mend
	// rejoins it`'s scene built by a script: two steps, the first read (which
	// pins particle (2, 0) and drags it to (0, -10, 0)), two more steps and
	// the second read, then C++ reads the same sheet.
	PieceRun RunPieces(
		Language language, const std::string &build, const std::string &first, const std::string &second
	) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("pieces");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		PieceRun run;
		if (!runtime->Run(build.c_str())) FAIL(runtime->LastError());
		for (int i = 0; i < 2; ++i)
			engine::deform::StepCloth(store, 1.0f / 60.0f, true);
		if (!runtime->Run(first.c_str())) FAIL(runtime->LastError());
		run.Reads[0] = std::string(store.InstanceNameOf(workspace).Text());
		for (int i = 0; i < 2; ++i)
			engine::deform::StepCloth(store, 1.0f / 60.0f, true);
		if (!runtime->Run(second.c_str())) FAIL(runtime->LastError());
		run.Reads[1] = std::string(store.InstanceNameOf(workspace).Text());

		const auto net = store.FindFirstChild(workspace, "Net");
		const auto sheet = store.FindFirstChild(net, "Sheet");
		const auto particles = engine::deform::ParticlesOf(store, sheet);
		REQUIRE(particles.has_value());
		run.Ids = IdsOf(particles->Pieces);
		for (const auto &piece : engine::deform::PiecesOf(store, net))
			run.PieceList +=
				std::to_string(piece.Id) + (piece.Held ? "h" : "f") + std::to_string(piece.Particles) + " ";
		// Each particle's share, read again from the links the step left.
		std::vector<float> most(particles->Positions.size(), 0.0f);
		for (const auto &link : engine::deform::LinksOf(store, sheet)) {
			if (link.Torn || link.Kind == engine::deform::LinkKind::Tether) continue;
			const float share = (particles->Positions[link.B] - particles->Positions[link.A]).Magnitude() /
								(link.Rest * 1.5f);
			most[link.A] = std::max(most[link.A], share);
			most[link.B] = std::max(most[link.B], share);
		}
		run.StretchAgrees = engine::deform::StretchOf(store, sheet) == most;
		return run;
	}

	// The same scene and drag from C++ alone, as the deform case runs it:
	// the pieces of its sheet once it tore.
	std::string EngineCaseIds() {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("engine case");
		const auto group = store.CreateInstance(engine::scene::ClothGroupClass());
		const auto lattice = store.CreateInstance(engine::scene::ClothLatticeClass());
		store.SetParent(lattice, group);
		auto *row = store.GetMutable<engine::scene::ClothLattice>(lattice);
		row->Columns = row->Rows = 6;
		row->Width = row->Height = 2;
		row->Origin = engine::core::CFrame(engine::core::Vector3(0, 10, 0));
		row->TearStretch = 1.5f;
		store.GetMutable<engine::scene::ClothGroup>(group)->CollideWithParts = false;
		const auto pole = store.CreateInstance(engine::scene::PartClass());
		store.GetMutable<engine::scene::Transform>(pole)->Frame =
			engine::core::CFrame(engine::core::Vector3(0, 11, 0));
		const auto anchor = store.CreateInstance(engine::scene::ClothAnchorClass());
		store.SetParent(anchor, lattice);
		store.GetMutable<engine::scene::ClothAnchor>(anchor)->Target = pole;
		for (int i = 0; i < 2; ++i)
			engine::deform::StepCloth(store, 1.0f / 60.0f, true);
		REQUIRE(engine::deform::Pin(store, lattice, 2, 0, true));
		REQUIRE(engine::deform::Place(store, lattice, 2, 0, engine::core::Vector3(0, -10, 0)));
		for (int i = 0; i < 2; ++i)
			engine::deform::StepCloth(store, 1.0f / 60.0f, true);
		return IdsOf(engine::deform::ParticlesOf(store, lattice)->Pieces);
	}
}

TEST_CASE("both languages read a torn cloth's pieces as the engine finds them", "[scripting][cloth]") {
	// Net is the engine case's sheet. Calm holds two unsewn lattices that
	// never tear (TearStretch 0, and 0.5, which is ignored; a script cannot
	// write NaN), so two pieces, the first held by an anchor where it was
	// built. Empty has no lattice, Stray is under no
	// group, and Fresh is made in the first read and asked before any step.
	const PieceRun luau = RunPieces(
		Language::Luau,
		R"(
		local function sheet(name, parent, tear)
			local lattice = Instance.new("ClothLattice")
			lattice.Columns = 6
			lattice.Rows = 6
			lattice.Width = 2
			lattice.Height = 2
			lattice.CFrame = CFrame.new(0, 10, 0)
			lattice.TearStretch = tear
			lattice.Name = name
			lattice.Parent = parent
			return lattice
		end
		local net = Instance.new("ClothGroup")
		net.CollideWithParts = false
		net.Name = "Net"
		net.Parent = workspace
		local pole = Instance.new("Part")
		pole.CFrame = CFrame.new(0, 11, 0)
		local anchor = Instance.new("ClothAnchor")
		anchor.Target = pole
		anchor.Parent = sheet("Sheet", net, 1.5)
		local calm = Instance.new("ClothGroup")
		calm.CollideWithParts = false
		calm.Name = "Calm"
		calm.Parent = workspace
		Instance.new("ClothAnchor").Parent = sheet("Held", calm, 0)
		sheet("Loose", calm, 0.5)
		local empty = Instance.new("ClothGroup")
		empty.Name = "Empty"
		empty.Parent = workspace
		sheet("Stray", workspace, 1.5)
	)",
		R"(
		local net = workspace.Net
		local whole = net:GetPieces()
		local calm = workspace.Calm:GetPieces()
		local fresh = Instance.new("ClothGroup")
		fresh.Parent = workspace
		local held = workspace.Calm.Held:GetStretch()
		local least = math.huge
		for _, share in held do least = math.min(least, share) end
		local raised = not pcall(function() return workspace:GetPieces() end)
			and not pcall(function() return net:GetStretch() end)
		workspace.Name = `{#whole} {whole[1].Id} {whole[1].Held} {whole[1].Particles} {whole[1].Stretch < 1}`
			.. ` | {#calm} {calm[1].Id} {calm[1].Held} {calm[2].Id} {calm[2].Held} {least > 0.9}`
			.. ` | {#workspace.Empty:GetPieces()} {#fresh:GetPieces()} {#workspace.Stray:GetParticlePieces()}`
			.. ` {#workspace.Stray:GetStretch()} {raised}`
		net.Sheet:PinParticle(2, 0)
		net.Sheet:PlaceParticle(2, 0, Vector3.new(0, -10, 0))
	)",
		R"(
		local pieces = workspace.Net:GetPieces()
		local labels = workspace.Net.Sheet:GetParticlePieces()
		local stretch = workspace.Net.Sheet:GetStretch()
		local ids, total, ok = {}, 0, #labels == #stretch
		for _, share in stretch do ok = ok and share >= 0 and share <= 1 end
		for _, piece in pieces do
			table.insert(ids, piece.Id)
			total += piece.Particles
			local count, most = 0, 0
			for i, label in labels do
				if label == piece.Id then
					count += 1
					most = math.max(most, stretch[i])
				end
			end
			ok = ok and labels[piece.Id + 1] == piece.Id and count == piece.Particles and most == piece.Stretch
		end
		workspace.Name = `{table.concat(ids, ",")} {total} {#labels} {labels[3] ~= labels[1]} {ok}`
	)"
	);
	const PieceRun javascript = RunPieces(
		Language::JavaScript,
		R"(
		const sheet = (name, parent, tear) => {
			const lattice = Instance.new("ClothLattice");
			lattice.Columns = 6;
			lattice.Rows = 6;
			lattice.Width = 2;
			lattice.Height = 2;
			lattice.CFrame = CFrame.new(0, 10, 0);
			lattice.TearStretch = tear;
			lattice.Name = name;
			lattice.Parent = parent;
			return lattice;
		};
		const net = Instance.new("ClothGroup");
		net.CollideWithParts = false;
		net.Name = "Net";
		net.Parent = workspace;
		const pole = Instance.new("Part");
		pole.CFrame = CFrame.new(0, 11, 0);
		const anchor = Instance.new("ClothAnchor");
		anchor.Target = pole;
		anchor.Parent = sheet("Sheet", net, 1.5);
		const calm = Instance.new("ClothGroup");
		calm.CollideWithParts = false;
		calm.Name = "Calm";
		calm.Parent = workspace;
		Instance.new("ClothAnchor").Parent = sheet("Held", calm, 0);
		sheet("Loose", calm, 0.5);
		const empty = Instance.new("ClothGroup");
		empty.Name = "Empty";
		empty.Parent = workspace;
		sheet("Stray", workspace, 1.5);
	)",
		R"({
		const net = workspace.FindFirstChild("Net");
		const whole = net.GetPieces();
		const calm = workspace.FindFirstChild("Calm").GetPieces();
		const fresh = Instance.new("ClothGroup");
		fresh.Parent = workspace;
		const least = Math.min(...workspace.FindFirstChild("Held", true).GetStretch());
		const throws = (f) => { try { f(); return false; } catch (error) { return true; } };
		const raised = throws(() => workspace.GetPieces()) && throws(() => net.GetStretch());
		const stray = workspace.FindFirstChild("Stray");
		workspace.Name = `${whole.length} ${whole[0].Id} ${whole[0].Held} ${whole[0].Particles} ${whole[0].Stretch < 1}`
			+ ` | ${calm.length} ${calm[0].Id} ${calm[0].Held} ${calm[1].Id} ${calm[1].Held} ${least > 0.9}`
			+ ` | ${workspace.FindFirstChild("Empty").GetPieces().length} ${fresh.GetPieces().length}`
			+ ` ${stray.GetParticlePieces().length} ${stray.GetStretch().length} ${raised}`;
		const sheet = net.FindFirstChild("Sheet");
		sheet.PinParticle(2, 0);
		sheet.PlaceParticle(2, 0, Vector3.new(0, -10, 0));
	})",
		R"({
		const sheet = workspace.FindFirstChild("Sheet", true);
		const pieces = workspace.FindFirstChild("Net").GetPieces();
		const labels = sheet.GetParticlePieces();
		const stretch = sheet.GetStretch();
		let total = 0;
		let ok = labels.length == stretch.length && stretch.every((share) => share >= 0 && share <= 1);
		for (const piece of pieces) {
			total += piece.Particles;
			let count = 0, most = 0;
			labels.forEach((label, i) => {
				if (label == piece.Id) {
					count += 1;
					most = Math.max(most, stretch[i]);
				}
			});
			ok = ok && labels[piece.Id] == piece.Id && count == piece.Particles && most == piece.Stretch;
		}
		workspace.Name = `${pieces.map((piece) => piece.Id).join(",")} ${total} ${labels.length} ${labels[2] != labels[0]} ${ok}`;
	})"
	);
	// Before the drag: Net one held piece named 0, Calm two pieces, one a
	// lattice, the anchored one held; nothing yet or nothing to read is empty,
	// and a method on the wrong class raises as its neighbours do.
	CHECK(luau.Reads[0] == "1 0 true 36 true | 2 0 true 36 false true | 0 0 0 0 true");
	// After: more than one piece, each id a particle of its own piece, every
	// particle counted once, the dragged one apart from the anchored corner.
	const std::string engineIds = EngineCaseIds();
	CHECK(engineIds.find(',') != std::string::npos);
	CHECK(luau.Ids == engineIds);
	CHECK(luau.Reads[1] == engineIds + " 36 36 true true");
	// The dragged particle alone, held by its Pin, and the 35 the anchor holds.
	CHECK(luau.PieceList == "0h35 2h1 ");
	CHECK(luau.StretchAgrees);
	CHECK(javascript.Reads == luau.Reads);
	CHECK(javascript.Ids == luau.Ids);
	CHECK(javascript.PieceList == luau.PieceList);
	CHECK(javascript.StretchAgrees);
}

namespace {
	// What a script read in each phase of `RunDrop`, and what C++ saw.
	struct DropRun {
		std::array<std::string, 2> Reads;
		// The Loose lattice's particles stood still between the two reads.
		bool Frozen = false;
		size_t Pieces = 0;
	};

	// Two steps, the first read (which drops), two more steps, the second
	// read; C++ reads the Calm group's Loose lattice after each read.
	DropRun RunDrop(
		Language language, const std::string &build, const std::string &first, const std::string &second
	) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("drop");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		DropRun run;
		if (!runtime->Run(build.c_str())) FAIL(runtime->LastError());
		for (int i = 0; i < 2; ++i)
			engine::deform::StepCloth(store, 1.0f / 60.0f, true);
		if (!runtime->Run(first.c_str())) FAIL(runtime->LastError());
		run.Reads[0] = std::string(store.InstanceNameOf(workspace).Text());
		const auto calm = store.FindFirstChild(workspace, "Calm");
		const auto loose = store.FindFirstChild(calm, "Loose");
		auto positions = [&] {
			const auto particles = engine::deform::ParticlesOf(store, loose);
			REQUIRE(particles.has_value());
			return std::vector<engine::core::Vector3>(
				particles->Positions.begin(), particles->Positions.end()
			);
		};
		const std::vector<engine::core::Vector3> dropped = positions();
		for (int i = 0; i < 2; ++i)
			engine::deform::StepCloth(store, 1.0f / 60.0f, true);
		if (!runtime->Run(second.c_str())) FAIL(runtime->LastError());
		run.Reads[1] = std::string(store.InstanceNameOf(workspace).Text());
		run.Frozen = positions() == dropped;
		run.Pieces = engine::deform::PiecesOf(store, calm).size();
		return run;
	}
}

TEST_CASE("both languages drop a free piece of cloth and nothing else", "[scripting][cloth]") {
	// Calm holds two unsewn lattices: Held, anchored, is piece 0, and Loose,
	// falling free, is piece 36. Refused: the held piece, an id that names no
	// piece (37, -1, 1.5, 1e12) and a second drop; a method on the wrong class
	// raises. The dropped lattice's particles are in no piece (-1) and stand
	// still from then on.
	const DropRun luau = RunDrop(
		Language::Luau,
		R"(
		local calm = Instance.new("ClothGroup")
		calm.CollideWithParts = false
		calm.Name = "Calm"
		calm.Parent = workspace
		local held = Instance.new("ClothLattice")
		held.Columns = 6
		held.Rows = 6
		held.CFrame = CFrame.new(0, 10, 0)
		held.Name = "Held"
		held.Parent = calm
		Instance.new("ClothAnchor").Parent = held
		local loose = Instance.new("ClothLattice")
		loose.Columns = 4
		loose.Rows = 4
		loose.CFrame = CFrame.new(8, 10, 0)
		loose.Name = "Loose"
		loose.Parent = calm
	)",
		R"(
		local calm = workspace.Calm
		local before = #calm:GetPieces()
		local refused = not calm:DropPiece(0) and not calm:DropPiece(37) and not calm:DropPiece(-1)
			and not calm:DropPiece(1.5) and not calm:DropPiece(1e12)
		local dropped = calm:DropPiece(36)
		local again = calm:DropPiece(36)
		local raised = not pcall(function() return workspace:DropPiece(36) end)
			and not pcall(function() return calm.Loose:DropPiece(36) end)
		local labels = calm.Loose:GetParticlePieces()
		local gone = #labels == 16
		for _, label in labels do gone = gone and label == -1 end
		workspace.Name = `{before} {refused} {dropped} {again} {raised} {#calm:GetPieces()} {gone}`
	)",
		R"(
		local pieces = workspace.Calm:GetPieces()
		local gone = true
		for _, label in workspace.Calm.Loose:GetParticlePieces() do gone = gone and label == -1 end
		workspace.Name = `{#pieces} {pieces[1].Id} {pieces[1].Particles} {gone}`
	)"
	);
	const DropRun javascript = RunDrop(
		Language::JavaScript,
		R"(
		const calm = Instance.new("ClothGroup");
		calm.CollideWithParts = false;
		calm.Name = "Calm";
		calm.Parent = workspace;
		const held = Instance.new("ClothLattice");
		held.Columns = 6;
		held.Rows = 6;
		held.CFrame = CFrame.new(0, 10, 0);
		held.Name = "Held";
		held.Parent = calm;
		Instance.new("ClothAnchor").Parent = held;
		const loose = Instance.new("ClothLattice");
		loose.Columns = 4;
		loose.Rows = 4;
		loose.CFrame = CFrame.new(8, 10, 0);
		loose.Name = "Loose";
		loose.Parent = calm;
	)",
		R"({
		const calm = workspace.FindFirstChild("Calm");
		const loose = calm.FindFirstChild("Loose");
		const before = calm.GetPieces().length;
		const refused = !calm.DropPiece(0) && !calm.DropPiece(37) && !calm.DropPiece(-1)
			&& !calm.DropPiece(1.5) && !calm.DropPiece(1e12);
		const dropped = calm.DropPiece(36);
		const again = calm.DropPiece(36);
		const throws = (f) => { try { f(); return false; } catch (error) { return true; } };
		const raised = throws(() => workspace.DropPiece(36)) && throws(() => loose.DropPiece(36));
		const labels = loose.GetParticlePieces();
		const gone = labels.length == 16 && labels.every((label) => label == -1);
		workspace.Name = `${before} ${refused} ${dropped} ${again} ${raised} ${calm.GetPieces().length} ${gone}`;
	})",
		R"({
		const calm = workspace.FindFirstChild("Calm");
		const pieces = calm.GetPieces();
		const gone = calm.FindFirstChild("Loose").GetParticlePieces().every((label) => label == -1);
		workspace.Name = `${pieces.length} ${pieces[0].Id} ${pieces[0].Particles} ${gone}`;
	})"
	);
	CHECK(luau.Reads[0] == "2 true true false true 1 true");
	CHECK(luau.Reads[1] == "1 0 36 true");
	CHECK(luau.Frozen);
	CHECK(luau.Pieces == 1);
	CHECK(javascript.Reads == luau.Reads);
	CHECK(javascript.Frozen);
	CHECK(javascript.Pieces == 1);
}
