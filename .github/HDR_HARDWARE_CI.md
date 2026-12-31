# HDR GPU interoperability CI

This workflow separates software/headless build validation from actual
GPU-backed DMA-BUF and native-fence interoperability. The generic VKMS
modeset/pageflip smoke test is maintained independently in
[xserver PR #4913](https://github.com/X11Libre/xserver/pull/4913); VKMS is not
evidence of GPU buffer or fence interoperability.

## Pull-request validation

For changes to the HDR/IRIS, GLAMOR, Xephyr, modesetting or this workflow,
the hosted job validates the hardware test script's shell syntax, executable
mode, strict DMA requirement and exact TAP success assertion. It does not
claim a GPU test.

## Real GPU job

The hardware job is deliberately manual and opt-in. It is **disabled
by default**, even when `run_hardware` is selected. The job is scheduled only
when the repository Actions variable `HDR_HARDWARE_CI_ENABLED` is explicitly
set to `true`. Leave this variable unset or false until a dedicated GPU runner
has been provisioned and validated. In that state, manual dispatches and all
pull-request runs skip the hardware job without requesting a self-hosted runner
or affecting ordinary CI.

After provisioning, dispatch the workflow with `target_ref` set to the branch
or commit to test, enable `run_hardware`, and set `HDR_HARDWARE_CI_ENABLED=true`.
The job runs only on a self-hosted runner with labels `self-hosted`, `linux`,
`x64`, and `hdr-gpu`, and enters the protected GitHub environment
`hdr-hardware`. Configure that environment with required maintainer reviewers
and the `HDR_HARDWARE_CI_APPROVED=yes` environment secret. The hosted PR
validation remains independent of this variable and requires no GPU runner.

Dispatch the workflow from the trusted `master` branch and select the target
branch/commit in `target_ref`. The job condition independently enforces
`github.ref == 'refs/heads/master'`, so dispatching a modified workflow from a
feature branch cannot schedule the self-hosted runner. This keeps the workflow
definition on `master` while testing the selected source. Do not expose this runner to fork
pull requests or untrusted code.

The runner must provide:

- A supported Mesa GPU and accessible `/dev/dri/renderD*` node.
- A running Xorg display exported as `DISPLAY`, backed by that GPU.
- DRI3 enabled on that Xorg display and permission for the runner account to
  access the DRM render node.
- A dedicated, ephemeral runner; the job builds and executes code from
  `target_ref`.

The workflow builds the target source with Xephyr GLAMOR test support and runs
the test-only Xephyr integration server directly on the runner's GPU-backed
Xorg display. It intentionally does not use the normal Xvfb parent from the
headless Meson test, which would commonly select llvmpipe instead of the GPU.

The hardware script sets `IRIS_XEPHYR_HDR_REQUIRE_DMA=1`. Missing capabilities,
failed DMA-BUF import, either failed fence direction, or a software renderer
fail the job. It also checks that producer and consumer report the same DRM
render node and that the exact non-SKIP TAP assertion for independent DMA-BUF
import and bidirectional native-fence handoff passes.

If the feature variable is enabled but no matching GPU runner is online,
the opted-in job remains queued; it must never fall back to a software runner
or convert a skip into a pass. Keep the feature variable unset/false while no
runner is provisioned.
