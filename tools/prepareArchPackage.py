"""Stage a makepkg recipe and an archive of the committed source and pinned submodules."""

import argparse
import hashlib
from pathlib import Path
import re
import subprocess
import tempfile


versionTag = re.compile(r"v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)")


def git(root: Path, *args: str) -> bytes:
    return subprocess.check_output(["git", "-C", root, *args])


def verifyVersion(tag: str, root: Path) -> str:
    if not versionTag.fullmatch(tag):
        raise ValueError(f"Expected a vMAJOR.MINOR.PATCH tag, got {tag!r}")
    cmake = git(root, "show", "HEAD:CMakeLists.txt").decode()
    project = re.search(r"(?m)^project\(ProcGlass VERSION ([0-9]+\.[0-9]+\.[0-9]+)\b", cmake)
    if not project or f"v{project[1]}" != tag:
        raise ValueError(f"Tag {tag} does not match the CMake project version")
    return project[1]


def exportTree(root: Path, revision: str, destination: Path) -> None:
    destination.mkdir(parents=True, exist_ok=True)
    with subprocess.Popen(["git", "-C", root, "archive", "--format=tar", revision], stdout=subprocess.PIPE) as archive:
        with archive.stdout:
            subprocess.run(["tar", "-xf", "-", "-C", destination], stdin=archive.stdout, check=True)
        if archive.wait():
            raise RuntimeError(f"Could not archive {root} at {revision}")
    for entry in git(root, "ls-tree", "-rz", revision).split(b"\0"):
        if not entry.startswith(b"160000 commit "):
            continue
        metadata, name = entry.split(b"\t", 1)
        path = Path(name.decode())
        commit = metadata.split()[2].decode()
        submodule = root / path
        if not (submodule / ".git").exists():
            raise ValueError(f"Missing submodule at {submodule}. Run git submodule update --init --recursive")
        exportTree(submodule, commit, destination / path)


def checksum(path: Path) -> str:
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def prepare(root: Path, version: str, output: Path) -> None:
    output.mkdir(parents=True, exist_ok=True)
    name = f"procglass-{version}"
    archive = output / f"{name}.tar.zst"
    epoch = git(root, "show", "-s", "--format=%ct", "HEAD").decode().strip()
    with tempfile.TemporaryDirectory(dir=output) as temp:
        stage = Path(temp)
        exportTree(root, "HEAD", stage / name)
        tmpArchive = stage / archive.name
        subprocess.run(["tar", "--sort=name", "--format=gnu", f"--mtime=@{epoch}", "--owner=0", "--group=0",
                        "--numeric-owner", "--zstd", "-cf", tmpArchive, "-C", stage, name], check=True)
        arch = stage / name / "packaging" / "arch"
        script = arch / "procglass-collector.install"
        recipe = (arch / "PKGBUILD.in").read_text()
        recipe = recipe.replace("@PROJECT_VERSION@", version).replace("@SOURCE_SHA256@", checksum(tmpArchive))
        recipe = recipe.replace("@INSTALL_SHA256@", checksum(script))
        tmpArchive.replace(archive)
        (output / script.name).write_bytes(script.read_bytes())
        (output / "PKGBUILD").write_text(recipe)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tag", required=True, help="version tag for the checked-out commit")
    parser.add_argument("--output", type=Path, help="omit to validate the tag without creating files")
    args = parser.parse_args()
    try:
        root = Path(__file__).resolve().parents[1]
        version = verifyVersion(args.tag, root)
        if args.output:
            prepare(root, version, args.output)
    except (ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")
