"""Exercise the release workflow against local Git history and a GitHub CLI fixture."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from publishRelease import checksum, git, publish, releaseAssets, releaseNotes, previousTag, verifyVersion


class ReleasePipelineTest(unittest.TestCase):
    repo = "owner/procglass"
    url = "https://github.com/owner/procglass"

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        git(self.root, "init", "-q", "-b", "main")
        git(self.root, "config", "user.name", "ProcGlass Tests")
        git(self.root, "config", "user.email", "procglass@example.invalid")
        self.commit("CMakeLists.txt", "project(ProcGlass VERSION 1.0.0 LANGUAGES C CXX)", "Initial implementation")

    def commit(self, file, contents, subject):
        (self.root / file).write_text(contents)
        git(self.root, "add", file)
        git(self.root, "commit", "-qm", subject)

    def testVersionAndChangelog(self):
        git(self.root, "tag", "v1.0.0")
        git(self.root, "checkout", "-qb", "feature")
        self.commit("feature", "fixture", "Implement feature")
        git(self.root, "checkout", "-q", "main")
        self.commit("CMakeLists.txt", "project(ProcGlass VERSION 1.1.0 LANGUAGES C CXX)", "Advance release")
        git(self.root, "tag", "v1.0.5")  # This tag was never published.
        git(self.root, "tag", "v1.0.6")  # This release is still a draft.
        git(self.root, "merge", "--no-ff", "-qm", "Merge feature", "feature")
        head = git(self.root, "rev-parse", "HEAD").decode().strip()
        self.assertEqual(verifyVersion("v1.1.0", self.root), "1.1.0")
        with self.assertRaisesRegex(ValueError, "does not match"):
            verifyVersion("v1.1.1", self.root)
        with self.assertRaisesRegex(ValueError, "Expected a"):
            verifyVersion("v1.1.0-rc1", self.root)

        initial = releaseNotes(self.root, self.url, "v1.1.0", head, None)
        self.assertIn("Initial release", initial)
        self.assertIn("Initial implementation", initial)
        releases = [{"tag_name": "v1.0.6", "draft": True, "prerelease": False},
                    {"tag_name": "v1.0.0", "draft": False, "prerelease": False}]
        previous = previousTag(self.root, head, releases)
        self.assertEqual(previous, "v1.0.0")
        notes = releaseNotes(self.root, self.url, "v1.1.0", head, previous)
        self.assertIn("Advance release", notes)
        self.assertIn("Implement feature", notes)
        self.assertIn("Merge feature", notes)
        self.assertIn("/compare/v1.0.0...v1.1.0", notes)

    def stageArtifacts(self):
        artifacts = self.root / "artifacts"
        arch = artifacts / "arch"
        windows = artifacts / "windows"
        arch.mkdir(parents=True)
        windows.mkdir()
        for name in ("procglass-1.0.0-1-x86_64.pkg.tar.zst", "procglass-1.0.0.tar.zst"):
            (arch / name).write_text(name)
        (arch / "SHA256SUMS").write_text("".join(f"{checksum(file)}  {file.name}\n"
                                                for file in sorted(arch.iterdir())))
        packages = [windows / f"procglass-1.0.0-windows-x64.{ext}" for ext in ("msi", "zip")]
        for package in packages:
            package.write_bytes(package.name.encode())
        (windows / "SHA256SUMS.windows").write_bytes(
            "".join(f"{checksum(package)}  {package.name}\r\n" for package in packages).encode())
        return artifacts

    def testRejectIncompleteOrCorruptedPackages(self):
        artifacts = self.stageArtifacts()
        for ext in ("msi", "zip"):
            package = artifacts / "windows" / f"procglass-1.0.0-windows-x64.{ext}"
            package.unlink()
            with self.assertRaises(FileNotFoundError):
                releaseAssets(artifacts, "1.0.0")
            package.write_bytes(b"unexpected content")
            with self.assertRaisesRegex(ValueError, "SHA256SUMS.windows"):
                releaseAssets(artifacts, "1.0.0")
            package.write_bytes(package.name.encode())
        (artifacts / "arch" / "SHA256SUMS").write_bytes(b"")
        with self.assertRaisesRegex(ValueError, "SHA256SUMS"):
            releaseAssets(artifacts, "1.0.0")
        self.assertFalse((artifacts / "SHA256SUMS").exists())

    def testPartialUploadAndPublishedRerun(self):
        head = git(self.root, "rev-parse", "HEAD").decode().strip()
        artifacts = self.stageArtifacts()

        releases = []
        mutations = []
        uploaded = []
        interrupted = True

        def fakeGh(*args):
            nonlocal interrupted
            endpoint = args[-1]
            if args[0] == "api":
                if endpoint.endswith("/git/ref/tags/v1.0.0"):
                    return json.dumps({"object": {"type": "tag", "sha": "annotated-tag"}})
                if endpoint.endswith("/git/tags/annotated-tag"):
                    return json.dumps({"object": {"type": "commit", "sha": head}})
                if endpoint.endswith("/releases?per_page=100"):
                    return json.dumps([releases])
                if endpoint.endswith("/releases/17/assets"):
                    return json.dumps(uploaded)
            if args[:2] == ("release", "view"):
                return json.dumps({"databaseId": 17, "isDraft": releases[0]["draft"]})
            self.assertEqual(args[2], "v1.0.0")
            mutations.append(args[1])
            if args[1] == "create":
                self.assertIn("--draft", args)
                self.assertIn("--verify-tag", args)
                notes = Path(args[args.index("--notes-file") + 1]).read_text()
                self.assertIn("Initial implementation", notes)
                releases.append({"tag_name": args[2], "draft": True, "prerelease": False, "body": notes})
            elif args[1] == "upload":
                self.assertTrue(releases[0]["draft"])
                files = list(map(Path, args[args.index("--clobber") + 1:]))
                self.assertCountEqual([file.name for file in files],
                                      ["procglass-1.0.0-1-x86_64.pkg.tar.zst", "procglass-1.0.0.tar.zst",
                                       "procglass-1.0.0-windows-x64.msi", "procglass-1.0.0-windows-x64.zip",
                                       "SHA256SUMS"])
                expected = sorted(file.name for file in files if file.name != "SHA256SUMS")
                hashes = {file.name: checksum(file) for file in files}
                self.assertEqual((artifacts / "SHA256SUMS").read_bytes(),
                                 "".join(f"{hashes[name]}  {name}\n" for name in expected).encode())
                uploaded[:] = [{"name": file.name, "digest": f"sha256:{checksum(file)}", "state": "uploaded"}
                               for file in files]
                if interrupted:
                    interrupted = False
                    uploaded.pop()
                    raise subprocess.CalledProcessError(1, args)
            elif args[1] == "edit":
                self.assertIn("--draft=false", args)
                releases[0]["draft"] = False
            else:
                self.fail(f"Unexpected GitHub CLI call {args}")
            return ""

        with patch("publishRelease.gh", side_effect=fakeGh):
            with self.assertRaises(subprocess.CalledProcessError):
                publish(self.root, self.repo, self.url, "v1.0.0", artifacts)
            self.assertTrue(releases[0]["draft"])
            publish(self.root, self.repo, self.url, "v1.0.0", artifacts)
            self.assertFalse(releases[0]["draft"])
            publish(self.root, self.repo, self.url, "v1.0.0", artifacts)
        self.assertEqual(mutations, ["create", "upload", "upload", "edit"])


if __name__ == "__main__":
    unittest.main()
