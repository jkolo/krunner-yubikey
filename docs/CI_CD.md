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

1. Set the version in `CMakeLists.txt`, `src/krunner/yubikeyrunner.json` and `README.md`, and give the changes in `CHANGELOG.md`
   its number.
2. Commit as `chore: release version X.Y.Z`, tag with `git tag -a vX.Y.Z` and push both.
3. Run these scripts:

```bash
scripts/create-release-tarball.sh vX.Y.Z
scripts/create-github-release.sh vX.Y.Z    # needs gh, logged in
scripts/update-aur-package.sh vX.Y.Z       # needs an SSH key that the AUR knows
```

The jobs for tags are meant to do step 3, but cannot do it yet: `package:tarball` looks for file names that its script does not
use, the image contains no `gh`, nothing gives `AUR_SSH_KEY` to SSH, and `makepkg` refuses to run as root.
