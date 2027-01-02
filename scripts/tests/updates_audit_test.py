#!/usr/bin/env python3
"""The updates audit against small trees made here: what it finds, what a guard takes off the list,
and what it says on the command line."""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "checks" / "updates-audit.py"

REGISTER = """
void Register(Scheduler &scheduler) {
	scheduler.Add("lamps.sync", ecs::Phase::PreRender, SyncLamps);
	scheduler.Add("lamps.fade", Phase::Simulation, [](Store &store) { %s });
}
"""


class Audit(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()

    def write(self, path, text):
        file = self.root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text, encoding="utf-8")

    def run_script(self, *arguments):
        return subprocess.run(
            [sys.executable, SCRIPT, "--root", self.root, *arguments], capture_output=True, text=True, cwd=self.root
        )

    def findings(self, *arguments):
        done = self.run_script("--json", *arguments)
        self.assertEqual(done.returncode, 0, done.stderr)
        return json.loads(done.stdout)

    def rules(self, *arguments):
        return [(finding["rule"], finding["line"]) for finding in self.findings(*arguments)]

    def system(self, body):
        """The findings of a system with this body, without the one for the file."""
        self.write(
            "mono.engine/lamps/src/Lamps.cpp",
            "void SyncLamps(Store &store) {\n" + body + "\n}\n" + REGISTER % "(void)store;",
        )
        return [found for found in self.rules() if found[0] != "unmarked-system"]

    def test_world_loop(self):
        loop = "for (const WorldId world : universe.Worlds()) {\n%s\n}"
        enter = "universe.Enter(world, [&](Store &store) { store.Each<const Light>([&](Entity, const Light &) {}); });"
        self.assertEqual(self.system(loop % enter), [("world-loop", 2)])
        # One that compares first asks each world for a number and goes on.
        self.assertEqual(self.system(loop % ("if (seen[world] == RevisionOf(world)) continue;\n" + enter)), [])
        self.assertEqual(self.system("for (const Lamp &lamp : lamps) {\nBuildLamp(lamp);\n}"), [])

    def test_rebuild(self):
        rows = "State.Rows.clear();\nstore.Each<const Light>([&](Entity entity, const Light &) { State.Rows.push_back(entity); });"
        loop = "State.Rows.clear();\nfor (const Lamp &lamp : lamps) State.Rows.push_back(lamp);"
        self.assertEqual(self.system(rows), [("rebuild", 2)])
        self.assertEqual(self.system(loop), [("rebuild", 2)])
        self.assertEqual(self.system("if (State.Revision == store.LayoutRevision()) return;\n" + rows), [])
        # The compare may use any name when it is the kept one beside the new one.
        self.assertEqual(self.system("const auto tree = TreeOf(store);\nif (State.Tree == tree) return;\n" + rows), [])
        self.assertEqual(self.system(rows.replace("Each<const Light>", "EachChanged<Light>")), [])
        # A list of this call is no kept list.
        self.assertEqual(self.system(loop.replace("State.Rows", "rows")), [])
        # Words in a comment or a literal guard nothing.
        self.assertEqual(self.system('// if (Revision == revision) return;\nLog("if (Revision != 1)");\n' + rows), [("rebuild", 4)])

    def test_mark_all(self):
        self.assertEqual(self.system("store.MarkAllChanged<Light>();"), [("mark-all", 2)])
        self.assertEqual(
            self.system("store.Each<const Lamp>([&](Entity entity, const Lamp &) {\nstore.GetMutable<Light>(entity)->On = true;\n});"),
            [("mark-all", 3), ("row-walk", 2)],
        )
        self.assertEqual(self.system("store.Query<Light, const Lamp>().Without<Held>().Each(Turn);"), [("mark-all", 2)])
        self.assertEqual(
            self.system("for (const Entity lamp : lamps) {\nif (store.Get<Light>(lamp)->On != on)\nstore.GetMutable<Light>(lamp)->On = on;\n}"),
            [],
        )

    def test_upload_all(self):
        send = "gpu::UploadBuffer(copy, &from, &into, false, \"lamps\");"
        self.assertEqual(self.system(send), [("upload-all", 2)])
        self.assertEqual(self.system("if (Sent == state.Revision) return;\n" + send), [])

    def test_only_what_runs_each_frame(self):
        walk = "store.Each<const Light>([&](Entity, const Light &) {});"
        self.write("mono.engine/lamps/src/Lone.cpp", f"void Asked(Store &store) {{\n{walk}\n}}\n")
        self.assertEqual(self.rules(), [])
        # Reached by a call from a system in another file, and no more once the call is guarded.
        self.assertEqual(self.system("Asked(store);"), [("row-walk", 2)])
        self.assertIn("SyncLamps > Asked", self.findings()[0]["runs"])
        self.assertEqual(self.system("if (Seen != revision) {\nAsked(store);\n}"), [])
        self.assertEqual(self.system("LoadLamps(store);"), [])
        # A query is a walk, also one that is kept for a later line. A count is none.
        self.assertEqual(self.system("auto lit = store.Query<const Light>().Without<Held>();\nlit.Each(Turn);"), [("row-walk", 2)])
        self.assertEqual(self.system("if (store.Query<const Light>().Count() == 0) return;"), [])
        # A system written in place.
        self.write("mono.engine/lamps/src/Lamps.cpp", REGISTER % walk)
        self.assertEqual(self.rules("--rule", "row-walk"), [("row-walk", 4)])

    def test_order_marks_and_unmarked_files(self):
        walk = "store.Each<const {0}>([&](Entity, const {0} &) {{}});"
        self.write("mono.engine/lamps/src/Rare.cpp", "void Rare(Store &store) { %s }\n" % walk.format("Beacon"))
        self.write("mono.engine/lamps/src/Many.cpp", "void Many(Store &store) { %s }\n" % walk.format("Transform"))
        self.system("Rare(store);\nMany(store);")
        found = self.findings()
        self.assertEqual([item["function"] for item in found], ["Many", "Rare", "the file"])
        self.assertEqual([item["score"] for item in found], sorted((item["score"] for item in found), reverse=True))
        self.assertEqual(found[-1]["rule"], "unmarked-system")
        # A mark takes the file off the list, and a marked function down in it.
        self.system('ENGINE_DELTA("lamps.sync");\nRare(store);\nMany(store);')
        self.write(
            "mono.engine/lamps/src/Many.cpp",
            'void Many(Store &store) { ENGINE_DELTA("lamps.many"); %s }\n' % walk.format("Transform"),
        )
        self.assertEqual([item["rule"] for item in self.findings()], ["row-walk", "row-walk"])
        self.assertLess(
            next(item["score"] for item in self.findings() if item["function"] == "Many"),
            next(item["score"] for item in found if item["function"] == "Many"),
        )

    def test_paths_tests_and_limits(self):
        walk = "store.Each<const Light>([&](Entity, const Light &) {});"
        self.system(walk)
        for path in ("mono.engine/lamps/tests/A.cpp", "mono.engine/lamps/benchmarks/A.cpp", "mono.vendor/a/src/A.cpp"):
            self.write(path, "void Tick(Store &store) { " + walk + " }\n")
        self.write("mono.client/src/Client.cpp", "void Client::Step() { " + walk + " }\n")
        self.assertEqual(len(self.rules("--rule", "row-walk")), 2)
        only = self.findings("mono.client")
        self.assertEqual([item["path"] for item in only], ["mono.client/src/Client.cpp"])
        self.assertEqual(len(self.findings("--top", "1")), 1)
        text = self.run_script("--top", "1")
        self.assertRegex(text.stdout, r"^mono\.\S+\.cpp:\d+: row-walk: ")
        self.assertIn("1 shown", text.stderr)
        self.assertNotEqual(self.run_script("mono.nothing").returncode, 0)

    def test_since(self):
        def git(*arguments):
            subprocess.run(
                ["git", "-c", "user.name=a", "-c", "user.email=a", "-c", "commit.gpgsign=false", *arguments],
                cwd=self.root, check=True, capture_output=True,
            )

        walk = "store.Each<const Light>([&](Entity, const Light &) {});"
        self.system(walk)
        git("init", "-q")
        git("add", ".")
        git("commit", "-q", "-m", "a")
        git("tag", "v1")
        # A branch of the same name that has moved on must not win.
        self.write("mono.client/src/Client.cpp", "void Client::Step() { " + walk + " }\n")
        git("add", ".")
        git("commit", "-q", "-m", "b")
        git("branch", "v1")
        self.write("mono.studio/src/New.cpp", "void Tick() { " + walk + " }\n")
        paths = {item["path"] for item in self.findings("--since", "v1")}
        self.assertEqual(paths, {"mono.client/src/Client.cpp", "mono.studio/src/New.cpp"})
        self.assertNotEqual(self.run_script("--since", "v9").returncode, 0)


if __name__ == "__main__":
    unittest.main()
