#!/usr/bin/env python3
"""Reusable validation interface for a CI-produced KylinMemo release directory.

    validate_ci_release(release_dir) -> (version, info)

release_dir is an extracted kylinmemo-update-bundle directory (produced by
packaging/generate-update-manifest.py inside the GitHub Actions "Build and
package" workflow). On success the parsed RELEASE-INFO.json dict is returned
together with the release version; every failure raises ValueError with a
message that explains the rejected check.

Checked requirements:
  * RELEASE-INFO.json exists and parses as a JSON object;
  * partial is exactly false (local dry-run bundles are never publishable);
  * gitSha is a valid 40/64 hex SHA and equals ci.headSha;
  * ci.repository matches the configured expected repository (explicit
    KYLINMEMO_CI_REPOSITORY, GitHub Actions GITHUB_REPOSITORY, or the checked-out
    git origin discovered locally) and ci.workflowPath is .github/workflows/build.yml;
  * ci.runId is a plain decimal string and ci.runUrl is exactly
    https://github.com/<expected-repository>/actions/runs/<runId>;
  * the artifacts list covers exactly the current four standard release targets
    (Linux system-qt arm64/amd64, Windows setup/portable) plus both
    user-bundle targets, with no missing, duplicate or unknown target;
    bundled-qt is rejected in this namespace;
  * updates/v2/stable/manifest.json exists and its version equals the
    RELEASE-INFO.json version; its "userBundles" array is required and covers
    exactly both user-bundle arches with variant "user-bundle".

Honesty about scope: everything in the ci object is self-declared by the CI
job that wrote RELEASE-INFO.json. These checks prove the metadata is
internally consistent and points at the expected repository, workflow and
run id; they are NOT a cryptographic signature and they cannot prove the
bundle really came from that run. The external binding must come from
cross-checking the GitHub API (kylinmemo-deploy/fetch_ci_release.py does that before
calling this module) or from the human reviewing the run page.
File bytes inside the release directory are not re-hashed here; package
integrity is enforced later by kylinmemo-deploy/package.sh and the publisher's own
validate step.
"""

import json
import os
import re
import subprocess
from pathlib import Path

EXPECTED_REPOSITORY_ENV = "KYLINMEMO_CI_REPOSITORY"
EXPECTED_WORKFLOW_PATH = ".github/workflows/build.yml"
MANIFEST_RELPATH = "updates/v2/stable/manifest.json"
_GITHUB_REMOTE_RE = re.compile(
    r"^(?:https?://github\.com/|git@github\.com:|ssh://git@github\.com/)"
    r"([^/\s]+)/([^/\s]+?)(?:\.git)?/?$")


def _discover_repository(start=None):
    """Discover owner/repo from the checked-out repository's origin URL, if any."""
    root = Path(start) if start is not None else Path(__file__).resolve().parent.parent
    try:
        result = subprocess.run(
            ["git", "-C", str(root), "config", "--get", "remote.origin.url"],
            capture_output=True, text=True, timeout=5, check=False)
    except (OSError, subprocess.SubprocessError):
        return ""
    if result.returncode != 0:
        return ""
    match = _GITHUB_REMOTE_RE.match((result.stdout or "").strip())
    if not match:
        return ""
    return "{0}/{1}".format(match.group(1), match.group(2))


def expected_repository(environ=None):
    """Return the expected GitHub repository (owner/repo).

    An explicit KYLINMEMO_CI_REPOSITORY (or CI's GITHUB_REPOSITORY) is used
    first; otherwise discover the checked-out git origin locally. If none can
    be determined or the shape is invalid, fail closed. No remote slug is
    embedded in executable code.
    """
    env = os.environ if environ is None else environ
    value = (env.get(EXPECTED_REPOSITORY_ENV) or "").strip()
    if not value:
        value = (env.get("GITHUB_REPOSITORY") or "").strip()
    if not value:
        value = _discover_repository()
    if not value:
        raise ValueError(
            "未配置 {0}，且无法从 git remote.origin.url 发现 GitHub 仓库".format(
                EXPECTED_REPOSITORY_ENV))
    if not re.match(r"^[^/\s]+/[^/\s]+$", value):
        raise ValueError(
            "{0} 不是合法的 owner/repo：{1!r}".format(EXPECTED_REPOSITORY_ENV, value))
    return value

# Current CI release standard targets (bundled-qt is not produced or accepted).
EXPECTED_TARGETS = (
    "linux-arm64-system-qt",
    "linux-amd64-system-qt",
    "windows-amd64-setup",
    "windows-amd64-portable",
)

EXPECTED_USER_BUNDLE_TARGETS = (
    "linux-arm64-user-bundle",
    "linux-amd64-user-bundle",
)
USER_BUNDLE_VARIANT = "user-bundle"
USER_BUNDLE_ARCHES = ("arm64", "amd64")

GIT_SHA_RE = re.compile(r"[0-9a-f]{40}|[0-9a-f]{64}")
RUN_ID_RE = re.compile(r"[1-9][0-9]*")
SHA256_RE = re.compile(r"[0-9a-f]{64}")

CI_REQUIRED_FIELDS = (
    "repository",
    "workflow",
    "workflowPath",
    "runId",
    "runUrl",
    "ref",
    "eventName",
    "headSha",
)


def _is_strict_version(value):
    """True for exactly three numeric components without leading zeros."""
    if not isinstance(value, str):
        return False
    parts = value.split(".")
    if len(parts) != 3:
        return False
    return all(
        part.isdigit() and not (len(part) > 1 and part.startswith("0"))
        for part in parts)


def _expected_run_url(run_id):
    return "https://github.com/{0}/actions/runs/{1}".format(expected_repository(), run_id)


def _load_json(path, description):
    try:
        data = json.loads(Path(path).read_text(encoding="utf-8"))
    except OSError as error:
        raise ValueError("cannot read {0}: {1}".format(description, error)) from error
    except ValueError as error:
        raise ValueError("cannot parse {0}: {1}".format(description, error)) from error
    return data


def _validate_targets(artifacts, expected_targets=EXPECTED_TARGETS):
    if not isinstance(artifacts, list):
        raise ValueError(
            "RELEASE-INFO.json 'artifacts' must be a list, got {0}".format(
                type(artifacts).__name__))
    targets = []
    for index, entry in enumerate(artifacts):
        if not isinstance(entry, dict):
            raise ValueError("RELEASE-INFO.json artifacts[{0}] is not an object".format(index))
        target = entry.get("target")
        if not isinstance(target, str) or not target:
            raise ValueError(
                "RELEASE-INFO.json artifacts[{0}] has no string 'target'".format(index))
        targets.append(target)
    duplicates = sorted({name for name in targets if targets.count(name) > 1})
    if duplicates:
        raise ValueError(
            "RELEASE-INFO.json has duplicate artifact targets: {0}".format(
                ", ".join(duplicates)))
    missing = [name for name in expected_targets if name not in targets]
    if missing:
        raise ValueError("RELEASE-INFO.json is missing artifact targets: {0}".format(
            ", ".join(missing)))
    unknown = sorted(set(targets) - set(expected_targets))
    if unknown:
        raise ValueError(
            "RELEASE-INFO.json has unexpected artifact targets: {0}".format(
                ", ".join(unknown)))


def _validate_manifest_user_bundles(manifest, version):
    """Validate the required top-level manifest userBundles array.

    New full CI releases must declare both Linux user-bundle targets; an
    absent or empty array is rejected. Returns normalized entries.
    """
    if "userBundles" not in manifest:
        raise ValueError(
            "manifest.json is missing required 'userBundles' array")
    raw = manifest["userBundles"]
    if not isinstance(raw, list):
        raise ValueError(
            "manifest.json 'userBundles' must be an array")
    if not raw:
        raise ValueError(
            "manifest.json 'userBundles' must cover both {0}".format(
                ", ".join(EXPECTED_USER_BUNDLE_TARGETS)))
    seen = set()
    normalized = []
    for index, entry in enumerate(raw):
        where = "manifest.json userBundles[{0}]".format(index)
        if not isinstance(entry, dict):
            raise ValueError("{0} is not an object".format(where))
        platform = entry.get("platform")
        arch = entry.get("arch")
        variant = entry.get("variant")
        if platform != "linux":
            raise ValueError(
                "{0} platform must be 'linux', got {1!r}".format(where, platform))
        if arch not in USER_BUNDLE_ARCHES:
            raise ValueError(
                "{0} arch is {1!r}, expected arm64/amd64".format(where, arch))
        if variant != USER_BUNDLE_VARIANT:
            raise ValueError(
                "{0} variant must be 'user-bundle', got {1!r}".format(
                    where, variant))
        key = (platform, arch, variant)
        if key in seen:
            raise ValueError(
                "{0} duplicates target {1}-{2}-{3}".format(
                    where, platform, arch, variant))
        seen.add(key)
        if entry.get("packageVersion") != version:
            raise ValueError(
                "{0} packageVersion {1!r} does not equal manifest version "
                "{2!r}".format(where, entry.get("packageVersion"), version))
        path = entry.get("path")
        if not isinstance(path, str) or not path:
            raise ValueError("{0} path must be a non-empty string".format(where))
        if path.startswith("/") or "\\" in path:
            raise ValueError(
                "{0} path must be relative without backslashes".format(where))
        target = "linux-{0}-user-bundle".format(arch)
        parts = path.split("/")
        if (len(parts) != 4 or parts[0] != "files" or parts[1] != version
                or parts[2] != target or not parts[3]):
            raise ValueError(
                "{0} path must look like files/{1}/{2}/<file>".format(
                    where, version, target))
        if any(part in (".", "..") for part in parts):
            raise ValueError("{0} path must not contain . or ..".format(where))
        size = entry.get("size")
        if isinstance(size, bool) or not isinstance(size, int) or size < 0:
            raise ValueError(
                "{0} size must be a non-negative integer".format(where))
        sha256 = entry.get("sha256")
        if not isinstance(sha256, str) or not SHA256_RE.fullmatch(sha256):
            raise ValueError(
                "{0} sha256 must be 64 lowercase hex characters".format(where))
        normalized.append({
            "platform": platform,
            "arch": arch,
            "variant": variant,
            "packageVersion": entry.get("packageVersion"),
            "path": path,
            "size": size,
            "sha256": sha256,
        })
    targets = sorted(
        "linux-{0}-user-bundle".format(entry["arch"]) for entry in normalized)
    if targets != sorted(EXPECTED_USER_BUNDLE_TARGETS):
        raise ValueError(
            "manifest.json 'userBundles' must cover exactly {0}".format(
                ", ".join(EXPECTED_USER_BUNDLE_TARGETS)))
    return normalized


def validate_ci_release(release_dir):
    """Validate an extracted CI update bundle; return (version, info).

    Raises ValueError on every failure listed in the module docstring.
    """
    release_dir = Path(release_dir)
    info_path = release_dir / "RELEASE-INFO.json"
    if not info_path.is_file():
        raise ValueError("missing RELEASE-INFO.json in {0}".format(release_dir))
    info = _load_json(info_path, "RELEASE-INFO.json")
    if not isinstance(info, dict):
        raise ValueError("RELEASE-INFO.json is not a JSON object")

    version = info.get("version")
    if not _is_strict_version(version):
        raise ValueError(
            "RELEASE-INFO.json 'version' is not a strict X.Y.Z version: "
            "{0!r}".format(version))

    if info.get("partial") is not False:
        raise ValueError(
            "RELEASE-INFO.json 'partial' must be exactly false, got "
            "{0!r}; partial bundles must never be published".format(
                info.get("partial")))

    git_sha = info.get("gitSha")
    if not isinstance(git_sha, str) or not GIT_SHA_RE.fullmatch(git_sha):
        raise ValueError(
            "RELEASE-INFO.json 'gitSha' is not a 40/64 character lowercase "
            "hex SHA: {0!r}".format(git_sha))

    ci = info.get("ci")
    if not isinstance(ci, dict):
        raise ValueError(
            "RELEASE-INFO.json is missing the 'ci' object; rebuild the "
            "release in GitHub Actions")
    for field in CI_REQUIRED_FIELDS:
        value = ci.get(field)
        if not isinstance(value, str) or not value:
            raise ValueError(
                "RELEASE-INFO.json ci.{0} must be a non-empty string, got "
                "{1!r}".format(field, value))

    repository = expected_repository()
    if ci["repository"] != repository:
        raise ValueError(
            "RELEASE-INFO.json ci.repository is {0!r}, expected {1!r}".format(
                ci["repository"], repository))
    if ci["workflowPath"] != EXPECTED_WORKFLOW_PATH:
        raise ValueError(
            "RELEASE-INFO.json ci.workflowPath is {0!r}, expected {1!r}".format(
                ci["workflowPath"], EXPECTED_WORKFLOW_PATH))
    if ci["eventName"] not in ("push", "workflow_dispatch"):
        raise ValueError(
            "RELEASE-INFO.json ci.eventName is {0!r}; pull requests are not "
            "publishable".format(ci["eventName"]))
    if not RUN_ID_RE.fullmatch(ci["runId"]):
        raise ValueError(
            "RELEASE-INFO.json ci.runId is not a plain decimal run id: "
            "{0!r}".format(ci["runId"]))
    if ci["runUrl"] != _expected_run_url(ci["runId"]):
        raise ValueError(
            "RELEASE-INFO.json ci.runUrl {0!r} does not exactly match the "
            "expected {1!r}".format(ci["runUrl"], _expected_run_url(ci["runId"])))
    if git_sha != ci["headSha"]:
        raise ValueError(
            "RELEASE-INFO.json gitSha {0} does not equal ci.headSha {1}".format(
                git_sha, ci["headSha"]))

    manifest_path = release_dir / MANIFEST_RELPATH
    if not manifest_path.is_file():
        raise ValueError("missing {0} in {1}".format(MANIFEST_RELPATH, release_dir))
    manifest = _load_json(manifest_path, MANIFEST_RELPATH)
    if not isinstance(manifest, dict):
        raise ValueError("{0} is not a JSON object".format(MANIFEST_RELPATH))
    manifest_version = manifest.get("version")
    if manifest_version != version:
        raise ValueError(
            "{0} version {1!r} does not equal RELEASE-INFO.json version "
            "{2!r}".format(MANIFEST_RELPATH, manifest_version, version))

    _validate_manifest_user_bundles(manifest, version)
    expected_targets = list(EXPECTED_TARGETS) + list(EXPECTED_USER_BUNDLE_TARGETS)
    _validate_targets(info.get("artifacts"), expected_targets)

    return version, info


if __name__ == "__main__":
    import sys

    if len(sys.argv) != 2:
        print("usage: python -I kylinmemo-deploy/ci_release.py <release-dir>", file=sys.stderr)
        sys.exit(2)
    try:
        release_version, _ = validate_ci_release(sys.argv[1])
    except ValueError as error:
        print("ERROR: {0}".format(error), file=sys.stderr)
        sys.exit(1)
    print("OK: KylinMemo {0} CI release metadata".format(release_version))
