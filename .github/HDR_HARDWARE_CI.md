# HDR KMS and hardware interoperability CI

The `HDR KMS and hardware interoperability` workflow separates kernel KMS
coverage from real GPU buffer/fence interoperability. These results must not
be conflated.

## VKMS job

The pull-request job loads the kernel `vkms` driver and uses `modetest` to
exercise a connected virtual connector with both legacy and atomic modesets,
including vblank-synchronized page flips. This checks DRM/KMS plumbing and
basic pageflip/event behavior. VKMS is a virtual display driver: it does not
validate GPU rendering, EGL DMA-BUF import, format/modifier compatibility, or
native-fence interoperability.

The job runs for changes to the HDR/GLAMOR/Xephyr/modesetting paths and to this
workflow's own files. Diagnostics are uploaded even on failure.

## Real GPU job

The hardware job is deliberately manual and opt-in. Dispatch the workflow with
`target_ref` set to the branch or commit to test and enable `run_hardware`.
It runs only on a self-hosted runner with labels `self-hosted`, `linux`, `x64`,
and `hdr-gpu`, and enters the protected GitHub environment `hdr-hardware`.
Configure that environment with required maintainer reviewers and the
`HDR_HARDWARE_CI_APPROVED=yes` environment secret before enabling this job.
Dispatch the workflow from the trusted `master` branch and select the target
branch/commit in the `target_ref` input; this keeps the workflow definition on
`master` while testing the selected source. Do not expose this runner to fork
pull requests or untrusted code.

The runner must provide:

- A supported Mesa GPU and accessible `/dev/dri/renderD*` node.
- A running Xorg display exported as `DISPLAY`, backed by that GPU.
- DRI3 enabled on that Xorg display and permission for the runner account to
  access the DRM render node.
- A dedicated, ephemeral runner; the job builds and executes code from `target_ref`.

The workflow builds the target source with Xephyr GLAMOR test support and runs
the test-only Xephyr integration server directly on the runner's GPU-backed
Xorg display. It intentionally does not use the normal Xvfb parent from the
headless Meson test, which would commonly select llvmpipe instead of the GPU.

The hardware script sets `IRIS_XEPHYR_HDR_REQUIRE_DMA=1`. Missing capabilities,
failed DMA-BUF import, either failed fence direction, or a software renderer
fail the job. It also checks that producer and consumer report the same DRM
render node and that the TAP assertion for independent DMA-BUF import and
bidirectional native-fence handoff passes.

If no matching GPU runner is online, the job remains queued; it must never fall
back to a software runner or convert a skip into a pass.
