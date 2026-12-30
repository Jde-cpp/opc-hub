# Self-hosted CI runner

A containerised, auto-registering GitHub Actions runner for the Jde Linux builds.

The image adds the clang++-23 / libc++ toolchain to
[`myoung34/github-runner`](https://github.com/myoung34/docker-github-actions-runner).

The 2 GB third-party dependency tree is **bind-mounted from the host**, not baked in.

Three workflows run on it, picked by the `[self-hosted, clang23]` labels:

- [`linux-ci.yml`](../workflows/linux-ci.yml) - the debug build and the `ctest` suites.
- [`linux-release.yml`](../workflows/linux-release.yml) - the release build: `.deb`, per-user tarball and demo tarball.
- [`linux-mysql.yml`](../workflows/linux-mysql.yml) - the db-backed suites against the host's MySQL, by hand.

## Build the image

```bash
sudo docker build -t jde-ci-runner:latest .github/docker
```

The base is pinned in the Dockerfile to `myoung34/github-runner:2.339.1-ubuntu-noble`
(Ubuntu 24.04, glibc 2.39, runner 2.339.1). Base-tag selection has two traps:

- **Distro:** only the `*-ubuntu-noble` tags are noble. The bare version tags
  (`2.336.0`), `latest`, and `ubuntu-focal` are **focal**. Focal has glibc 2.31, below the 2.38
  the mounted host deps need. It also lacks `liburing-dev` in apt and ships a too-old cmake.
  Jammy (2.35) also fails the glibc floor. Symptom of getting this wrong: `apt` can't find
  `liburing-dev`, or `GLIBC_x.y not found` when the mounted deps load.
- **Runner version:** keep it at what GitHub currently serves.

  A stale pin is not fatal. The image's `CMD` runs the listener under the runner's own `run.sh`.
  Its helper waits for the detached updater's `update.finished` flag and relaunches the new
  listener in place. Verified 2026-09-04: a 2.336.0 container updated to 2.337.0 and was back to
  `Listening for Jobs` in 80 s with no restart.

  The cost of a stale pin: every container recreation self-updates before taking a job, and the
  image no longer matches what runs.

  Before that `CMD` the update **bricked** the container. PID 1 was `bin/Runner.Listener` itself.
  Its exit for the update made `--restart always` restart the container and kill the updater
  mid-copy, after it had already moved `bin` aside. Every later start exited 127 on a missing
  `./bin/Runner.Listener`, `config.sh` included. The runner never registered and jobs sat
  **queued** with no runner. On 2026-09-03 that was 631 restarts and run #70 waiting three hours.
  Recovery was a rebuild + `docker rm`, the damage being in the writable layer.

  [`runner-version-check.yml`](../workflows/runner-version-check.yml) watches the pin weekly. It runs on a
  GitHub-hosted runner on purpose, so it reports even when the self-hosted one is down.
  It fails once GitHub serves a newer runner than the pin. Once the matching `<version>-ubuntu-noble` base tag is
  published, its job summary gives the rebuild commands. Until then the summary says the pin cannot be bumped yet.

  To check by hand, compare the newest `<version>-ubuntu-noble` tag on
  [Docker Hub](https://hub.docker.com/r/myoung34/github-runner/tags?name=ubuntu-noble)
  against [`actions/runner`'s latest release](https://github.com/actions/runner/releases/latest).
  Then bump the pin, or override it without editing:

```bash
sudo docker build --build-arg BASE_IMAGE=myoung34/github-runner:<version>-ubuntu-noble \
  -t jde-ci-runner:latest .github/docker
```

## Run the runner

Replace the placeholder `gha-runner` (registered from the bare image) with the toolchain image.

`ACCESS_TOKEN` is a PAT with `repo` scope, or a fine-grained one with Actions and Administration read/write. The
container uses it to fetch its own registration tokens.

```bash
sudo docker rm -f gha-runner 2>/dev/null || true

sudo docker run -d --restart always --name gha-runner \
  -e REPO_URL="https://github.com/Jde-cpp/opc-hub" \
  -e ACCESS_TOKEN="<PAT>" \
  -e RUNNER_NAME="jde-ci" \
  -e RUNNER_SCOPE="repo" \
  -e EPHEMERAL="1" \
  -e LABELS="linux,container,clang23" \
  -e REPO_DIR="/deps" \
  --network host \
  -v /home/duffyj/code/libs/install:/deps/install:ro \
  -v /home/duffyj/code/libs/UA-Nodeset:/deps/UA-Nodeset:ro \
  --tmpfs /mnt/ram:exec,size=24g \
  --security-opt seccomp=unconfined \
  --cap-add SYS_PTRACE \
  jde-ci-runner:latest
```

The build writes to `/mnt/ram` (per `JDE_BUILD_DIR`), a tmpfs ramdisk, for speed.

Size it above the full debug build (ASan + debug info, ~13 GB), so `24g`. Smaller, it hits
`No space left on device` mid-compile. This needs ~24 GB of free host RAM.

If RAM is tight, drop the `--tmpfs` line entirely. The build then falls back to the
container's disk-backed overlay: slower, but no RAM cost and effectively unlimited space.

Why each non-obvious flag:

| Flag | Reason |
|------|--------|
| `--network host` | `linux-mysql.yml`'s suites connect to `localhost:3306`, the host's MySQL, which listens on loopback alone. The flag covers every job on the runner, `linux-ci.yml`'s too, so a job's ports are the host's, and a job reaches the host's loopback-only services. The suites bind 1972 (AppServer), 1976, 1977, 4978, 4849/udp and 4850 (OpcServer), 2067-2070, 4940/4941, 4960, 4855-4859, 4861-4864 and 4866 (the gateway), 4645 and 5050 on (the gateway's test controller and driver rows), 1973-1975, 4975-4977, 4745 and 5170 on (the hub), 4851 and 4865 (the PLC emulator) and 5005 (web). A CI run collides with a local `ctest` or service on any of them. |
| `-v .../install:/deps/install:ro` | Host-built Boost/protobuf/open62541/…. The presets read `$REPO_DIR/install/clang++/<Debug\|RelWithDebInfo>`. |
| `-v .../UA-Nodeset:/deps/UA-Nodeset:ro` | Clone of [OPCFoundation/UA-Nodeset](https://github.com/OPCFoundation/UA-Nodeset) (clone it to the host path if missing). `linux-ci.yml` points `UA_NODE_SETS` here for the OpcServer nodeset-load tests. |
| `--tmpfs /mnt/ram:exec,size=24g` | Build output dir on a ramdisk. `size=24g` clears the ~13 GB debug build; `exec` because tmpfs is `noexec` by default and the build runs the binaries/`.so`s it produces. Wiped on restart → clean builds. |
| `--security-opt seccomp=unconfined` | Docker's default seccomp profile blocks `io_uring_setup`; the fwk tests exercise io_uring. |
| `--cap-add SYS_PTRACE` | LeakSanitizer (debug preset builds with ASan/LSan) needs `ptrace`. |
| `EPHEMERAL=1` | Runner deregisters after each job; `--restart always` brings up a fresh registration. Reduces blast radius of a bad job. |

Follow registration with `sudo docker logs -f gha-runner` (look for
`Listening for Jobs`); the runner then appears under repo **Settings → Actions →
Runners**.

**Restarting onto a new image or a new token:** prefer a graceful stop. The runner then deregisters its session
before it exits:

```bash
sudo docker stop gha-runner && sudo docker rm gha-runner   # SIGTERM: entrypoint deregisters
```

Then re-run the block above.

A hard `docker rm -f` (SIGKILL) skips the deregistration. The new container then logs
`A session for this runner already exists` and `Conflict. Retrying until reconnected`. It loops until GitHub expires
the orphaned session (~2 min), then prints `Runner reconnected` and `Listening for Jobs` on its own.

This is harmless, just slower. Don't keep recreating the container, which only restarts the clock.

## Notes / trade-offs

- **Clean vs incremental builds:** the `--tmpfs /mnt/ram` is recreated empty when
  the ephemeral container restarts, so each job is a clean build. For incremental
  builds across jobs (faster, less isolation), drop `--tmpfs` for the disk-backed
  overlay or a named volume (`-v jde-build:/mnt/ram`).
- **After a self-update** the container's writable layer holds `bin.<new>` /
  `externals.<new>` beside the image's originals, with `bin` and `externals` as
  symlinks; `docker logs` shows the running `Current runner version`. A recreate
  (`docker rm`) starts again from the image's pinned version and updates again on
  its first start. Bump the pin and rebuild to stop paying that.
- **Public repo safety:** self-hosted + public repo means fork PRs must not run here.
  No workflow on this runner has a `pull_request` trigger. `linux-ci.yml` runs on a push to
  `main` or `workflow_dispatch`. `linux-release.yml` runs on a `20*` tag push or `workflow_dispatch`.
  `linux-mysql.yml` runs on `workflow_dispatch` alone. Its MySQL login comes from the repository
  secrets `JDE_MYSQL_USER` and `JDE_MYSQL_PWD`, which a fork's run never receives. The login
  needs every privilege on the five schemas the suites recreate, since they also read and write
  the rows and call the procs:

  ```sql
  GRANT ALL PRIVILEGES ON debug_access.* TO '<user>'@'localhost';
  GRANT ALL PRIVILEGES ON test_app_server.* TO '<user>'@'localhost';
  GRANT ALL PRIVILEGES ON test_opc_server.* TO '<user>'@'localhost';
  GRANT ALL PRIVILEGES ON test_opc.* TO '<user>'@'localhost';
  GRANT ALL PRIVILEGES ON test_hub.* TO '<user>'@'localhost';
  ```

  Also keep repo **Settings → Actions → General → Fork pull request workflows** at "require
  approval for all outside collaborators".
- **If mounted deps won't load** (ABI/glibc mismatch): rebuild them inside the
  image instead of mounting, using the `linux-clang-debug-repos` preset (needs the
  Boost source and UA-Nodeset too: a heavier image, but zero host coupling).