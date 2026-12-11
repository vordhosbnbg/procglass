"""Publish the checked-out tag after its Arch release artifacts pass CI."""

import argparse
import html
import json
from pathlib import Path
import re
import subprocess
import tempfile

from prepareArchPackage import checksum, git, verifyVersion, versionTag


releaseMarker = "<!-- procglass-release-workflow -->"


def gh(*args: str) -> str:
    return subprocess.check_output(["gh", *args], text=True)


def previousTag(root: Path, head: str, releases: list[dict]) -> str | None:
    candidates = {}
    for release in releases:
        tag = release["tag_name"]
        if release["draft"] or release["prerelease"] or not versionTag.fullmatch(tag):
            continue
        ref = f"refs/tags/{tag}^{{commit}}"
        resolved = subprocess.run(["git", "-C", root, "rev-parse", "--verify", "--quiet", ref],
                                  capture_output=True, text=True, check=False)
        if resolved.returncode == 0:
            commit = resolved.stdout.strip()
            if commit != head:
                candidates.setdefault(commit, tag)
    for commit in git(root, "rev-list", "--topo-order", head).decode().splitlines():
        if commit in candidates:
            return candidates[commit]
    return None


def releaseNotes(root: Path, repositoryUrl: str, tag: str, head: str, previous: str | None) -> str:
    revision = f"refs/tags/{previous}..{head}" if previous else head
    entries = git(root, "log", "--topo-order", "--format=%H%x09%s", revision).decode(errors="replace").splitlines()
    title = f"Changes since {previous}" if previous else "Initial release"
    notes = [releaseMarker, f"## {title}", ""]
    for entry in entries:
        commit, _, subject = entry.partition("\t")
        title = re.sub(r"([\\`*_\[\]~])", r"\\\1", html.escape(subject))
        notes.append(f"- {title} ([`{commit[:8]}`]({repositoryUrl}/commit/{commit}))")
    if previous:
        notes += ["", f"[Compare {previous} and {tag}]({repositoryUrl}/compare/{previous}...{tag})"]
    return "\n".join(notes) + "\n"


def remoteCommit(repo: str, tag: str) -> str:
    pointer = json.loads(gh("api", f"repos/{repo}/git/ref/tags/{tag}"))["object"]
    while pointer["type"] == "tag":
        pointer = json.loads(gh("api", f"repos/{repo}/git/tags/{pointer['sha']}"))["object"]
    if pointer["type"] != "commit":
        raise ValueError(f"Tag {tag} does not name a commit")
    return pointer["sha"]


def releaseAssets(folder: Path, version: str) -> dict[str, str]:
    required = {f"procglass-{version}-1-x86_64.pkg.tar.zst", f"procglass-collector-{version}-1-x86_64.pkg.tar.zst",
                f"procglass-{version}.tar.zst"}
    sums = folder / "SHA256SUMS"
    actual = {name: checksum(folder / name) for name in sorted(required)}
    expectedSums = "".join(f"{digest}  {name}\n" for name, digest in actual.items())
    if sums.read_text() != expectedSums:
        raise ValueError("Release artifact checksums do not match SHA256SUMS")
    return actual | {sums.name: checksum(sums)}


def publish(root: Path, repo: str, repositoryUrl: str, tag: str, folder: Path) -> None:
    version = verifyVersion(tag, root)
    head = git(root, "rev-parse", "HEAD").decode().strip()
    if remoteCommit(repo, tag) != head:
        raise ValueError(f"Tag {tag} moved after checkout")
    releasePages = gh("api", "--paginate", "--slurp", f"repos/{repo}/releases?per_page=100")
    releases = [release for page in json.loads(releasePages) for release in page]
    existing = next((release for release in releases if release["tag_name"] == tag), None)
    if existing and not existing["draft"]:
        print(f"Release {tag} is already published")
        return
    if existing and releaseMarker not in (existing["body"] or ""):
        raise ValueError(f"Draft {tag} belongs to a different publication process")

    assets = releaseAssets(folder, version)
    with tempfile.TemporaryDirectory() as temp:
        notes = Path(temp, "release-notes.md")
        notes.write_text(releaseNotes(root, repositoryUrl, tag, head, previousTag(root, head, releases)))
        if not existing:
            gh("release", "create", tag, "--repo", repo, "--draft", "--verify-tag", "--title", tag,
               "--notes-file", str(notes))
        gh("release", "upload", tag, "--repo", repo, "--clobber", *(str(folder / name) for name in assets))
        release = json.loads(gh("release", "view", tag, "--repo", repo, "--json", "databaseId,isDraft"))
        if not release["isDraft"]:
            raise ValueError(f"Expected a draft release for {tag}")
        uploaded = json.loads(gh("api", f"repos/{repo}/releases/{release['databaseId']}/assets"))
        digests = {item["name"]: item["digest"] for item in uploaded if item["state"] == "uploaded"}
        if digests != {name: f"sha256:{digest}" for name, digest in assets.items()}:
            raise ValueError("Draft release assets do not match the verified build artifacts")
        if remoteCommit(repo, tag) != head:
            raise ValueError(f"Tag {tag} moved during upload")
        gh("release", "edit", tag, "--repo", repo, "--draft=false", "--notes-file", str(notes))
    print(f"Published {tag} with {len(assets)} verified assets")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", required=True, help="GitHub repository in owner/name form")
    parser.add_argument("--repository-url", required=True)
    parser.add_argument("--tag", required=True)
    parser.add_argument("--artifacts", required=True, type=Path)
    args = parser.parse_args()
    try:
        publish(Path(__file__).resolve().parents[1], args.repo, args.repository_url, args.tag, args.artifacts)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")
