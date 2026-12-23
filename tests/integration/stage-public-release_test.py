"""Local publication boundary tests. No GitHub, original game or VR runtime."""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest


spec = importlib.util.spec_from_file_location("public_stage", Path(__file__).resolve().parents[2] / "scripts/stage-public-release.py")
public = importlib.util.module_from_spec(spec)
spec.loader.exec_module(public)


class PublicStageTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.payload = self.root / "payload"
        self.payload.mkdir()
        self.templates = self.root / "templates"
        self.templates.mkdir()
        for name in public.DOCUMENTS:
            path = self.templates / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("Public notice " + name + "\n", encoding="utf-8")
        (self.templates / "README.md").write_text(
            "# Hitman 2 VR Alpha 1\nDownload releases/tag/alpha-1: Hitman2VR-Alpha1-Setup.exe\n",
            encoding="utf-8")
        (self.templates / "RELEASE-NOTES.md").write_text("# Alpha 1 preview\n", encoding="utf-8")
        (self.templates / "private.ini").write_text(r"C:\Users\PRIVATE\profile", encoding="utf-8")
        (self.templates / ".git").mkdir()
        (self.templates / ".git/config").write_text("private repository marker", encoding="utf-8")
        for name in public.REQUIRED_RUNTIME_FILES:
            path = self.payload / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"MZ synthetic runtime " + name.encode("ascii"))
        self.manifest = {
            "schemaVersion": 1, "product": "Hitman 2 VR", "version": "0.1.0.1",
            "releaseLabel": "Alpha 1", "releaseSlug": "Alpha1", "sourceCommit": "a" * 40,
            "privateBuildPath": r"C:\Users\PRIVATE\builder",
            "files": [{"file": name, "sha256": public.digest((self.payload / name).read_bytes())}
                      for name in public.REQUIRED_RUNTIME_FILES],
        }
        installer_folder = self.root / "built"
        installer_folder.mkdir()
        self.installer = installer_folder / "Hitman2VR-Alpha1-Setup.exe"
        self.installer.write_bytes(b"MZ synthetic installer only")
        self.output = self.root / "public"
        self.report = installer_folder / "installer-build.json"
        self.write_metadata()

    def tearDown(self):
        self.temp.cleanup()

    def write_metadata(self):
        raw = json.dumps(self.manifest).encode("utf-8")
        (self.payload / "payload-manifest.json").write_bytes(raw)
        self.build = {
            "fixture": False, "version": self.manifest["version"],
            "releaseLabel": self.manifest["releaseLabel"], "releaseSlug": self.manifest["releaseSlug"],
            "sourceCommit": self.manifest["sourceCommit"], "installer": self.installer.name,
            "installerSha256": public.digest(self.installer.read_bytes()),
            "payloadManifestSha256": public.digest(raw),
            "privateBuildPath": r"C:\Users\PRIVATE\builder",
            "sourceSha256": {"src/private_module.cpp": "b" * 64},
        }
        self.write_report()

    def write_report(self):
        self.report.write_text(json.dumps(self.build), encoding="utf-8")

    def stage(self, **kwargs):
        return public.stage(self.installer, self.payload, self.output, self.templates, self.report, **kwargs)

    def assert_rejected(self):
        with self.assertRaises(ValueError):
            self.stage()
        self.assertFalse(self.output.exists())

    def test_explicit_public_boundary_no_private_history_paths_or_revision(self):
        record = self.stage()
        actual = {p.relative_to(self.output).as_posix() for p in self.output.rglob("*") if p.is_file()}
        expected = {"repository/" + name for name in public.DOCUMENTS} | {"repository/.gitignore"}
        expected |= {"assets/" + name for name in (
            self.installer.name, self.installer.name + ".sha256", "RELEASE-NOTES.md", "release.json")}
        self.assertEqual(actual, expected)
        text = (self.output / "assets/release.json").read_text(encoding="utf-8")
        for secret in ("PRIVATE", "sourceCommit", "sourceSha256", "privateBuildPath", "private_module"):
            self.assertNotIn(secret, text)
        self.assertEqual(record["edition"], "Alpha 1")
        self.assertEqual(record["releaseTag"], "alpha-1")
        self.assertTrue(record["prerelease"])
        self.assertEqual((self.output / "assets" / self.installer.name).read_bytes(), self.installer.read_bytes())
        checksum = (self.output / "assets" / (self.installer.name + ".sha256")).read_text()
        self.assertEqual(checksum, public.digest(self.installer.read_bytes()) + "  " + self.installer.name + "\n")

    def alpha2(self):
        for name in public.ON12_RUNTIME_FILES:
            p = self.payload / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b"MZ On12 fixture")
            self.manifest["files"].append({"file": name, "sha256": public.digest(p.read_bytes())})
        self.manifest.update(version="0.1.0.2", releaseLabel="Alpha 2 RC1", releaseSlug="Alpha2-RC1")
        new = self.installer.with_name("Hitman2VR-Alpha2-RC1-Setup.exe")
        self.installer.rename(new)
        self.installer = new
        for name in ("README.md", "RELEASE-NOTES.md"):
            p = self.templates / name
            p.write_text(p.read_text().replace("Alpha 1", "Alpha 2 RC1").replace("Alpha1", "Alpha2-RC1").replace("alpha-1", "alpha-2-rc1"))
        self.write_metadata()
        return dict(version="0.1.0.2", label="Alpha 2 RC1", slug="Alpha2-RC1", tag="alpha-2-rc1")

    def test_alpha2_complete_on12_stage(self):
        record = self.stage(**self.alpha2())
        self.assertEqual(record["releaseTag"], "alpha-2-rc1")
        self.assertTrue((self.output / "repository/licenses/d3d8to9-LICENSE.txt").is_file())

    def test_alpha3_requires_wgc_helper(self):
        self.alpha2()
        options = dict(version="0.1.0.3", label="Alpha 3", slug="Alpha3", tag="alpha-3")
        self.manifest.update(version=options["version"], releaseLabel=options["label"], releaseSlug=options["slug"])
        self.installer = self.installer.rename(self.installer.with_name("Hitman2VR-Alpha3-Setup.exe"))
        for name in ("README.md", "RELEASE-NOTES.md"):
            path = self.templates / name
            path.write_text(path.read_text().replace("Alpha 2 RC1", "Alpha 3")
                            .replace("Alpha2-RC1", "Alpha3").replace("alpha-2-rc1", "alpha-3"))
        self.write_metadata()
        with self.assertRaisesRegex(ValueError, "WGC"):
            self.stage(**options)
        helper = self.payload / "Play-Hitman2-Original-WGC-VR.cmd"
        helper.write_bytes(b"@echo off")
        self.manifest["files"].append({"file": helper.name, "sha256": public.digest(helper.read_bytes())})
        self.write_metadata()
        self.assertEqual(self.stage(**options)["releaseTag"], "alpha-3")

    def test_alpha2_missing_probe_is_rejected(self):
        options = self.alpha2()
        self.manifest["files"] = [x for x in self.manifest["files"] if x["file"] != "renderer-on12/CheckOn12.exe"]
        (self.payload / "renderer-on12/CheckOn12.exe").unlink()
        self.write_metadata()
        with self.assertRaises(ValueError):
            self.stage(**options)
        self.assertFalse(self.output.exists())

    def test_each_required_runtime_and_notice_is_mandatory(self):
        original = self.manifest["files"]
        for name in public.REQUIRED_RUNTIME_FILES:
            with self.subTest(name=name):
                self.manifest["files"] = [entry for entry in original if entry["file"] != name]
                self.write_metadata()
                self.assert_rejected()

    def test_each_license_is_mandatory(self):
        for name in public.LICENSES:
            with self.subTest(name=name):
                path = self.templates / "licenses" / name
                data = path.read_bytes()
                path.unlink()
                self.assert_rejected()
                path.write_bytes(data)

    def test_tampered_payload_is_rejected(self):
        (self.payload / "Hitman2VR.dll").write_bytes(b"tampered")
        self.assert_rejected()

    def test_tampered_installer_is_rejected(self):
        self.installer.write_bytes(b"MZ replaced installer")
        self.assert_rejected()

    def test_wrong_binary_magic_is_rejected_even_with_matching_report(self):
        self.installer.write_bytes(b"not a Windows installer")
        self.write_metadata()
        self.assert_rejected()

    def test_fixture_installer_cannot_be_published(self):
        self.build["fixture"] = True
        self.write_report()
        self.assert_rejected()

    def test_wrong_report_payload_revision_is_rejected(self):
        self.build["sourceCommit"] = "b" * 40
        self.write_report()
        self.assert_rejected()

    def test_wrong_report_digest_is_rejected(self):
        self.build["payloadManifestSha256"] = "b" * 64
        self.write_report()
        self.assert_rejected()

    def test_old_private_numeric_version_cannot_be_relabelled(self):
        self.manifest["version"] = "0.14.0"
        self.write_metadata()
        self.assert_rejected()

    def test_wrong_release_label_or_slug_is_rejected(self):
        for field in ("releaseLabel", "releaseSlug"):
            with self.subTest(field=field):
                self.manifest[field] = "0.14.0"
                self.write_metadata()
                self.assert_rejected()
                self.manifest[field] = "Alpha 1" if field == "releaseLabel" else "Alpha1"

    def test_alpha1_request_cannot_target_another_tag(self):
        with self.assertRaises(ValueError):
            self.stage(tag="v0.14.0")

    def test_stale_documentation_branding_is_rejected(self):
        (self.templates / "README.md").write_text("# Download 0.14.0\n", encoding="utf-8")
        self.assert_rejected()

    def test_public_readme_must_link_the_requested_artifact(self):
        (self.templates / "README.md").write_text("# Alpha1\nreleases/tag/alpha-1\n", encoding="utf-8")
        self.assert_rejected()

    def test_case_duplicate_manifest_entries_are_rejected(self):
        self.manifest["files"].append(dict(self.manifest["files"][0], file="HITMAN2VR.DLL"))
        self.write_metadata()
        self.assert_rejected()

    def test_parent_relative_manifest_entry_is_rejected(self):
        self.manifest["files"][0]["file"] = "../Hitman2VR.dll"
        self.write_metadata()
        self.assert_rejected()

    def test_original_game_executable_is_never_allowed(self):
        path = self.payload / "hitman2.exe"
        path.write_bytes(b"MZ game exe must not ship")
        self.manifest["files"].append({"file": path.name, "sha256": public.digest(path.read_bytes())})
        self.write_metadata()
        self.assert_rejected()

    def test_unlisted_payload_file_blocks_publication(self):
        (self.payload / "forgotten.log").write_text("private diagnostic", encoding="utf-8")
        self.assert_rejected()

    def test_personal_paths_in_ascii_and_utf16_payloads_are_rejected(self):
        path = self.payload / "Hitman2VR.dll"
        for codec in ("utf-8", "utf-16-le"):
            with self.subTest(codec=codec):
                path.write_bytes("C:\\Users\\PRIVATE\\source.cpp".encode(codec))
                self.manifest["files"][0]["sha256"] = public.digest(path.read_bytes())
                self.write_metadata()
                self.assert_rejected()

    def test_personal_paths_in_public_docs_are_rejected(self):
        (self.templates / "CONTROLS.md").write_text(r"C:\Users\PRIVATE\controller", encoding="utf-8")
        self.assert_rejected()

    def test_private_development_repo_link_is_rejected(self):
        (self.templates / "CONTROLS.md").write_text(
            "https://github.com/andreystashev/hitman-2-silent-assassin-vr-private/blob/main/private.cpp\n",
            encoding="utf-8")
        self.assert_rejected()

    def test_existing_output_is_never_replaced(self):
        self.output.mkdir()
        marker = self.output / "keep.txt"
        marker.write_text("keep", encoding="utf-8")
        with self.assertRaises(ValueError):
            self.stage()
        self.assertEqual(marker.read_text(), "keep")

    def test_output_must_not_be_nested_in_payload(self):
        self.output = self.payload / "public"
        self.assert_rejected()

    def test_linked_document_is_refused(self):
        path = self.templates / "CONTROLS.md"
        path.unlink()
        outside = self.root / "outside.md"
        outside.write_text("do not copy outside", encoding="utf-8")
        try:
            path.symlink_to(outside)
        except OSError as error:
            self.skipTest(str(error))
        self.assert_rejected()


if __name__ == "__main__":
    unittest.main()
