"""Verify both platform packages and publish the checked-out tag."""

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


def manifest(assets: dict[Path, str]) -> str:
    return "".join(f"{assets[path]}  {path.name}\n" for path in sorted(assets, key=lambda p: p.name))


def releaseAssets(folder: Path, version: str) -> dict[Path, str]:
    base = f"procglass-{version}"
    expected = {
        folder / "arch" / "SHA256SUMS": [f"{base}-1-x86_64.pkg.tar.zst", f"{base}.tar.zst"],
        folder / "windows" / "SHA256SUMS.windows": [f"{base}-windows-x64.msi", f"{base}-windows-x64.zip"],
    }
    assets = {}
    for sums, names in expected.items():
        files = {sums.parent / name: checksum(sums.parent / name) for name in names}
        if sums.read_text(encoding="ascii") != manifest(files):
            raise ValueError(f"Release artifact checksums do not match {sums.name}")
        assets.update(files)
    combined = folder / "SHA256SUMS"
    combined.write_bytes(manifest(assets).encode("ascii"))
    assets[combined] = checksum(combined)
    return assets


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
        gh("release", "upload", tag, "--repo", repo, "--clobber", *map(str, assets))
        release = json.loads(gh("release", "view", tag, "--repo", repo, "--json", "databaseId,isDraft"))
        if not release["isDraft"]:
            raise ValueError(f"Expected a draft release for {tag}")
        uploaded = json.loads(gh("api", f"repos/{repo}/releases/{release['databaseId']}/assets"))
        digests = {item["name"]: item["digest"] for item in uploaded if item["state"] == "uploaded"}
        if digests != {path.name: f"sha256:{digest}" for path, digest in assets.items()}:
            raise ValueError("Draft release assets do not match the verified build artifacts")
        if remoteCommit(repo, tag) != head:
            raise ValueError(f"Tag {tag} moved during upload")
        gh("release", "edit", tag, "--repo", repo, "--draft=false", "--notes-file", str(notes))
    print(f"Published {tag} with {len(assets)} verified assets")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", help="GitHub repository in owner/name form")
    parser.add_argument("--repository-url")
    parser.add_argument("--verify-only", action="store_true", help="check the archives without contacting GitHub")
    parser.add_argument("--tag", required=True)
    parser.add_argument("--artifacts", required=True, type=Path)
    args = parser.parse_args()
    try:
        root = Path(__file__).resolve().parents[1]
        if args.verify_only:
            releaseAssets(args.artifacts, verifyVersion(args.tag, root))
            print((args.artifacts / "SHA256SUMS").read_text(encoding="ascii"), end="")
        elif args.repo and args.repository_url:
            publish(root, args.repo, args.repository_url, args.tag, args.artifacts)
        else:
            parser.error("Publishing requires --repo and --repository-url")
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")
