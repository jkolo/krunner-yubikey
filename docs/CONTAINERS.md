# Building and testing in a container

A container shows whether the program builds and its tests pass on a clean Arch Linux. It needs nothing but `podman`:

```bash
scripts/run-tests-podman.sh                          # all tests
scripts/run-tests-podman.sh -R test_oath_protocol    # arguments are for ctest
```

The [`Containerfile`](../Containerfile) has two stages:

| Stage | Contains | Built by |
|---|---|---|
| `builder` | compiler, tools and libraries | `scripts/build-container.sh builder`, and the [pipeline](CI_CD.md) |
| `test` | also the program with its tests, built with the preset `clang-release` | `scripts/build-container.sh` |

Only the files that [`.dockerignore`](../.dockerignore) names get into the image, with `podman`, too. The packages of Arch Linux are
as old as the image `builder`; to get new ones, build it with `podman build --no-cache --target builder`.

To work in the container on the files of your computer:

```bash
podman run --rm -it -v .:/workspace registry.kolosowscy.pl/krunner-yubikey-oath:builder-latest bash
```

`docker-compose.yml` offers the same with `podman-compose run --rm build`, `test` and `dev`, and keeps the compiled files in a volume.
[`k8s/`](../k8s/README.md) runs the images in Kubernetes.

The tests need no key, no `pcscd`, no screen and no message bus, see [TEST_IMPLEMENTATION.md](../TEST_IMPLEMENTATION.md).
