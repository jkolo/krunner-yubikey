# Pipeline

GitLab runs [`.gitlab-ci.yml`](../.gitlab-ci.yml) for every branch, merge request and tag. Every job works in the same image.

| Job | What it does |
|---|---|
| `builder-image` | Builds the stage `builder` of the [`Containerfile`](../Containerfile), which contains the tools and libraries, and pushes it as `builder-<branch>` |
| `build` | Compiles the program and its tests. The only job that does, the others use its result |
| `test` | Runs all tests and measures which lines of `src/` they run. The merge request shows both |
| `clang-tidy` | Checks `src/` with [`.clang-tidy`](../.clang-tidy). Every finding is an error |

The runner needs the tag `docker`, and access to the image: if the registry asks for a password for that, too, give the runner
`DOCKER_AUTH_CONFIG`.

## Variables

Settings → CI/CD → Variables:

| Variable | Type | For |
|---|---|---|
| `REGISTRY_USER`, `REGISTRY_PASSWORD` | variable, masked | pushing the image to `registry.kolosowscy.pl`, in `builder-image` only |

## The same on your computer

```bash
scripts/run-tests-podman.sh                 # build and test, see CONTAINERS.md
cmake --preset clang-tidy && cmake --build --preset clang-tidy -j"$(nproc)"    # without a container
```

## Releases

The pipeline does not publish anything, so this is done by hand:

1. Set the version in `CMakeLists.txt`, and give the changes in `CHANGELOG.md` its number.
2. Commit as `chore: release version X.Y.Z`, tag with `git tag -a vX.Y.Z` and push both.
3. GitHub mirrors the commit and the tag. Wait until the tag is there, or else the next command makes one of its own. Then publish the
   release, with the section of `CHANGELOG.md` as its text:
   `gh release create vX.Y.Z --repo jkolo/yubikey-oath-krunner --title "Release X.Y.Z" --notes-file <file>`.
4. In the repository of the AUR package, set `pkgver` and the checksum of GitHub's own archive of the tag
   (`https://github.com/jkolo/yubikey-oath-krunner/archive/vX.Y.Z.tar.gz`) in `PKGBUILD`, run `makepkg --printsrcinfo > .SRCINFO`,
   build the package once, then commit and push.
