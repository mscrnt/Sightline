# Windows development and release checks

The `windows-release-gate` workflow runs on trusted pushes to the private
canonical repository and can also be started manually for a selected commit.
It requires the repository's `sightline-win64:host` Gitea runner label. Host
jobs execute under the runner account with that account's file and credential
access. Do not enable pull requests from forks on this runner.

The gate builds Win32 and Win64, runs the full native headless suite, the
private 21-stage native regression corpus and wheel pacing checks, and
synthetic packaging, launcher, texture and installer tests. It does not sign,
install the production package, or replace a visible controller/audio/visual
playtest. A green development run is not a release approval.

The currently registered `sightline-win64-pc` runner is on the owner's PC. A
disposable VM under a dedicated account is preferred for future unattended
and installed-package checks. The workflow refuses to pass if the private ROM
or regression corpus is absent from its runner.

## Guest setup

1. Use a clean VM and a standard local account dedicated to CI. Do not sign in
   to Azure, GitHub, or personal accounts there. Do not share the owner's saves
   or `%LOCALAPPDATA%` with the VM. Give the guest enough disk space for both
   architectures and their diagnostics.
2. Install Git, Node.js (for `actions/checkout@v4`), Python 3, MSYS2 at
   `C:\msys64`, and Inno Setup 6 at its standard path. Install the x86 and x64
   MinGW toolchains and SDL2 packages needed by `tools/windows/build.ps1`.
   The CI job checks its actual toolchain paths before building.
   `tools/windows/setup.ps1` also checks for a matching-build map, which is
   outside this native CI gate and is not required by `build.ps1` here.
3. Put your legally obtained, compatible USA ROM at
   `C:\SightlineCI\baserom.u.z64` inside the guest. Keep that folder private to
   the runner account. The wrapper checks its SHA-256, makes a temporary copy
   in the disposable checkout while tests run, and deletes that copy after a
   normal run. If the job is forcibly stopped, discard the guest checkout.
   Never commit or upload the ROM or build logs derived from it.
   Also copy the private native regression corpus to
   `%LOCALAPPDATA%\Sightline\regression-corpus\native-v1` under the runner
   account. The `manifest-v3.json` and all 21 recorded run directories must
   be present; a missing corpus fails the gate.
4. Download the Windows amd64 `gitea-runner` binary from the official Gitea
   distribution and verify the published SHA-256. On this machine, runner
   2.3.0 was verified as
   `bb57c3360f84ff258751cbcf5baf773351c1c6c92a9cfe17522648655441346a`.
   Use a repository-scoped registration token from the Gitea UI. Keep it in a
   guest-local file with restrictive permissions and register the runner from
   the dedicated account, for example:

   ```powershell
   .\gitea-runner.exe register --no-interactive --instance https://YOUR-GITEA `
     --token-file C:\SightlineCI\runner-token.txt --name sightline-win64-vm `
     --labels sightline-win64:host
   .\gitea-runner.exe daemon
   ```

   Protect the resulting `.runner` credential file. Run the daemon under the
   dedicated account, using a service wrapper or Scheduled Task if it should
   survive reboot.

## Run and interpret

The workflow becomes active after this branch is pushed and merged into the
branch used for development. A push to that branch then starts it. A manual
run can select an exact commit. The job checks the checkout SHA, runs the
full native gate (every case in `tools/windows/verify-win64-headless.ps1`,
including isolated game processes, parity, rendering, memory growth, the
held-action sidecar verifier, the recorded movement measurement, and
layering), the 21-stage private native corpus, and package/installer checks.
The case count is whatever that gate's own run reports and is deliberately not
restated here, because new cases are meant to be picked up over time. The
native report is under the job checkout's
`build\diag\win64-headless-*\report.json`; it carries the case count, and the
job fails if any case fails.
Do not publish ROM-derived diagnostics as CI artifacts.

`ci/windows/cases/*.ps1` are sorted and run automatically. Add a self-contained
case there to extend the Windows gate. `ci/windows/test-inventory.json` lists
all `tools/windows/test-*.ps1` and `test-*.py` files by the gate that runs
them or by an explicit separate-release-check reason. The inventory checker
fails on an unclassified or stale file. A new `tools/windows/test-*` file
therefore cannot silently disappear from the test plan. Keep exceptions short
and specific; they are unresolved release work, not passes.

The file sweep can only see files named `test-*`, so the inventory's
`gate_tools` block does a different job from the sections above it. Those
sections exist for DISCOVERY: the checker sweeps `tools\windows` for `test-*`
files and every one it finds must be classified in one of them, so a new test
cannot be added without a gate. `gate_tools` exists for ROLE: it declares
whether a tool the gate runs returns a verdict or records a measurement, and it
verifies that declaration against the gate. Three tools are declared there -
`verify-action-sidecar.py`, `measure-move-routes.py` and
`test-sprint-continuity.py`. The first two are not named `test-*`, so the sweep
cannot see them at all and `gate_tools` is their only record.
`test-sprint-continuity.py` is: the sweep sees it, the `python` section handles
its discovery and parent, and `gate_tools` additionally records that it is the
speed verdict. Each entry declares its parent gate, its profile, its kind and a
note, and the checker holds the declaration to the gate: the parent must exist
and really invoke the tool.
`kind` separates the two things such a case can be. `verify-action-sidecar.py`
and `test-sprint-continuity.py` are `verifier`s - every check passes or the
gate fails. `measure-move-routes.py` is a `measurement`: it replays a paired
route and writes per-tick displacement, holds no threshold, and its exit status
reports only that no measurement could be produced (truncation, a clock that
does not fit, a broken pairing, or geometry inside a comparison window). The
checker requires its parent to say so in its own output. Read its figures; do
not read its exit code as a verdict on how fast the player moves - the speed
verdict is `test-sprint-continuity.py`, which does hold thresholds, takes every
one of them from the base-source binary or from its own controls, and asserts
on measured body displacement rather than on how the correction works. That
distinction is the reason `gate_tools` is machine-checked: the two sit one case
apart in the same gate report. The Linux Python
harness and layering workflows also run on pushes through their own workflow
files.

This gate does not test the signed installer as an installed application or
prove that a visible graphics device, controller, audio device, XBLA art, and
Community HD art look correct. Keep a separate disposable installed-build VM
test, including v0.5.0-to-candidate upgrade, uninstall/reinstall, and the
owner's visual retest for those release decisions. A clean guest does not yet
exist, so that installed-package gate remains open. The signed candidate at
commit `d3175f38` remains a separate artifact until CI changes are merged
and a new candidate is built and signed.
