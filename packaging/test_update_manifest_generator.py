#!/usr/bin/env python3
"""Unit tests for the pure parts of packaging/generate-update-manifest.py.

Run with: python -I packaging/test_update_manifest_generator.py
dpkg-deb dependent tests are skipped when dpkg-deb is not installed (for
example on a Windows development host); they run in CI and in the local
Ubuntu 20.04 container verification.
"""

import datetime
import hashlib
import importlib.util
import json
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

# The generator file name contains hyphens, so it cannot be imported as a
# normal module; load it by explicit path (also fine under python -I).
_GENERATOR_PATH = Path(__file__).resolve().parent / "generate-update-manifest.py"
_SPEC = importlib.util.spec_from_file_location("generate_update_manifest", _GENERATOR_PATH)
generator = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(generator)


class StrictVersionTest(unittest.TestCase):
    def test_accepts_three_components(self):
        for value in ("1.2.0", "0.0.1", "10.20.30", "1.0.0", "0.1.2"):
            self.assertTrue(generator.is_strict_version(value), value)

    def test_rejects_leading_zeros(self):
        for value in ("1.02.0", "01.2.3", "1.2.03", "0.01.0", "00.1.2"):
            self.assertFalse(generator.is_strict_version(value), value)

    def test_rejects_wrong_shape_or_junk(self):
        for value in ("1.2", "1.2.3.4", "v1.2.0", "1.2.3-rc1", "1.2.3+build", "",
                      " 1.2.0", "1..2", "1.2.x", "1.2.0\n"):
            self.assertFalse(generator.is_strict_version(value), value)

    def test_rejects_non_strings(self):
        for value in (None, 120, 1.2, ("1", "2", "0")):
            self.assertFalse(generator.is_strict_version(value), value)


class ParseProjectVersionTest(unittest.TestCase):
    CMAKE_SAMPLE = (
        "cmake_minimum_required(VERSION 3.16)\n"
        "\n"
        "project(kylinmemo\n"
        "        VERSION 1.2.0\n"
        '        DESCRIPTION "KylinMemo local tasks"\n'
        "        LANGUAGES C CXX)\n"
        "\n"
        "if(WIN32)\n"
        "  set(KYLINMEMO_TEST_ENV \"QT_QPA_PLATFORM=offscreen\")\n"
        "endif()\n"
    )

    def test_reads_project_version(self):
        self.assertEqual(
            generator.parse_project_version(self.CMAKE_SAMPLE), "1.2.0")

    def test_ignores_other_version_occurrences(self):
        text = "cmake_minimum_required(VERSION 3.16)\n" + self.CMAKE_SAMPLE
        self.assertEqual(generator.parse_project_version(text), "1.2.0")

    def test_rejects_non_strict_project_version(self):
        for version in ("1.02.0", "1.2", "1.2.3-rc1"):
            text = "project(kylinmemo\n        VERSION {0}\n)\n".format(version)
            self.assertIsNone(generator.parse_project_version(text), version)

    def test_missing_version(self):
        self.assertIsNone(generator.parse_project_version("project(kylinmemo)\n"))


class NamingTest(unittest.TestCase):
    def test_linux_deb_filenames(self):
        self.assertEqual(
            generator.linux_deb_filename("1.2.0", "arm64", ""),
            "kylinmemo_1.2.0_arm64.deb")
        self.assertEqual(
            generator.linux_deb_filename("1.2.0", "amd64", ""),
            "kylinmemo_1.2.0_amd64.deb")

    def test_linux_layout_has_only_system_qt_arches(self):
        self.assertEqual(generator.LINUX_LAYOUT, (
            ("arm64", "system-qt", ""),
            ("amd64", "system-qt", ""),
        ))

    def test_user_bundle_filenames(self):
        self.assertEqual(
            generator.user_bundle_filename("1.2.0", "arm64"),
            "kylinmemo_1.2.0_arm64_user-bundle.tar.gz")
        self.assertEqual(
            generator.user_bundle_filename("1.2.0", "amd64"),
            "kylinmemo_1.2.0_amd64_user-bundle.tar.gz")

    def test_windows_expected_files(self):
        self.assertEqual(
            generator.windows_expected_files("1.2.0"),
            {"setup": "KylinMemo-1.2.0-Windows-x64-Setup.exe",
             "portable": "KylinMemo-1.2.0-Windows-x64.zip"})

    def test_target_directory(self):
        self.assertEqual(
            generator.target_directory("linux", "arm64", "system-qt"),
            "linux-arm64-system-qt")
        self.assertEqual(
            generator.target_directory("windows", "amd64", "setup"),
            "windows-amd64-setup")

    def test_artifact_relative_path(self):
        self.assertEqual(
            generator.artifact_relative_path(
                "1.2.0", "linux", "arm64", "system-qt", "kylinmemo_1.2.0_arm64.deb"),
            "files/1.2.0/linux-arm64-system-qt/kylinmemo_1.2.0_arm64.deb")

    def test_expected_dist_names_full_and_partial(self):
        full = generator.expected_dist_names("1.2.0", True)
        self.assertEqual(len(full), 7)
        self.assertIn(generator.WINDOWS_SIDECAR_NAME, full)
        self.assertIn("KylinMemo-1.2.0-Windows-x64-Setup.exe", full)
        self.assertIn("KylinMemo-1.2.0-Windows-x64.zip", full)
        self.assertIn("kylinmemo_1.2.0_arm64.deb", full)
        self.assertIn("kylinmemo_1.2.0_amd64.deb", full)
        self.assertFalse(any("_bundle.deb" in name for name in full))
        for arch in ("arm64", "amd64"):
            name = generator.user_bundle_filename("1.2.0", arch)
            self.assertIn(name, full)
        partial = generator.expected_dist_names("1.2.0", False)
        self.assertEqual(partial, [
            "kylinmemo_1.2.0_arm64.deb",
            "kylinmemo_1.2.0_amd64.deb",
        ])
        self.assertTrue(all(name.endswith(".deb") for name in partial))


class HashAndSizeTest(unittest.TestCase):
    def test_known_content(self):
        with tempfile.TemporaryDirectory() as raw:
            path = Path(raw) / "artifact.bin"
            payload = b"KylinMemo update artifact bytes"
            path.write_bytes(payload)
            sha256, size = generator.file_sha256_and_size(path)
            self.assertEqual(sha256, hashlib.sha256(payload).hexdigest())
            self.assertEqual(size, len(payload))
            self.assertEqual(sha256, sha256.lower())
            self.assertEqual(len(sha256), 64)

    def test_empty_file(self):
        with tempfile.TemporaryDirectory() as raw:
            path = Path(raw) / "empty.bin"
            path.write_bytes(b"")
            sha256, size = generator.file_sha256_and_size(path)
            self.assertEqual(sha256, hashlib.sha256(b"").hexdigest())
            self.assertEqual(size, 0)

    def test_large_content_streaming(self):
        with tempfile.TemporaryDirectory() as raw:
            path = Path(raw) / "large.bin"
            payload = bytes(range(256)) * (1024 * 1024 // 256)  # 1 MiB
            path.write_bytes(payload)
            sha256, size = generator.file_sha256_and_size(path)
            self.assertEqual(sha256, hashlib.sha256(payload).hexdigest())
            self.assertEqual(size, len(payload))


class TimestampAndManifestTest(unittest.TestCase):
    def test_utc_timestamp_format(self):
        moment = datetime.datetime(
            2026, 11, 13, 8, 5, 2, tzinfo=datetime.timezone.utc)
        self.assertEqual(generator.utc_timestamp(moment), "2026-11-13T08:05:02Z")

    def test_build_manifest_structure(self):
        entry = {
            "platform": "linux", "arch": "arm64", "variant": "system-qt",
            "packageVersion": "1.2.0",
            "path": "files/1.2.0/linux-arm64-system-qt/kylinmemo_1.2.0_arm64.deb",
            "size": 591548, "sha256": "a" * 64,
        }
        manifest = generator.build_manifest(
            "1.2.0", "更新说明", "2026-11-13T08:05:02Z", [entry])
        self.assertEqual(list(manifest), [
            "schemaVersion", "channel", "version", "publishedAt", "notes", "artifacts"])
        self.assertEqual(manifest["schemaVersion"], 1)
        self.assertEqual(manifest["channel"], "stable")
        self.assertEqual(manifest["version"], "1.2.0")
        self.assertEqual(manifest["publishedAt"], "2026-11-13T08:05:02Z")
        self.assertEqual(manifest["notes"], "更新说明")
        artifact = manifest["artifacts"][0]
        self.assertEqual(list(artifact), [
            "platform", "arch", "variant", "packageVersion", "path", "size", "sha256"])
        self.assertEqual(artifact, entry)
        # The exact example from the manifest protocol must round-trip.
        expected = {
            "schemaVersion": 1, "channel": "stable", "version": "1.2.0",
            "publishedAt": "2026-11-13T08:05:02Z", "notes": "更新说明",
            "artifacts": [dict(entry)],
        }
        self.assertEqual(manifest, expected)

    def test_build_manifest_with_optional_user_bundles(self):
        entry = {
            "platform": "linux", "arch": "arm64", "variant": "system-qt",
            "packageVersion": "1.2.0",
            "path": "files/1.2.0/linux-arm64-system-qt/kylinmemo_1.2.0_arm64.deb",
            "size": 591548, "sha256": "a" * 64,
        }
        bundle = {
            "platform": "linux", "arch": "arm64", "variant": "user-bundle",
            "packageVersion": "1.2.0",
            "path": "files/1.2.0/linux-arm64-user-bundle/"
                    "kylinmemo_1.2.0_arm64_user-bundle.tar.gz",
            "size": 4096, "sha256": "b" * 64,
        }
        manifest = generator.build_manifest(
            "1.2.0", "n", "2026-11-13T08:05:02Z", [entry], [bundle])
        self.assertEqual(list(manifest), [
            "schemaVersion", "channel", "version", "publishedAt", "notes",
            "artifacts", "userBundles"])
        self.assertEqual(manifest["artifacts"], [entry])
        self.assertEqual(manifest["userBundles"], [bundle])
        self.assertEqual(list(manifest["userBundles"][0]), [
            "platform", "arch", "variant", "packageVersion", "path", "size", "sha256"])
        # Empty user bundle list is equivalent to omitting the optional field.
        no_bundles = generator.build_manifest(
            "1.2.0", "n", "2026-11-13T08:05:02Z", [entry], [])
        self.assertNotIn("userBundles", no_bundles)

    def test_default_notes(self):
        self.assertEqual(generator.load_notes(None, "1.2.0"), "KylinMemo 1.2.0。")

    def test_notes_file_overrides(self):
        with tempfile.TemporaryDirectory() as raw:
            notes = Path(raw) / "notes.txt"
            notes.write_text("修复若干问题。\n", encoding="utf-8")
            self.assertEqual(generator.load_notes(str(notes), "1.2.0"), "修复若干问题。")

    def test_empty_notes_file_rejected(self):
        with tempfile.TemporaryDirectory() as raw:
            notes = Path(raw) / "notes.txt"
            notes.write_text("\n", encoding="utf-8")
            with self.assertRaises(generator.UpdateError):
                generator.load_notes(str(notes), "1.2.0")


class CiEnvironmentTest(unittest.TestCase):
    @staticmethod
    def ci_env(**overrides):
        env = {
            "GITHUB_ACTIONS": "true",
            "GITHUB_REPOSITORY": "example/kylinmemo",
            "GITHUB_WORKFLOW": "Build and package",
            "GITHUB_WORKFLOW_REF":
                "example/kylinmemo/.github/workflows/build.yml@refs/tags/v1.2.0",
            "GITHUB_RUN_ID": "43470023611",
            "GITHUB_REF": "refs/tags/v1.2.0",
            "GITHUB_EVENT_NAME": "push",
            "GITHUB_SHA": "0123456789abcdef0123456789abcdef01234567",
        }
        env.update(overrides)
        return env

    def test_is_ci_environment_requires_exact_true(self):
        self.assertTrue(generator.is_ci_environment({"GITHUB_ACTIONS": "true"}))
        for value in ("True", "false", "1", "", None):
            env = {} if value is None else {"GITHUB_ACTIONS": value}
            self.assertFalse(generator.is_ci_environment(env), repr(value))
        self.assertFalse(generator.is_ci_environment({}))

    def test_build_ci_info_from_default_environment(self):
        info = generator.build_ci_info(self.ci_env())
        self.assertEqual(list(info), list(generator.CI_INFO_FIELDS))
        self.assertEqual(info, {
            "repository": "example/kylinmemo",
            "workflow": "Build and package",
            "workflowPath": ".github/workflows/build.yml",
            "runId": "43470023611",
            "runUrl": "https://github.com/example/kylinmemo/actions/runs/43470023611",
            "ref": "refs/tags/v1.2.0",
            "eventName": "push",
            "headSha": "0123456789abcdef0123456789abcdef01234567",
        })
        # runId must stay a string, not a number.
        self.assertIsInstance(info["runId"], str)

    def test_build_ci_info_decodes_percent_encoded_workflow_path(self):
        env = self.ci_env(
            GITHUB_WORKFLOW_REF="example/kylinmemo/.github/workflows/"
                                "build%20and%20package.yml@refs/heads/main",
            GITHUB_WORKFLOW="build and package")
        self.assertEqual(
            generator.build_ci_info(env)["workflowPath"],
            ".github/workflows/build and package.yml")

    def test_build_ci_info_rejects_each_missing_variable(self):
        for name in generator.CI_ENV_REQUIRED:
            env = self.ci_env()
            del env[name]
            with self.assertRaises(generator.UpdateError) as caught:
                generator.build_ci_info(env)
            self.assertIn(name, str(caught.exception))

    def test_build_ci_info_rejects_blank_variable(self):
        env = self.ci_env(GITHUB_REPOSITORY="   ")
        with self.assertRaises(generator.UpdateError):
            generator.build_ci_info(env)

    def test_build_ci_info_rejects_bad_repository_shape(self):
        for value in ("example", "example/kylinmemo/fork", "example /kylinmemo"):
            with self.assertRaises(generator.UpdateError):
                generator.build_ci_info(self.ci_env(GITHUB_REPOSITORY=value))

    def test_build_ci_info_rejects_non_numeric_run_id(self):
        for value in ("run-42", "43 470", "٤٣٤", "0x10", ""):
            with self.assertRaises(generator.UpdateError):
                generator.build_ci_info(self.ci_env(GITHUB_RUN_ID=value))

    def test_build_ci_info_rejects_invalid_head_sha(self):
        for value in ("0123456789abcdef", "HEAD", "0123456789ABCDEF0123456789ABCDEF01234567"):
            with self.assertRaises(generator.UpdateError):
                generator.build_ci_info(self.ci_env(GITHUB_SHA=value))

    def test_build_ci_info_accepts_sha256_head_sha(self):
        sha = "0123456789abcdef" * 4
        info = generator.build_ci_info(self.ci_env(GITHUB_SHA=sha))
        self.assertEqual(info["headSha"], sha)

    def test_parse_workflow_path_rejects_foreign_repo(self):
        with self.assertRaises(generator.UpdateError):
            generator.parse_workflow_path(
                "someone/else/.github/workflows/build.yml@refs/heads/main",
                "example/kylinmemo")

    def test_parse_workflow_path_rejects_unsafe_paths(self):
        bad_refs = (
            "example/kylinmemo/evil.yml@refs/heads/main",
            "example/kylinmemo/.github/workflows/../../evil.yml@refs/heads/main",
            "example/kylinmemo/.github/workflows/build.json@refs/heads/main",
            "example/kylinmemo/.github/workflows/build.yml",
        )
        for workflow_ref in bad_refs:
            with self.assertRaises(generator.UpdateError, msg=workflow_ref):
                generator.parse_workflow_path(workflow_ref, "example/kylinmemo")

    def test_ci_run_url_format(self):
        self.assertEqual(
            generator.ci_run_url("example/kylinmemo", "43470023611"),
            "https://github.com/example/kylinmemo/actions/runs/43470023611")

    def test_ensure_git_sha_matches_ci_rules(self):
        ci_info = generator.build_ci_info(self.ci_env())
        head = ci_info["headSha"]
        # Non-CI runs are unaffected, with or without --git-sha.
        generator.ensure_git_sha_matches_ci("", None)
        generator.ensure_git_sha_matches_ci("f" * 40, None)
        # CI runs must pass a --git-sha equal to GITHUB_SHA.
        generator.ensure_git_sha_matches_ci(head, ci_info)
        with self.assertRaises(generator.UpdateError):
            generator.ensure_git_sha_matches_ci("", ci_info)
        with self.assertRaises(generator.UpdateError):
            generator.ensure_git_sha_matches_ci("f" * 40, ci_info)


class DistFileCheckTest(unittest.TestCase):
    def test_require_dist_files_reports_all_missing(self):
        with tempfile.TemporaryDirectory() as raw:
            dist = Path(raw)
            (dist / "kylinmemo_1.2.0_arm64.deb").write_bytes(b"deb")
            with self.assertRaises(generator.UpdateError) as caught:
                generator.require_dist_files(dist, [
                    "kylinmemo_1.2.0_arm64.deb", "kylinmemo_1.2.0_amd64.deb",
                    "windows-update-artifacts.json"])
            message = str(caught.exception)
            self.assertIn("kylinmemo_1.2.0_amd64.deb", message)
            self.assertIn("windows-update-artifacts.json", message)

    def test_passes_when_present(self):
        with tempfile.TemporaryDirectory() as raw:
            dist = Path(raw)
            for name in ("a.deb", "b.deb"):
                (dist / name).write_bytes(b"deb")
            generator.require_dist_files(dist, ["a.deb", "b.deb"])

    def test_prepare_output_rejects_nonempty(self):
        with tempfile.TemporaryDirectory() as raw:
            output = Path(raw) / "release"
            output.mkdir()
            (output / "stale.txt").write_text("x")
            with self.assertRaises(generator.UpdateError):
                generator.prepare_output(output)

    def test_prepare_output_creates_missing(self):
        with tempfile.TemporaryDirectory() as raw:
            output = generator.prepare_output(Path(raw) / "nested" / "release")
            self.assertTrue(output.is_dir())


class WriteReleaseTest(unittest.TestCase):
    def test_layout_manifest_and_release_info(self):
        with tempfile.TemporaryDirectory() as raw:
            base = Path(raw)
            dist = base / "dist"
            dist.mkdir()
            payload = b"artifact-bytes"
            sha256 = hashlib.sha256(payload).hexdigest()
            entry = {
                "platform": "linux", "arch": "arm64", "variant": "system-qt",
                "packageVersion": "1.2.0", "filename": "kylinmemo_1.2.0_arm64.deb",
                "sha256": sha256, "size": len(payload),
            }
            (dist / entry["filename"]).write_bytes(payload)
            output = base / "release"
            manifest, manifest_path = generator.write_release(
                dist, output, "1.2.0", "b" * 40, "KylinMemo 1.2.0。", [entry], False)
            self.assertEqual(
                manifest_path, output / "updates" / "v2" / "stable" / "manifest.json")
            copied = (output / "updates" / "files" / "1.2.0" /
                      "linux-arm64-system-qt" / "kylinmemo_1.2.0_arm64.deb")
            self.assertTrue(copied.is_file())
            self.assertEqual(copied.read_bytes(), payload)
            self.assertEqual(manifest["artifacts"][0]["path"], "files/1.2.0/linux-arm64-system-qt/kylinmemo_1.2.0_arm64.deb")
            self.assertEqual(manifest["artifacts"][0]["sha256"], sha256)
            data = json.loads(manifest_path.read_text(encoding="utf-8"))
            self.assertEqual(data["schemaVersion"], 1)
            self.assertEqual(data["channel"], "stable")
            self.assertEqual(data["version"], "1.2.0")
            self.assertEqual(data["artifacts"][0]["size"], len(payload))
            info = json.loads((output / "RELEASE-INFO.json").read_text(encoding="utf-8"))
            self.assertEqual(info["version"], "1.2.0")
            self.assertEqual(info["gitSha"], "b" * 40)
            self.assertFalse(info["partial"])
            self.assertIn("generatedAt", info)
            self.assertEqual(info["artifacts"], [{
                "target": "linux-arm64-system-qt",
                "file": "kylinmemo_1.2.0_arm64.deb",
                "sha256": sha256,
                "size": len(payload),
            }])

    def test_release_info_includes_ci_object_only_when_given(self):
        with tempfile.TemporaryDirectory() as raw:
            base = Path(raw)
            dist = base / "dist"
            dist.mkdir()
            (dist / "a.deb").write_bytes(b"deb")
            entry = {
                "platform": "linux", "arch": "arm64", "variant": "system-qt",
                "packageVersion": "1.2.0", "filename": "a.deb",
                "sha256": "0" * 64, "size": 3,
            }
            head = "0123456789abcdef0123456789abcdef01234567"
            ci_info = {
                "repository": "example/kylinmemo",
                "workflow": "Build and package",
                "workflowPath": ".github/workflows/build.yml",
                "runId": "43470023611",
                "runUrl": "https://github.com/example/kylinmemo/actions/runs/43470023611",
                "ref": "refs/tags/v1.2.0",
                "eventName": "push",
                "headSha": head,
            }
            with_ci = base / "with-ci"
            generator.write_release(dist, with_ci, "1.2.0", head, "n", [entry],
                                    False, ci_info)
            info = json.loads((with_ci / "RELEASE-INFO.json").read_text(encoding="utf-8"))
            self.assertEqual(info["ci"], ci_info)
            self.assertEqual(
                list(info),
                ["version", "gitSha", "generatedAt", "partial", "ci", "artifacts"])
            # Local non-CI runs keep the previous shape: no "ci" key at all.
            without_ci = base / "without-ci"
            generator.write_release(dist, without_ci, "1.2.0", head, "n", [entry],
                                    False, None)
            info = json.loads((without_ci / "RELEASE-INFO.json").read_text(encoding="utf-8"))
            self.assertNotIn("ci", info)
            self.assertEqual(
                list(info), ["version", "gitSha", "generatedAt", "partial", "artifacts"])

    def test_layout_includes_optional_user_bundles(self):
        with tempfile.TemporaryDirectory() as raw:
            base = Path(raw)
            dist = base / "dist"
            dist.mkdir()
            payload = b"deb-bytes"
            bundle_payload = b"tar-gz-bytes"
            artifact = {
                "platform": "linux", "arch": "arm64", "variant": "system-qt",
                "packageVersion": "1.2.0", "filename": "kylinmemo_1.2.0_arm64.deb",
                "sha256": hashlib.sha256(payload).hexdigest(), "size": len(payload),
            }
            bundle = {
                "platform": "linux", "arch": "arm64", "variant": "user-bundle",
                "packageVersion": "1.2.0",
                "filename": "kylinmemo_1.2.0_arm64_user-bundle.tar.gz",
                "sha256": hashlib.sha256(bundle_payload).hexdigest(),
                "size": len(bundle_payload),
            }
            (dist / artifact["filename"]).write_bytes(payload)
            (dist / bundle["filename"]).write_bytes(bundle_payload)
            output = base / "release"
            manifest, _ = generator.write_release(
                dist, output, "1.2.0", "b" * 40, "n", [artifact], False, None, [bundle])
            self.assertEqual(list(manifest["artifacts"][0]), [
                "platform", "arch", "variant", "packageVersion", "path", "size", "sha256"])
            self.assertEqual(manifest["artifacts"][0]["path"],
                             "files/1.2.0/linux-arm64-system-qt/kylinmemo_1.2.0_arm64.deb")
            self.assertEqual(manifest["userBundles"], [{
                "platform": "linux", "arch": "arm64", "variant": "user-bundle",
                "packageVersion": "1.2.0",
                "path": "files/1.2.0/linux-arm64-user-bundle/"
                        "kylinmemo_1.2.0_arm64_user-bundle.tar.gz",
                "size": len(bundle_payload),
                "sha256": hashlib.sha256(bundle_payload).hexdigest(),
            }])
            copied = (output / "updates" / manifest["userBundles"][0]["path"])
            self.assertEqual(copied.read_bytes(), bundle_payload)
            info = json.loads((output / "RELEASE-INFO.json").read_text(encoding="utf-8"))
            self.assertEqual(
                [entry["target"] for entry in info["artifacts"]],
                ["linux-arm64-system-qt", "linux-arm64-user-bundle"])
            self.assertEqual(info["artifacts"][1], {
                "target": "linux-arm64-user-bundle",
                "file": bundle["filename"],
                "sha256": bundle["sha256"],
                "size": len(bundle_payload),
            })


class InstallInfoValidationTest(unittest.TestCase):
    def test_valid_info_passes(self):
        info = {"product": "kylinmemo", "platform": "linux", "version": "1.2.0",
                "arch": "arm64", "variant": "system-qt"}
        generator.validate_install_info(info, "x.deb", "linux", "arm64", "system-qt", "1.2.0")

    def test_mismatched_field_rejected(self):
        info = {"product": "kylinmemo", "platform": "linux", "version": "1.1.0",
                "arch": "arm64", "variant": "system-qt"}
        with self.assertRaises(generator.UpdateError):
            generator.validate_install_info(info, "x.deb", "linux", "arm64", "system-qt", "1.2.0")

    def test_missing_field_rejected(self):
        info = {"product": "kylinmemo", "platform": "linux", "version": "1.2.0",
                "arch": "arm64"}
        with self.assertRaises(generator.UpdateError):
            generator.validate_install_info(info, "x.deb", "linux", "arm64", "system-qt", "1.2.0")

    def test_non_object_rejected(self):
        with self.assertRaises(generator.UpdateError):
            generator.validate_install_info([1, 2], "x.deb", "linux", "arm64", "system-qt", "1.2.0")


@unittest.skipUnless(shutil.which("dpkg-deb"), "dpkg-deb is not installed on this host")
class DebInspectionTest(unittest.TestCase):
    def setUp(self):
        self._raw = tempfile.mkdtemp(prefix="kylinmemo-debtest-")
        self.base = Path(self._raw)
        self.work = self.base / "work"
        self.work.mkdir()

    def tearDown(self):
        shutil.rmtree(self._raw, ignore_errors=True)

    def build_deb(self, filename, *, version="1.2.0", arch="arm64",
                  info_variant="system-qt", package="kylinmemo"):
        pkg = self.base / (filename + ".pkg")
        debian = pkg / "DEBIAN"
        debian.mkdir(parents=True)
        (debian / "control").write_text(
            "Package: {0}\nVersion: {1}\nArchitecture: {2}\n"
            "Maintainer: KylinMemo <kylinmemo@localhost>\nDescription: test\n".format(
                package, version, arch))
        info_dir = pkg / "usr" / "share" / "kylinmemo"
        info_dir.mkdir(parents=True)
        (info_dir / "install-info.json").write_text(
            '{{"product": "kylinmemo", "platform": "linux", "version": "{0}", '
            '"arch": "{1}", "variant": "{2}"}}\n'.format(version, arch, info_variant))
        deb = self.base / filename
        subprocess.run(
            ["dpkg-deb", "--build", "--root-owner-group", str(pkg), str(deb)],
            check=True, capture_output=True, text=True)
        return deb

    def test_inspect_deb_accepts_consistent_package(self):
        filename = "kylinmemo_1.2.0_arm64.deb"
        deb = self.build_deb(filename)
        entry = generator.inspect_deb(
            self.base, filename, "1.2.0", "arm64", "system-qt", self.work)
        self.assertEqual(entry["platform"], "linux")
        self.assertEqual(entry["arch"], "arm64")
        self.assertEqual(entry["variant"], "system-qt")
        self.assertEqual(entry["packageVersion"], "1.2.0")
        self.assertEqual(entry["filename"], filename)
        self.assertEqual(entry["sha256"], hashlib.sha256(deb.read_bytes()).hexdigest())
        self.assertEqual(entry["size"], deb.stat().st_size)

    def test_inspect_deb_rejects_variant_mismatch(self):
        filename = "kylinmemo_1.2.0_arm64.deb"
        self.build_deb(filename, info_variant="bundled-qt")
        with self.assertRaises(generator.UpdateError):
            generator.inspect_deb(
                self.base, filename, "1.2.0", "arm64", "system-qt", self.work)

    def test_inspect_deb_rejects_wrong_architecture(self):
        filename = "kylinmemo_1.2.0_arm64.deb"
        self.build_deb(filename, arch="amd64", info_variant="system-qt")
        with self.assertRaises(generator.UpdateError):
            generator.inspect_deb(
                self.base, filename, "1.2.0", "arm64", "system-qt", self.work)

    def test_inspect_deb_rejects_wrong_version(self):
        filename = "kylinmemo_1.2.0_arm64.deb"
        self.build_deb(filename, version="1.1.0")
        with self.assertRaises(generator.UpdateError):
            generator.inspect_deb(
                self.base, filename, "1.2.0", "arm64", "system-qt", self.work)

    def test_inspect_deb_rejects_foreign_package_name(self):
        filename = "kylinmemo_1.2.0_arm64.deb"
        self.build_deb(filename, package="other-package")
        with self.assertRaises(generator.UpdateError):
            generator.inspect_deb(
                self.base, filename, "1.2.0", "arm64", "system-qt", self.work)

    def test_inspect_deb_rejects_missing_install_info(self):
        filename = "kylinmemo_1.2.0_arm64.deb"
        pkg = self.base / "no-info.pkg" / "DEBIAN"
        pkg.mkdir(parents=True)
        (pkg / "control").write_text(
            "Package: kylinmemo\nVersion: 1.2.0\nArchitecture: arm64\n"
            "Maintainer: KylinMemo <kylinmemo@localhost>\nDescription: test\n")
        deb = self.base / filename
        subprocess.run(
            ["dpkg-deb", "--build", "--root-owner-group", str(self.base / "no-info.pkg"),
             str(deb)], check=True, capture_output=True, text=True)
        with self.assertRaises(generator.UpdateError):
            generator.inspect_deb(
                self.base, filename, "1.2.0", "arm64", "system-qt", self.work)


class WindowsSidecarTest(unittest.TestCase):
    def make_dist(self, raw):
        dist = Path(raw) / "dist"
        dist.mkdir()
        (dist / "KylinMemo-1.2.0-Windows-x64-Setup.exe").write_bytes(b"setup")
        (dist / "KylinMemo-1.2.0-Windows-x64.zip").write_bytes(b"portable")
        return dist

    def test_accepts_matching_sidecar(self):
        with tempfile.TemporaryDirectory() as raw:
            dist = self.make_dist(raw)
            (dist / generator.WINDOWS_SIDECAR_NAME).write_text(
                '{"version": "1.2.0", "artifacts": ['
                '{"kind": "setup", "file": "KylinMemo-1.2.0-Windows-x64-Setup.exe"}, '
                '{"kind": "portable", "file": "KylinMemo-1.2.0-Windows-x64.zip"}]}',
                encoding="utf-8")
            entries = generator.inspect_windows(dist, "1.2.0")
            self.assertEqual([entry["variant"] for entry in entries], ["setup", "portable"])
            self.assertTrue(all(entry["platform"] == "windows" for entry in entries))
            self.assertTrue(all(entry["arch"] == "amd64" for entry in entries))
            self.assertEqual(entries[0]["size"], len(b"setup"))
            self.assertEqual(entries[1]["sha256"],
                             hashlib.sha256(b"portable").hexdigest())

    def test_rejects_version_mismatch(self):
        with tempfile.TemporaryDirectory() as raw:
            dist = self.make_dist(raw)
            (dist / generator.WINDOWS_SIDECAR_NAME).write_text(
                '{"version": "1.1.0", "artifacts": []}', encoding="utf-8")
            with self.assertRaises(generator.UpdateError):
                generator.inspect_windows(dist, "1.2.0")

    def test_rejects_unexpected_filename(self):
        with tempfile.TemporaryDirectory() as raw:
            dist = self.make_dist(raw)
            (dist / generator.WINDOWS_SIDECAR_NAME).write_text(
                '{"version": "1.2.0", "artifacts": ['
                '{"kind": "setup", "file": "Other-Name.exe"}, '
                '{"kind": "portable", "file": "KylinMemo-1.2.0-Windows-x64.zip"}]}',
                encoding="utf-8")
            with self.assertRaises(generator.UpdateError):
                generator.inspect_windows(dist, "1.2.0")

    def test_rejects_missing_kind(self):
        with tempfile.TemporaryDirectory() as raw:
            dist = self.make_dist(raw)
            (dist / generator.WINDOWS_SIDECAR_NAME).write_text(
                '{"version": "1.2.0", "artifacts": ['
                '{"kind": "setup", "file": "KylinMemo-1.2.0-Windows-x64-Setup.exe"}]}',
                encoding="utf-8")
            with self.assertRaises(generator.UpdateError):
                generator.inspect_windows(dist, "1.2.0")

    def test_missing_artifact_file_rejected(self):
        with tempfile.TemporaryDirectory() as raw:
            dist = self.make_dist(raw)
            (dist / "KylinMemo-1.2.0-Windows-x64.zip").unlink()
            (dist / generator.WINDOWS_SIDECAR_NAME).write_text(
                '{"version": "1.2.0", "artifacts": ['
                '{"kind": "setup", "file": "KylinMemo-1.2.0-Windows-x64-Setup.exe"}, '
                '{"kind": "portable", "file": "KylinMemo-1.2.0-Windows-x64.zip"}]}',
                encoding="utf-8")
            with self.assertRaises(generator.UpdateError):
                generator.inspect_windows(dist, "1.2.0")


class UserBundleInspectionTest(unittest.TestCase):
    def make_dist(self, raw, *, arm64=b"user-arm64", amd64=b"user-amd64"):
        dist = Path(raw) / "dist"
        dist.mkdir()
        payloads = {"arm64": arm64, "amd64": amd64}
        for arch, data in payloads.items():
            filename = generator.user_bundle_filename("1.2.0", arch)
            (dist / filename).write_bytes(data)
            digest = hashlib.sha256(data).hexdigest()
            (dist / (filename + ".sha256")).write_text(
                "%s  %s\n" % (digest, filename), encoding="utf-8")
        return dist

    def test_accepts_matching_bundles_and_checksums(self):
        with tempfile.TemporaryDirectory() as raw:
            dist = self.make_dist(raw)
            entries = generator.inspect_user_bundles(dist, "1.2.0")
            self.assertEqual([entry["arch"] for entry in entries], ["arm64", "amd64"])
            for entry, data in zip(entries, (b"user-arm64", b"user-amd64")):
                self.assertEqual(entry["platform"], "linux")
                self.assertEqual(entry["variant"], "user-bundle")
                self.assertEqual(entry["packageVersion"], "1.2.0")
                self.assertEqual(entry["filename"],
                                 generator.user_bundle_filename("1.2.0", entry["arch"]))
                self.assertEqual(entry["size"], len(data))
                self.assertEqual(entry["sha256"], hashlib.sha256(data).hexdigest())

    def test_accepts_binary_mode_marker(self):
        with tempfile.TemporaryDirectory() as raw:
            dist = self.make_dist(raw)
            filename = generator.user_bundle_filename("1.2.0", "arm64")
            digest = hashlib.sha256(b"user-arm64").hexdigest()
            (dist / (filename + ".sha256")).write_text(
                "%s *%s\n" % (digest, filename), encoding="utf-8")
            entries = generator.inspect_user_bundles(dist, "1.2.0")
            self.assertEqual(len(entries), 2)

    def test_rejects_wrong_checksum(self):
        with tempfile.TemporaryDirectory() as raw:
            dist = self.make_dist(raw)
            filename = generator.user_bundle_filename("1.2.0", "amd64")
            (dist / (filename + ".sha256")).write_text(
                "%s  %s\n" % ("0" * 64, filename), encoding="utf-8")
            with self.assertRaises(generator.UpdateError):
                generator.inspect_user_bundles(dist, "1.2.0")

    def test_rejects_wrong_filename_in_sidecar(self):
        with tempfile.TemporaryDirectory() as raw:
            dist = self.make_dist(raw)
            filename = generator.user_bundle_filename("1.2.0", "amd64")
            digest = hashlib.sha256(b"user-amd64").hexdigest()
            (dist / (filename + ".sha256")).write_text(
                "%s  other.tar.gz\n" % digest, encoding="utf-8")
            with self.assertRaises(generator.UpdateError):
                generator.inspect_user_bundles(dist, "1.2.0")

    def test_rejects_missing_sidecar_malformed_sidecar(self):
        with tempfile.TemporaryDirectory() as raw:
            dist = self.make_dist(raw)
            filename = generator.user_bundle_filename("1.2.0", "arm64")
            sidecar = dist / (filename + ".sha256")
            # Optional sidecar may be omitted; archive bytes are hashed directly.
            sidecar.unlink()
            entries = generator.inspect_user_bundles(dist, "1.2.0")
            self.assertEqual(entries[0]["sha256"],
                             hashlib.sha256(b"user-arm64").hexdigest())
            sidecar.write_text("", encoding="utf-8")
            with self.assertRaises(generator.UpdateError):
                generator.inspect_user_bundles(dist, "1.2.0")
            sidecar.write_text("garbage\n", encoding="utf-8")
            with self.assertRaises(generator.UpdateError):
                generator.inspect_user_bundles(dist, "1.2.0")
            sidecar.unlink()

    def test_rejects_missing_archive(self):
        with tempfile.TemporaryDirectory() as raw:
            dist = self.make_dist(raw)
            (dist / generator.user_bundle_filename("1.2.0", "arm64")).unlink()
            with self.assertRaises(generator.UpdateError):
                generator.inspect_user_bundles(dist, "1.2.0")


if __name__ == "__main__":
    unittest.main()
