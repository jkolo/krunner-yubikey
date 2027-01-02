# Pipeline

GitLab runs [`.gitlab-ci.yml`](../.gitlab-ci.yml) for every branch, merge request and tag. Every job works in the same image.

| Job | What it does |
|---|---|
| `builder-image` | Builds the stage `builder` of the [`Containerfile`](../Containerfile), which contains the tools and libraries, and pushes it as `builder-<branch>` |
| `build` | Compiles the program and its tests. The only job that does, the others use its result |
| `test` | Runs all tests and measures which lines of `src/` they run. The merge request shows both |
| `clang-tidy` | Checks `src/` with [`.clang-tidy`](../.clang-tidy). Every finding is an error |
| `package:tarball`, `deploy:github-release`, `deploy:aur-update` | Only for tags, see [Releases](#releases) |

The runner needs the tag `docker`, and access to the image: if the registry asks for a password for that, too, give the runner
`DOCKER_AUTH_CONFIG`.

## Variables

Settings → CI/CD → Variables:

| Variable | Type | For |
|---|---|---|
| `REGISTRY_USER`, `REGISTRY_PASSWORD` | variable, masked | pushing the image to `registry.kolosowscy.pl`, in `builder-image` only |
| `GITHUB_TOKEN` | variable, masked | a GitHub token with the scope `repo` |
| `AUR_SSH_KEY` | file, masked | the private key of an SSH key that the AUR account knows |
| `AUR_GIT_EMAIL`, `AUR_GIT_NAME` | variable | the author of the commits in the AUR |

## The same on your computer

```bash
scripts/run-tests-podman.sh                 # build and test, see CONTAINERS.md
cmake --preset clang-tidy && cmake --build --preset clang-tidy -j"$(nproc)"    # without a container
```

## Releases

1. Set the version in `CMakeLists.txt`, and give the changes in `CHANGELOG.md` its number.
2. Commit as `chore: release version X.Y.Z`, tag with `git tag -a vX.Y.Z` and push both.
3. GitHub mirrors the commit and the tag. Publish the release there, with the section of `CHANGELOG.md` as its text:
   `gh release create vX.Y.Z --repo jkolo/yubikey-oath-krunner --title "Release X.Y.Z" --notes-file <file>`.
4. In the repository of the AUR package, set `pkgver` and the checksum of GitHub's own archive of the tag
   (`https://github.com/jkolo/yubikey-oath-krunner/archive/vX.Y.Z.tar.gz`) in `PKGBUILD`, run `makepkg --printsrcinfo > .SRCINFO`,
   build the package once, then commit and push.

`scripts/update-aur-package.sh` does not do step 4 correctly: it takes another archive, whose folder has another name than `PKGBUILD`
expects.

The jobs for tags are meant to do steps 3 and 4, but cannot do it yet: `package:tarball` looks for file names that its script does not
use, the image contains no `gh`, nothing gives `AUR_SSH_KEY` to SSH, and `makepkg` refuses to run as root.
